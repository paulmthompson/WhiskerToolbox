/**
 * @file CompiledTensorDesignPlan.cpp
 * @brief Implementation of `CompiledTensorDesignPlan` shared compiler and lazy/materialized evaluators
 */
#include "TensorDesign/CompiledTensorDesignPlan.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/detail/IPayloadProvider.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/DirtyRowColumnCache.hpp"
#include "TensorDesign/RowSourceExtractor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TensorColumnInvalidation.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorDesign {

namespace {

using Entity::Lineage::AffineBijection1To1;
using Entity::Lineage::CouplingStencil;
using Entity::Lineage::IntervalWindowCoupling;
using Entity::Lineage::MappingDescriptor;
using Entity::Lineage::OpInputEdge;
using Entity::Lineage::OpInputKind;
using Entity::Lineage::OpNode;
using Transforms::V2::BatchVariant;
using Transforms::V2::ComputeContext;
using Transforms::V2::ElementRegistry;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::PipelineExecutionProvenance;
using Transforms::V2::RowInputDescriptor;
using Transforms::V2::SampleAtTickParams;
using Transforms::V2::TransformPipeline;

template<class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

[[nodiscard]] std::unexpected<PipelineError> fail(
        PipelineErrorCode const code,
        std::string msg,
        std::string op = {}) {
    return std::unexpected(PipelineError{
            .code = code,
            .operation_name = std::move(op),
            .message = std::move(msg)});
}

[[nodiscard]] std::optional<DataTypeVariant> resolvePayload(
        IPayloadProvider const & payloads,
        VersionedEntityId const vid,
        bool const prefer_latest) {
    if (!vid.id.isValid()) return std::nullopt;
    if (!prefer_latest && vid.version != 0U) {
        if (auto exact = payloads.getPayload(vid); exact.has_value()) return exact;
    }
    return payloads.getLatestPayload(vid.id);
}

[[nodiscard]] std::shared_ptr<TimeFrame> resolveClock(
        IPayloadProvider const & payloads,
        VersionedEntityId const vid,
        bool const prefer_latest) {
    if (!vid.id.isValid()) return nullptr;
    if (!prefer_latest && vid.version != 0U) {
        if (auto exact = payloads.getClock(vid)) return exact;
    }
    return payloads.getClock(vid.id);
}

[[nodiscard]] ComputeContext makeComputeContext(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry) noexcept {
    ComputeContext ctx;
    ctx.payload_provider = &payloads;
    ctx.entity_registry = &registry;
    return ctx;
}

// =============================================================================
// Discriminated Row-Source & Column Execution Plan Variants
// =============================================================================

struct TimeFrameRowSource {
    VersionedEntityId clock_vid{};
};

struct DataContainerRowSource {
    VersionedEntityId container_vid{};
    VersionedEntityId clock_vid{};
    std::type_index output_container_type = typeid(void);
    std::optional<TransformPipeline> row_pipeline{};
};

struct ContainerCohortRowSource {
    std::vector<VersionedEntityId> member_vids;
    std::shared_ptr<std::vector<EntityId> const> member_ids;
    VersionedEntityId shared_clock_vid{};
};

struct ElementGroupRowSource {
    EntityKind kind = EntityKind::PointEntity;
    std::shared_ptr<std::vector<EntityId> const> member_ids;
    std::vector<VersionedEntityId> owner_vids;
};

using CompiledRowSource = std::variant<
        TimeFrameRowSource,
        DataContainerRowSource,
        ContainerCohortRowSource,
        ElementGroupRowSource>;

struct ElementBatchColumn {
    TransformPipeline pipeline;
    bool step0_takes_entity_id = false;
};

struct CohortScalarColumn {
    TransformPipeline pipeline;
};

struct IntervalGatherColumn {
    VersionedEntityId target_vid{};
    std::optional<TransformPipeline> window_pipeline{};
    std::string window_cache_key;
    bool step0_takes_entity_id = false;
    bool half_open = false;
    TransformPipeline slice_pipeline;
};

struct TensorBlockColumn {
    std::optional<VersionedEntityId> external_vid{};
    TransformPipeline pipeline;
    std::size_t width = 1U;
};

using ColumnExecutionPlan = std::variant<
        ElementBatchColumn,
        CohortScalarColumn,
        IntervalGatherColumn,
        TensorBlockColumn>;

struct CompiledColumn {
    std::string name;
    std::string recipe_signature;
    std::vector<std::string> expanded_names;
    EntityId external_observed_id{0};
    EntityId external_clock_id{0};
    ColumnExecutionPlan plan;

    [[nodiscard]] std::size_t width() const noexcept { return expanded_names.size(); }
};

struct LazyBlockCache {
    std::mutex mtx;
    std::shared_ptr<TensorData> block;
    std::vector<bool> fetched;

    explicit LazyBlockCache(std::size_t const width)
        : fetched(width, false) {}

    void invalidate() {
        std::scoped_lock const lock(mtx);
        block.reset();
        std::ranges::fill(fetched, false);
    }
};

// =============================================================================
// Small Pure Inspection & Naming Helpers
// =============================================================================

[[nodiscard]] bool headStepTakesEntityId(TransformPipeline const & pipe) {
    if (pipe.empty()) return false;
    auto const * meta = ElementRegistry::instance().getMetadata(pipe.getStepName(0U));
    return meta != nullptr && meta->input_type == std::type_index(typeid(EntityId));
}

[[nodiscard]] bool pipelineOutputsTensorBlock(
        std::type_index const container_type,
        TransformPipeline const & pipe) {
    if (pipe.hasRangeReduction()) return false;
    if (pipe.empty()) return container_type == std::type_index(typeid(TensorData));
    auto const chain = Transforms::V2::resolvePipelineTypeChain(container_type, pipe);
    return chain.all_valid && chain.output_container_type == std::type_index(typeid(TensorData));
}

[[nodiscard]] std::vector<std::string> expandBlockColumnNames(
        std::string const & spec_name,
        TensorData const & block,
        bool const single_spec) {
    std::size_t const k = block.numColumns();
    std::vector<std::string> out;
    out.reserve(k);
    if (block.hasNamedColumns() && block.columnNames().size() == k) {
        std::string const prefix = spec_name + "_";
        for (auto const & sub: block.columnNames()) {
            bool const keep_raw = single_spec || sub == spec_name || sub.starts_with(prefix);
            out.push_back(keep_raw ? sub : (prefix + sub));
        }
        return out;
    }
    if (k == 1U) {
        out.push_back(spec_name);
        return out;
    }
    for (std::size_t i = 0U; i < k; ++i) {
        out.push_back(spec_name + "_" + std::to_string(i));
    }
    return out;
}

[[nodiscard]] std::vector<EntityId> collectObservedEntities(
        CompiledRowSource const & row_source,
        EntityId const external_id) {
    std::vector<EntityId> observed;
    auto const append_unique = [&observed](EntityId const id) {
        if (id.isValid() && std::ranges::find(observed, id) == observed.end()) {
            observed.push_back(id);
        }
    };
    std::visit(
            Overloaded{
                    [](TimeFrameRowSource const &) {},
                    [&](DataContainerRowSource const & s) { append_unique(s.container_vid.id); },
                    [&](ContainerCohortRowSource const & s) {
                        for (VersionedEntityId const v: s.member_vids) append_unique(v.id);
                    },
                    [&](ElementGroupRowSource const & s) {
                        for (VersionedEntityId const v: s.owner_vids) append_unique(v.id);
                    }},
            row_source);
    append_unique(external_id);
    return observed;
}

[[nodiscard]] std::string makeColumnRecipeSignature(ColumnSpec spec_copy) {
    spec_copy.name.clear();
    return rfl::json::write(spec_copy);
}

[[nodiscard]] bool columnSupportsDirtyRowCache(
        CompiledRowSource const & row_source,
        RowInputDescriptor const & row_input_desc,
        CompiledColumn const & col) {
    if (auto const * dc = std::get_if<DataContainerRowSource>(&row_source);
        dc != nullptr && dc->row_pipeline.has_value()) {
        return false;
    }
    if (!row_input_desc.entity_kind.has_value()) {
        return false;
    }
    return std::visit(
            Overloaded{
                    [](ElementBatchColumn const & eb) { return !eb.pipeline.hasPreReductions(); },
                    [](CohortScalarColumn const & cs) { return !cs.pipeline.hasPreReductions(); },
                    [](IntervalGatherColumn const & ig) {
                        bool const win_pre =
                                ig.window_pipeline.has_value() && ig.window_pipeline->hasPreReductions();
                        return !win_pre && !ig.slice_pipeline.hasPreReductions();
                    },
                    [](TensorBlockColumn const &) { return false; }},
            col.plan);
}

[[nodiscard]] DirtyRowColumnDeps buildDirtyRowDeps(
        CompiledRowSource const & row_source,
        CompiledColumn const & col) {
    DirtyRowColumnDeps deps{
            .column_name = col.name,
            .recipe_signature = col.recipe_signature};
    auto const append_unique = [](std::vector<EntityId> & vec, EntityId const id) {
        if (id.isValid() && std::ranges::find(vec, id) == vec.end()) {
            vec.push_back(id);
        }
    };
    std::visit(
            Overloaded{
                    [](TimeFrameRowSource const &) {},
                    [&](DataContainerRowSource const & s) {
                        deps.expected_single_owner_id = s.container_vid.id;
                        append_unique(deps.row_owner_ids, s.container_vid.id);
                        append_unique(deps.external_dep_ids, s.clock_vid.id);
                    },
                    [&](ContainerCohortRowSource const & s) {
                        for (VersionedEntityId const v: s.member_vids) {
                            append_unique(deps.row_owner_ids, v.id);
                        }
                        append_unique(deps.external_dep_ids, s.shared_clock_vid.id);
                    },
                    [&](ElementGroupRowSource const & s) {
                        for (VersionedEntityId const v: s.owner_vids) {
                            append_unique(deps.row_owner_ids, v.id);
                        }
                    }},
            row_source);
    append_unique(deps.external_dep_ids, col.external_observed_id);
    append_unique(deps.external_dep_ids, col.external_clock_id);
    return deps;
}

[[nodiscard]] std::expected<void, PipelineError> validateSpecHeader(DesignSpec const & spec) {
    if (spec.columns.empty()) {
        return fail(PipelineErrorCode::EmptyPipeline, "DesignSpec must define at least one column");
    }
    std::unordered_set<std::string> names;
    for (auto const & c: spec.columns) {
        if (c.name.empty() || !names.insert(c.name).second) {
            return fail(
                    PipelineErrorCode::ParameterParseError,
                    "Column names must be non-empty and unique",
                    c.name);
        }
    }
    auto const & rs = spec.row_source;
    if (rs.row_pipeline.has_value() && rs.kind != RowSourceKind::DataContainer) {
        return fail(
                PipelineErrorCode::ParameterParseError,
                "row_pipeline is only supported on DataContainer row sources");
    }
    bool const ok_data =
            (rs.kind == RowSourceKind::DataContainer && !rs.data_key.empty() &&
             rs.time_key.empty() && rs.group_id == 0U);
    bool const ok_time =
            (rs.kind == RowSourceKind::TimeFrame && !rs.time_key.empty() &&
             rs.data_key.empty() && rs.group_id == 0U);
    bool const ok_group =
            (rs.kind == RowSourceKind::EntityGroup && rs.group_id != 0U &&
             rs.data_key.empty() && rs.time_key.empty());
    if (ok_data || ok_time || ok_group) return {};
    return fail(
            rs.kind == RowSourceKind::None ? PipelineErrorCode::MissingInputSource
                                           : PipelineErrorCode::ParameterParseError,
            "Invalid RowSourceSpec kind or conflicting active handle fields");
}

[[nodiscard]] std::expected<void, PipelineError> validateUniqueExpandedNames(
        std::span<CompiledColumn const> const columns) {
    std::unordered_set<std::string> seen;
    for (auto const & col: columns) {
        for (auto const & ename: col.expanded_names) {
            if (ename.empty() || !seen.insert(ename).second) {
                return fail(
                        PipelineErrorCode::ParameterParseError,
                        "Duplicate expanded output column name: " + ename,
                        col.name);
            }
        }
    }
    return {};
}

// =============================================================================
// Row-Source & Column Runtime Evaluation Helpers
// =============================================================================

[[nodiscard]] std::expected<DataTypeVariant, PipelineError> evaluateDataContainerPayload(
        DataContainerRowSource const & src,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        bool const prefer_latest,
        PipelineExecutionProvenance * out_row_prov = nullptr) {
    auto base = resolvePayload(payloads, src.container_vid, prefer_latest);
    if (!base.has_value()) {
        return fail(PipelineErrorCode::MissingInputSource, "Row source payload unavailable");
    }
    if (!src.row_pipeline.has_value()) {
        return std::move(*base);
    }
    PipelineExecutionProvenance local_prov;
    auto & prov = (out_row_prov != nullptr) ? *out_row_prov : local_prov;
    return Transforms::V2::executePipelineWithProvenance(
            *base, *src.row_pipeline, prov, makeComputeContext(payloads, registry));
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractRowsFromBasePayload(
        DataTypeVariant const & base_payload,
        std::optional<TransformPipeline> const & row_pipeline,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        PipelineExecutionProvenance * out_row_prov = nullptr,
        std::type_index * out_container_type = nullptr) {
    if (!row_pipeline.has_value()) {
        if (out_container_type != nullptr) {
            *out_container_type = TypeTraits::variantContainerTypeIndex(base_payload);
        }
        return extractContainerRows(base_payload);
    }

    PipelineExecutionProvenance local_prov;
    auto & prov = (out_row_prov != nullptr) ? *out_row_prov : local_prov;
    auto derived = Transforms::V2::executePipelineWithProvenance(
            base_payload, *row_pipeline, prov, makeComputeContext(payloads, registry));
    if (!derived.has_value()) {
        return std::unexpected(std::move(derived.error()));
    }
    std::type_index const derived_type = TypeTraits::variantContainerTypeIndex(*derived);
    if (out_container_type != nullptr) {
        *out_container_type = derived_type;
    }
    auto derived_rows = extractContainerRows(*derived);
    if (!derived_rows.has_value()) {
        return derived_rows;
    }
    if (auto const src_rows = extractContainerRows(base_payload); src_rows.has_value()) {
        applyRowPipelineSurvivorIds(
                *src_rows,
                TypeTraits::variantContainerTypeIndex(base_payload),
                *derived_rows,
                derived_type,
                prov.mapping);
    }
    return derived_rows;
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractDataContainerRows(
        DataContainerRowSource const & src,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        bool const prefer_latest) {
    auto base = resolvePayload(payloads, src.container_vid, prefer_latest);
    if (!base.has_value()) {
        return fail(PipelineErrorCode::MissingInputSource, "Row source payload unavailable");
    }
    return extractRowsFromBasePayload(*base, src.row_pipeline, payloads, registry);
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractRowsFromSource(
        CompiledRowSource const & row_source,
        RowInputDescriptor const & row_input_desc,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        bool const prefer_latest) {
    return std::visit(
            Overloaded{
                    [&](TimeFrameRowSource const & s) {
                        return extractTimeFrameRows(resolveClock(payloads, s.clock_vid, prefer_latest));
                    },
                    [&](DataContainerRowSource const & s) {
                        return extractDataContainerRows(s, payloads, registry, prefer_latest);
                    },
                    [&](ContainerCohortRowSource const & s)
                            -> std::expected<ExtractedRowAxis, PipelineError> {
                        return ExtractedRowAxis{
                                .values = BatchVariant{std::vector<float>{}},
                                .entity_ids = s.member_ids,
                                .row_descriptor = RowDescriptor::fromEntityIds(
                                        s.member_ids,
                                        resolveClock(payloads, s.shared_clock_vid, prefer_latest)),
                                .input_descriptor = row_input_desc,
                                .num_rows = s.member_vids.size()};
                    },
                    [&](ElementGroupRowSource const & s) {
                        return extractEntityGroupRows(
                                s.member_ids, s.kind, payloads, registry, s.owner_vids, prefer_latest);
                    }},
            row_source);
}

[[nodiscard]] std::expected<std::shared_ptr<TensorData>, PipelineError> evaluateTensorBlockPlan(
        TensorBlockColumn const & block,
        CompiledRowSource const & row_source,
        std::size_t const expected_rows,
        std::string const & col_name,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        bool const prefer_latest) {
    std::optional<DataTypeVariant> src;
    if (block.external_vid.has_value()) {
        src = resolvePayload(payloads, *block.external_vid, prefer_latest);
        if (!src.has_value()) {
            return fail(PipelineErrorCode::MissingInputSource, "Block source unavailable", col_name);
        }
    } else {
        auto const * dc = std::get_if<DataContainerRowSource>(&row_source);
        if (dc == nullptr) {
            return fail(PipelineErrorCode::InputTypeMismatch, "Block requires DataContainer row source", col_name);
        }
        auto rsrc = evaluateDataContainerPayload(*dc, payloads, registry, prefer_latest);
        if (!rsrc.has_value()) return std::unexpected(std::move(rsrc.error()));
        src = std::move(*rsrc);
    }

    DataTypeVariant out_var = *src;
    if (!block.pipeline.empty()) {
        auto res = Transforms::V2::executePipeline(
                *src, block.pipeline, makeComputeContext(payloads, registry));
        if (!res.has_value()) return std::unexpected(std::move(res.error()));
        out_var = std::move(*res);
    }
    auto const * tptr = std::get_if<std::shared_ptr<TensorData>>(&out_var);
    if (tptr == nullptr || !*tptr) {
        return fail(PipelineErrorCode::OutputTypeMismatch, "Expected 2D TensorData output", col_name);
    }
    bool const valid_shape =
            (*tptr)->ndim() == 2U && (*tptr)->numRows() == expected_rows &&
            (*tptr)->numColumns() > 0U &&
            (block.width == 0U || (*tptr)->numColumns() == block.width);
    if (!valid_shape) {
        return fail(
                PipelineErrorCode::ShapeMismatch,
                "TensorData block dimensions do not match row axis",
                col_name);
    }
    return *tptr;
}

[[nodiscard]] std::expected<std::vector<ClockTicksInterval>, PipelineError> computeGatherWindows(
        IntervalGatherColumn const & gather,
        ExtractedRowAxis const & rows,
        ComputeContext const & ctx,
        std::string const & col_name) {
    BatchVariant batch = (gather.step0_takes_entity_id && rows.entity_ids != nullptr)
                                 ? BatchVariant{*rows.entity_ids}
                                 : BatchVariant{rows.values};
    if (gather.window_pipeline.has_value()) {
        auto r = gather.window_pipeline->executeElementBatch(std::move(batch), ctx);
        if (!r.has_value()) return std::unexpected(std::move(r.error()));
        batch = std::move(*r);
    }
    auto * vec = std::get_if<std::vector<ClockTicksInterval>>(&batch);
    if (vec == nullptr) {
        return fail(PipelineErrorCode::OutputTypeMismatch, "Expected ClockTicksInterval", col_name);
    }
    return std::move(*vec);
}

[[nodiscard]] std::expected<std::vector<float>, PipelineError> evaluateScalarColumn(
        CompiledColumn const & col,
        CompiledRowSource const & row_source,
        ExtractedRowAxis const & rows,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        bool const prefer_latest,
        std::unordered_map<std::string, std::vector<ClockTicksInterval>> * win_cache) {
    ComputeContext const ctx = makeComputeContext(payloads, registry);
    return std::visit(
            Overloaded{
                    [&](ElementBatchColumn const & eb)
                            -> std::expected<std::vector<float>, PipelineError> {
                        BatchVariant step0 = (eb.step0_takes_entity_id && rows.entity_ids != nullptr)
                                                     ? BatchVariant{*rows.entity_ids}
                                                     : BatchVariant{rows.values};
                        auto out = eb.pipeline.executeElementBatch(std::move(step0), ctx);
                        if (!out.has_value()) return std::unexpected(std::move(out.error()));
                        auto * floats = std::get_if<std::vector<float>>(&*out);
                        if (floats == nullptr) {
                            return fail(PipelineErrorCode::OutputTypeMismatch, "Expected float batch", col.name);
                        }
                        return std::move(*floats);
                    },
                    [&](CohortScalarColumn const & cs)
                            -> std::expected<std::vector<float>, PipelineError> {
                        auto const * cohort = std::get_if<ContainerCohortRowSource>(&row_source);
                        if (cohort == nullptr) {
                            return fail(PipelineErrorCode::InputTypeMismatch, "Expected ContainerCohort row source", col.name);
                        }
                        std::vector<float> out;
                        out.reserve(cohort->member_vids.size());
                        for (VersionedEntityId const member_vid: cohort->member_vids) {
                            auto const member = resolvePayload(payloads, member_vid, prefer_latest);
                            if (!member.has_value()) {
                                return fail(PipelineErrorCode::MissingInputSource, "Cohort container unavailable", col.name);
                            }
                            auto val = Gather::executeContainerPipelineToScalar(*member, cs.pipeline, ctx);
                            if (!val.has_value()) return std::unexpected(std::move(val.error()));
                            out.push_back(*val);
                        }
                        return out;
                    },
                    [&](IntervalGatherColumn const & ig)
                            -> std::expected<std::vector<float>, PipelineError> {
                        auto const target = resolvePayload(payloads, ig.target_vid, prefer_latest);
                        if (!target.has_value()) {
                            return fail(PipelineErrorCode::MissingInputSource, "Column source unavailable", col.name);
                        }
                        std::vector<ClockTicksInterval> local_windows;
                        std::span<ClockTicksInterval const> windows;
                        if (win_cache != nullptr) {
                            auto it = win_cache->find(ig.window_cache_key);
                            if (it == win_cache->end()) {
                                auto w = computeGatherWindows(ig, rows, ctx, col.name);
                                if (!w.has_value()) return std::unexpected(std::move(w.error()));
                                it = win_cache->emplace(ig.window_cache_key, std::move(*w)).first;
                            }
                            windows = it->second;
                        } else {
                            auto w = computeGatherWindows(ig, rows, ctx, col.name);
                            if (!w.has_value()) return std::unexpected(std::move(w.error()));
                            local_windows = std::move(*w);
                            windows = local_windows;
                        }
                        return Gather::gatherAndExecutePipelineOnClockWindows(
                                *target, windows, ig.slice_pipeline, ig.half_open, ctx);
                    },
                    [&](TensorBlockColumn const &) -> std::expected<std::vector<float>, PipelineError> {
                        return fail(PipelineErrorCode::UnsupportedOperation, "Block column requires block evaluator", col.name);
                    }},
            col.plan);
}

[[nodiscard]] std::expected<std::vector<float>, PipelineError> evaluateScalarColumnForEntitySubset(
        CompiledColumn const & col,
        CompiledRowSource const & row_source,
        RowInputDescriptor const & row_input_desc,
        std::span<EntityId const> const dirty_ids,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry) {
    ComputeContext const ctx = makeComputeContext(payloads, registry);
    if (auto const * cs = std::get_if<CohortScalarColumn>(&col.plan)) {
        std::vector<float> out;
        out.reserve(dirty_ids.size());
        for (EntityId const cid: dirty_ids) {
            auto const member = payloads.getLatestPayload(cid);
            if (!member.has_value()) {
                return fail(PipelineErrorCode::MissingInputSource, "Cohort container unavailable", col.name);
            }
            auto val = Gather::executeContainerPipelineToScalar(*member, cs->pipeline, ctx);
            if (!val.has_value()) return std::unexpected(std::move(val.error()));
            out.push_back(*val);
        }
        return out;
    }

    auto shared_ids = std::make_shared<std::vector<EntityId> const>(dirty_ids.begin(), dirty_ids.end());
    bool const takes_entity_id = std::visit(
            Overloaded{
                    [](ElementBatchColumn const & eb) { return eb.step0_takes_entity_id; },
                    [](IntervalGatherColumn const & ig) { return ig.step0_takes_entity_id; },
                    [](auto const &) { return false; }},
            col.plan);
    if (takes_entity_id) {
        ExtractedRowAxis const id_only_rows{
                .values = BatchVariant{std::vector<float>(dirty_ids.size(), 0.0f)},
                .entity_ids = shared_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(shared_ids, nullptr),
                .input_descriptor = row_input_desc,
                .num_rows = dirty_ids.size()};
        return evaluateScalarColumn(
                col, row_source, id_only_rows, payloads, registry, /*prefer_latest=*/true, nullptr);
    }

    EntityKind const kind = row_input_desc.entity_kind.value_or(EntityKind::ContainerEntity);
    auto subset_rows = extractEntityGroupRows(
            shared_ids, kind, payloads, registry, {}, /*prefer_latest=*/true);
    if (!subset_rows.has_value()) {
        return std::unexpected(std::move(subset_rows.error()));
    }
    return evaluateScalarColumn(
            col, row_source, *subset_rows, payloads, registry, /*prefer_latest=*/true, nullptr);
}

// =============================================================================
// Compile-Time Slot & Provenance Resolver + Modular Row/Column Compilers
// =============================================================================

struct ResolvedContainer {
    DataTypeVariant payload;
    VersionedEntityId container_vid{};
    VersionedEntityId clock_vid{};
};

struct CompileSlotResolver {
    IPayloadProvider const & payloads;
    EntityRegistry const & registry;
    std::span<OpInputEdge const> slot_edges;
    bool prefer_latest = true;
    std::vector<OpInputEdge> & out_edges;
    std::unordered_set<EntityId> recorded_clocks{};

    [[nodiscard]] std::optional<VersionedEntityId> findEdge(
            std::uint16_t const slot,
            OpInputKind const kind) const {
        for (OpInputEdge const & e: slot_edges) {
            if (e.input_slot_idx == slot && e.kind == kind) return e.source;
        }
        return std::nullopt;
    }

    [[nodiscard]] VersionedEntityId findOrCurrentContainerVid(
            std::uint16_t const slot,
            EntityId const cid) const {
        for (OpInputEdge const & e: slot_edges) {
            if (e.input_slot_idx == slot && e.kind == OpInputKind::DataContainer &&
                e.source.id == cid) {
                return e.source;
            }
        }
        return registry.versionedId(cid);
    }

    [[nodiscard]] VersionedEntityId clockForContainer(EntityId const cid) const {
        if (auto const m = registry.containerMeta(cid);
            m.has_value() && m->clock_entity_id.isValid()) {
            return registry.versionedId(m->clock_entity_id);
        }
        return {};
    }

    void recordContainerEdge(std::uint16_t const slot, VersionedEntityId const vid) {
        if (vid.isValid()) {
            out_edges.push_back({.source = vid, .kind = OpInputKind::DataContainer, .input_slot_idx = slot});
        }
    }

    void recordClockEdge(std::uint16_t const slot, VersionedEntityId const clk_vid) {
        if (clk_vid.isValid() && recorded_clocks.insert(clk_vid.id).second) {
            out_edges.push_back({.source = clk_vid, .kind = OpInputKind::TimeFrameClock, .input_slot_idx = slot});
        }
    }

    [[nodiscard]] std::optional<ResolvedContainer> resolveContainer(
            std::uint16_t const slot,
            std::string_view const key,
            EntityId const fallback_id = EntityId{0}) const {
        EntityId const target_id =
                fallback_id.isValid() ? fallback_id : registry.findContainerByKey(key);
        VersionedEntityId const vid =
                findEdge(slot, OpInputKind::DataContainer).value_or(registry.versionedId(target_id));
        auto payload = resolvePayload(payloads, vid, prefer_latest);
        if (!payload.has_value()) return std::nullopt;
        VersionedEntityId const clk =
                findEdge(slot, OpInputKind::TimeFrameClock).value_or(clockForContainer(vid.id));
        return ResolvedContainer{.payload = std::move(*payload), .container_vid = vid, .clock_vid = clk};
    }

    void recordResolvedContainer(std::uint16_t const slot, ResolvedContainer const & rc) {
        recordContainerEdge(slot, rc.container_vid);
        recordClockEdge(slot, rc.clock_vid);
    }
};

struct CompiledRowSourceBundle {
    CompiledRowSource source;
    RowInputDescriptor row_input_desc{};
    std::size_t num_rows = 0U;
    MappingDescriptor row_mapping{AffineBijection1To1{}};
    CouplingStencil row_stencil{Entity::Lineage::PointwiseCoupling{}};
};

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileTimeFrameSource(
        RowSourceSpec const & rs,
        CompileSlotResolver & resolver) {
    VersionedEntityId const clk_vid =
            resolver.findEdge(0U, OpInputKind::TimeFrameClock)
                    .value_or(resolver.registry.versionedId(
                            resolver.registry.findTimeFrameByKey(rs.time_key)));
    resolver.recordClockEdge(0U, clk_vid);
    auto rows = extractTimeFrameRows(resolveClock(resolver.payloads, clk_vid, resolver.prefer_latest));
    if (!rows.has_value()) return std::unexpected(std::move(rows.error()));
    return CompiledRowSourceBundle{
            .source = TimeFrameRowSource{.clock_vid = clk_vid},
            .row_input_desc = rows->input_descriptor,
            .num_rows = rows->num_rows,
            .row_mapping = AffineBijection1To1{.element_count = rows->num_rows}};
}

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileDataContainerSource(
        RowSourceSpec const & rs,
        CompileSlotResolver & resolver) {
    auto rc = resolver.resolveContainer(0U, rs.data_key);
    if (!rc.has_value()) {
        return fail(PipelineErrorCode::MissingInputSource, "Row source not found");
    }
    resolver.recordResolvedContainer(0U, *rc);

    DataContainerRowSource src{
            .container_vid = rc->container_vid,
            .clock_vid = rc->clock_vid,
            .output_container_type = TypeTraits::variantContainerTypeIndex(rc->payload)};
    if (rs.row_pipeline.has_value()) {
        auto rp_loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
                *rs.row_pipeline, /*allow_empty=*/true);
        if (!rp_loaded) {
            return fail(PipelineErrorCode::ParameterParseError, rp_loaded.error().what(), "row_pipeline");
        }
        if (rp_loaded->hasRangeReduction()) {
            return fail(
                    PipelineErrorCode::ParameterParseError,
                    "row_pipeline cannot define a terminal range_reduction");
        }
        if (!rp_loaded->empty()) {
            src.row_pipeline = std::move(rp_loaded.value());
        }
    }

    PipelineExecutionProvenance row_prov;
    auto rows = extractRowsFromBasePayload(
            rc->payload, src.row_pipeline, resolver.payloads, resolver.registry,
            src.row_pipeline ? &row_prov : nullptr, &src.output_container_type);
    if (!rows.has_value()) return std::unexpected(std::move(rows.error()));

    RowInputDescriptor input_desc = rows->input_descriptor;
    if (src.output_container_type == std::type_index(typeid(TensorData)) &&
        rows->entity_ids != nullptr && !rows->entity_ids->empty()) {
        if (auto const slot = resolver.registry.getSlotIfAlive(rows->entity_ids->front());
            slot.has_value() && slot->kind != EntityKind::ContainerEntity) {
            input_desc.entity_kind = slot->kind;
        }
    }

    bool const has_rp = src.row_pipeline.has_value();
    return CompiledRowSourceBundle{
            .source = std::move(src),
            .row_input_desc = input_desc,
            .num_rows = rows->num_rows,
            .row_mapping = has_rp ? std::move(row_prov.mapping)
                                  : MappingDescriptor{AffineBijection1To1{.element_count = rows->num_rows}},
            .row_stencil = has_rp ? row_prov.stencil : CouplingStencil{Entity::Lineage::PointwiseCoupling{}}};
}

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileCohortGroupSource(
        std::shared_ptr<std::vector<EntityId> const> member_ids,
        std::vector<VersionedEntityId> member_vids,
        CompileSlotResolver & resolver) {
    if (member_vids.empty()) {
        member_vids.reserve(member_ids->size());
        for (EntityId const cid: *member_ids) {
            member_vids.push_back(resolver.registry.versionedId(cid));
        }
    }
    std::optional<std::type_index> cohort_type;
    EntityId shared_clk{0};
    bool single_clk = true;
    for (VersionedEntityId const cvid: member_vids) {
        auto payload = resolvePayload(resolver.payloads, cvid, resolver.prefer_latest);
        if (!payload.has_value()) {
            return fail(PipelineErrorCode::MissingInputSource, "Cohort member payload unavailable");
        }
        std::type_index const ti = TypeTraits::variantContainerTypeIndex(*payload);
        if (!cohort_type.has_value()) {
            cohort_type = ti;
        } else if (*cohort_type != ti) {
            return fail(
                    PipelineErrorCode::InputTypeMismatch,
                    "ContainerCohort must contain homogeneous container types");
        }
        resolver.recordContainerEdge(0U, cvid);
        VersionedEntityId const clk = resolver.clockForContainer(cvid.id);
        resolver.recordClockEdge(0U, clk);
        if (clk.id.isValid()) {
            if (!shared_clk.isValid()) {
                shared_clk = clk.id;
            } else if (shared_clk != clk.id) {
                single_clk = false;
            }
        }
    }
    if (!cohort_type.has_value()) {
        return fail(PipelineErrorCode::ShapeMismatch, "EntityGroup has no live members");
    }
    VersionedEntityId const shared_clk_vid =
            (single_clk && shared_clk.isValid()) ? resolver.registry.versionedId(shared_clk)
                                                 : VersionedEntityId{};
    std::size_t const n = member_vids.size();
    return CompiledRowSourceBundle{
            .source = ContainerCohortRowSource{
                    .member_vids = std::move(member_vids),
                    .member_ids = std::move(member_ids),
                    .shared_clock_vid = shared_clk_vid},
            .row_input_desc = {.entity_kind = EntityKind::ContainerEntity, .dereferenced_value_type = *cohort_type},
            .num_rows = n,
            .row_mapping = AffineBijection1To1{.element_count = n}};
}

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileElementGroupSource(
        EntityKind const kind,
        std::shared_ptr<std::vector<EntityId> const> member_ids,
        std::span<ResolvedEntityRouting const> const routing,
        CompileSlotResolver & resolver) {
    std::vector<VersionedEntityId> owner_vids;
    std::unordered_set<EntityId> seen_owners;
    for (ResolvedEntityRouting const & r: routing) {
        if (r.owner_container_id.isValid() && r.kind != EntityKind::TimeEntity &&
            seen_owners.insert(r.owner_container_id).second) {
            VersionedEntityId const ovid =
                    resolver.findOrCurrentContainerVid(0U, r.owner_container_id);
            owner_vids.push_back(ovid);
            resolver.recordContainerEdge(0U, ovid);
        }
        if (r.clock_entity_id.isValid()) {
            resolver.recordClockEdge(0U, resolver.registry.versionedId(r.clock_entity_id));
        }
    }
    auto rows = extractEntityGroupRows(
            member_ids, kind, resolver.payloads, resolver.registry, owner_vids, resolver.prefer_latest);
    if (!rows.has_value()) return std::unexpected(std::move(rows.error()));
    return CompiledRowSourceBundle{
            .source = ElementGroupRowSource{
                    .kind = kind,
                    .member_ids = std::move(member_ids),
                    .owner_vids = std::move(owner_vids)},
            .row_input_desc = rows->input_descriptor,
            .num_rows = rows->num_rows,
            .row_mapping = Entity::Lineage::PiecewiseRunMap{}};
}

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileEntityGroupSource(
        RowSourceSpec const & rs,
        EntityGroupManager const * const groups,
        CompileSlotResolver & resolver) {
    GroupId const gid{rs.group_id};
    std::vector<EntityId> members;
    std::vector<VersionedEntityId> slot0_vids;
    bool treat_as_cohort = false;

    if (groups != nullptr) {
        auto const gdesc = groups->getGroupDescriptor(gid);
        if (!gdesc.has_value()) {
            return fail(PipelineErrorCode::MissingInputSource, "EntityGroup not found");
        }
        treat_as_cohort = (gdesc->role == GroupRole::ContainerCohort);
        members = treat_as_cohort ? groups->resolveLiveCohortContainers(gid, resolver.registry)
                                  : groups->getLiveEntitiesInGroup(gid, resolver.registry);
    } else {
        for (OpInputEdge const & e: resolver.slot_edges) {
            if (e.input_slot_idx == 0U && e.kind == OpInputKind::DataContainer && e.source.id.isValid()) {
                slot0_vids.push_back(e.source);
                members.push_back(e.source.id);
            }
        }
        if (members.empty()) {
            return fail(PipelineErrorCode::MissingInputSource, "EntityGroupManager required to compile EntityGroup");
        }
        treat_as_cohort = true;
    }
    if (members.empty()) {
        return fail(PipelineErrorCode::ShapeMismatch, "EntityGroup has no live members");
    }

    std::vector<ResolvedEntityRouting> routing(members.size());
    resolver.registry.resolveBatchRouting(members, routing);
    EntityKind const kind0 = routing.front().kind;
    for (ResolvedEntityRouting const & r: routing) {
        if (!r.alive || r.kind != kind0) {
            return fail(PipelineErrorCode::InputTypeMismatch, "EntityGroup must contain homogeneous live entities");
        }
    }
    auto shared_ids = std::make_shared<std::vector<EntityId> const>(std::move(members));
    if (treat_as_cohort || kind0 == EntityKind::ContainerEntity) {
        return compileCohortGroupSource(std::move(shared_ids), std::move(slot0_vids), resolver);
    }
    return compileElementGroupSource(kind0, std::move(shared_ids), routing, resolver);
}

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileRowSource(
        RowSourceSpec const & rs,
        EntityGroupManager const * const groups,
        CompileSlotResolver & resolver) {
    switch (rs.kind) {
        case RowSourceKind::TimeFrame:
            return compileTimeFrameSource(rs, resolver);
        case RowSourceKind::DataContainer:
            return compileDataContainerSource(rs, resolver);
        case RowSourceKind::EntityGroup:
            return compileEntityGroupSource(rs, groups, resolver);
        case RowSourceKind::None:
            break;
    }
    return fail(PipelineErrorCode::MissingInputSource, "RowSourceKind::None is not executable");
}

struct CompiledColumnResult {
    CompiledColumn column;
    CouplingStencil stencil{Entity::Lineage::PointwiseCoupling{}};
};

[[nodiscard]] std::expected<CompiledColumnResult, PipelineError> compileTensorBlockColumn(
        ColumnSpec const & cs,
        std::optional<VersionedEntityId> const external_vid,
        EntityId const external_clock_id,
        TransformPipeline pipeline,
        bool const single_spec,
        CompiledRowSource const & row_source,
        std::size_t const num_rows,
        CompileSlotResolver const & resolver) {
    CouplingStencil const stencil = pipeline.computeCouplingStencil();
    TensorBlockColumn block_plan{
            .external_vid = external_vid,
            .pipeline = std::move(pipeline),
            .width = 0U};
    auto blk = evaluateTensorBlockPlan(
            block_plan, row_source, num_rows, cs.name,
            resolver.payloads, resolver.registry, resolver.prefer_latest);
    if (!blk.has_value()) return std::unexpected(std::move(blk.error()));
    block_plan.width = (*blk)->numColumns();
    return CompiledColumnResult{
            .column = CompiledColumn{
                    .name = cs.name,
                    .recipe_signature = makeColumnRecipeSignature(cs),
                    .expanded_names = expandBlockColumnNames(cs.name, **blk, single_spec),
                    .external_observed_id = external_vid.value_or(VersionedEntityId{}).id,
                    .external_clock_id = external_clock_id,
                    .plan = std::move(block_plan)},
            .stencil = stencil};
}

[[nodiscard]] std::expected<CompiledColumnResult, PipelineError> compileIntervalGatherColumn(
        ColumnSpec const & cs,
        VersionedEntityId const target_vid,
        EntityId const target_clock_id,
        std::type_index const target_type,
        TransformPipeline slice_pipeline,
        RowInputDescriptor const & row_input_desc,
        CouplingStencil const slice_stencil) {
    if (!Gather::supportsIntervalGather(target_type) ||
        !Transforms::V2::pipelineProducesFloat(target_type, slice_pipeline)) {
        return fail(PipelineErrorCode::InputTypeMismatch, "Gathered pipeline does not reduce target to float", cs.name);
    }

    IntervalGatherColumn gather{
            .target_vid = target_vid,
            .half_open = cs.half_open,
            .slice_pipeline = std::move(slice_pipeline)};
    CouplingStencil win_stencil{IntervalWindowCoupling{}};

    if (cs.window_pipeline.has_value()) {
        auto w_loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
                *cs.window_pipeline, /*allow_empty=*/true);
        if (!w_loaded) {
            return fail(PipelineErrorCode::ParameterParseError, w_loaded.error().what(), cs.name);
        }
        if (!w_loaded->empty()) {
            auto const w_chain =
                    Transforms::V2::resolveRowPipelineTypeChain(row_input_desc, w_loaded.value());
            if (!w_chain.all_valid || w_loaded->hasRangeReduction() ||
                w_chain.output_element_type != std::type_index(typeid(ClockTicksInterval))) {
                return fail(PipelineErrorCode::InputTypeMismatch, "window_pipeline must output ClockTicksInterval", cs.name);
            }
            gather.step0_takes_entity_id = headStepTakesEntityId(w_loaded.value());
            win_stencil = w_loaded->computeCouplingStencil();
            gather.window_cache_key = rfl::json::write(*cs.window_pipeline);
            gather.window_pipeline = std::move(w_loaded.value());
        }
    }
    if (!gather.window_pipeline.has_value()) {
        if (row_input_desc.dereferenced_value_type != std::type_index(typeid(ClockTicksInterval))) {
            return fail(PipelineErrorCode::InputTypeMismatch, "Non-interval row source requires window_pipeline", cs.name);
        }
        gather.window_cache_key = "identity";
    }

    return CompiledColumnResult{
            .column = CompiledColumn{
                    .name = cs.name,
                    .recipe_signature = makeColumnRecipeSignature(cs),
                    .expanded_names = {cs.name},
                    .external_observed_id = target_vid.id,
                    .external_clock_id = target_clock_id,
                    .plan = std::move(gather)},
            .stencil = Entity::Lineage::composeCouplingStencils(win_stencil, slice_stencil)};
}

struct BoundSampleTarget {
    std::optional<std::type_index> target_type{};
    EntityId observed_id{0};
    EntityId clock_id{0};
};

[[nodiscard]] BoundSampleTarget bindSampleAtTickSteps(
        TransformPipeline & pipeline,
        std::uint16_t const slot_idx,
        CompileSlotResolver & resolver) {
    BoundSampleTarget bound_target;
    for (std::size_t s = 0U; s < pipeline.size(); ++s) {
        auto const & step = pipeline.getStep(s);
        if (step.transform_name != "SampleAtTick") continue;
        auto const * sp = std::any_cast<SampleAtTickParams>(&step.params);
        if (sp == nullptr) continue;
        auto ext = resolver.resolveContainer(slot_idx, sp->source_key, EntityId{sp->resolved_source_id});
        if (!ext.has_value()) continue;

        SampleAtTickParams bound = *sp;
        bound.resolved_source_id = ext->container_vid.id.id;
        step.params = bound;
        bound_target.target_type = TypeTraits::variantContainerTypeIndex(ext->payload);
        bound_target.observed_id = ext->container_vid.id;
        bound_target.clock_id = ext->clock_vid.id;
        resolver.recordResolvedContainer(slot_idx, *ext);
    }
    return bound_target;
}

[[nodiscard]] std::expected<CompiledColumnResult, PipelineError> compileDirectScalarColumn(
        ColumnSpec const & cs,
        std::uint16_t const slot_idx,
        TransformPipeline pipeline,
        RowInputDescriptor const & row_input_desc,
        bool const is_cohort,
        CompileSlotResolver & resolver) {
    CouplingStencil const stencil = pipeline.computeCouplingStencil();
    auto const sample_target = bindSampleAtTickSteps(pipeline, slot_idx, resolver);
    auto const lookup = [&sample_target](std::string_view, EntityId) {
        return sample_target.target_type;
    };
    auto const chain =
            Transforms::V2::resolveRowPipelineTypeChain(row_input_desc, pipeline, lookup);
    if (!chain.all_valid ||
        !Transforms::V2::rowPipelineProducesColumnBlock(row_input_desc, pipeline, lookup) ||
        chain.output_container_type == std::type_index(typeid(TensorData))) {
        return fail(PipelineErrorCode::InputTypeMismatch, "Column pipeline failed type validation", cs.name);
    }

    std::string recipe_sig = makeColumnRecipeSignature(cs);
    if (is_cohort) {
        return CompiledColumnResult{
                .column = CompiledColumn{
                        .name = cs.name,
                        .recipe_signature = std::move(recipe_sig),
                        .expanded_names = {cs.name},
                        .external_observed_id = sample_target.observed_id,
                        .external_clock_id = sample_target.clock_id,
                        .plan = CohortScalarColumn{.pipeline = std::move(pipeline)}},
                .stencil = stencil};
    }
    bool const takes_entity = headStepTakesEntityId(pipeline);
    return CompiledColumnResult{
            .column = CompiledColumn{
                    .name = cs.name,
                    .recipe_signature = std::move(recipe_sig),
                    .expanded_names = {cs.name},
                    .external_observed_id = sample_target.observed_id,
                    .external_clock_id = sample_target.clock_id,
                    .plan = ElementBatchColumn{
                            .pipeline = std::move(pipeline),
                            .step0_takes_entity_id = takes_entity}},
            .stencil = stencil};
}

[[nodiscard]] std::expected<CompiledColumnResult, PipelineError> compileOneColumn(
        ColumnSpec const & cs,
        std::uint16_t const slot_idx,
        bool const single_spec,
        CompiledRowSource const & row_source,
        RowInputDescriptor const & row_input_desc,
        std::size_t const num_rows,
        CompileSlotResolver & resolver) {
    auto loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
            cs.pipeline, /*allow_empty=*/true);
    if (!loaded) {
        return fail(PipelineErrorCode::ParameterParseError, loaded.error().what(), cs.name);
    }
    TransformPipeline pipeline = std::move(loaded.value());
    bool const is_cohort = std::holds_alternative<ContainerCohortRowSource>(row_source);

    if (!cs.source_key.empty()) {
        if (is_cohort) {
            return fail(
                    PipelineErrorCode::InputTypeMismatch,
                    "ContainerCohort columns evaluate cohort containers directly",
                    cs.name);
        }
        auto ext = resolver.resolveContainer(slot_idx, cs.source_key);
        if (!ext.has_value()) {
            return fail(PipelineErrorCode::MissingInputSource, "Column source not found", cs.name);
        }
        std::type_index const target_type = TypeTraits::variantContainerTypeIndex(ext->payload);
        resolver.recordResolvedContainer(slot_idx, *ext);

        if (!cs.window_pipeline.has_value() && pipelineOutputsTensorBlock(target_type, pipeline)) {
            return compileTensorBlockColumn(
                    cs, ext->container_vid, ext->clock_vid.id, std::move(pipeline), single_spec, row_source, num_rows, resolver);
        }
        CouplingStencil const slice_stencil = pipeline.computeCouplingStencil();
        return compileIntervalGatherColumn(
                cs, ext->container_vid, ext->clock_vid.id, target_type, std::move(pipeline), row_input_desc, slice_stencil);
    }

    if (cs.window_pipeline.has_value()) {
        return fail(PipelineErrorCode::ParameterParseError, "window_pipeline requires source_key", cs.name);
    }
    if (auto const * dc = std::get_if<DataContainerRowSource>(&row_source);
        dc != nullptr && pipelineOutputsTensorBlock(dc->output_container_type, pipeline)) {
        return compileTensorBlockColumn(
                cs, std::nullopt, dc->clock_vid.id, std::move(pipeline), single_spec, row_source, num_rows, resolver);
    }
    return compileDirectScalarColumn(
            cs, slot_idx, std::move(pipeline), row_input_desc, is_cohort, resolver);
}

}// namespace

// =============================================================================
// CompiledTensorDesignPlan::Impl & Public Entry Points
// =============================================================================

struct CompiledTensorDesignPlan::Impl {
    DesignSpec design_spec;
    CompiledRowSource row_source{TimeFrameRowSource{}};
    RowInputDescriptor row_input_desc{};
    std::vector<CompiledColumn> columns;
    ResolvedTensorDesignProvenance provenance;

    [[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractRows(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            bool const prefer_latest) const {
        return extractRowsFromSource(row_source, row_input_desc, payloads, registry, prefer_latest);
    }

    [[nodiscard]] static ColumnProviderFn makeLazyBlockSubColumnProvider(
            std::shared_ptr<Impl const> const & shared_impl,
            std::size_t const col_idx,
            std::size_t const sub_col_idx,
            std::size_t const num_rows,
            std::shared_ptr<LazyBlockCache> const & cell,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) {
        return [shared_impl, col_idx, sub_col_idx, num_rows, cell, &payloads, &registry]() -> std::vector<float> {
            float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
            auto const & col = shared_impl->columns[col_idx];
            auto const & block_plan = std::get<TensorBlockColumn>(col.plan);
            std::shared_ptr<TensorData> blk;
            {
                std::scoped_lock const lock(cell->mtx);
                if (!cell->block || cell->fetched[sub_col_idx]) {
                    auto res = evaluateTensorBlockPlan(
                            block_plan, shared_impl->row_source, num_rows, col.name,
                            payloads, registry, /*prefer_latest=*/true);
                    if (!res.has_value()) {
                        spdlog::warn("TensorDesign lazy block '{}' failed; returning NaN", col.name);
                        cell->block.reset();
                        std::ranges::fill(cell->fetched, false);
                        return std::vector<float>(num_rows, kNaN);
                    }
                    cell->block = std::move(*res);
                    std::ranges::fill(cell->fetched, false);
                }
                cell->fetched[sub_col_idx] = true;
                blk = cell->block;
            }
            return blk->getColumn(sub_col_idx);
        };
    }

    [[nodiscard]] static ColumnProviderFn makeLazyScalarColumnProvider(
            std::shared_ptr<Impl const> const & shared_impl,
            std::size_t const col_idx,
            std::size_t const num_rows,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) {
        return [shared_impl, col_idx, num_rows, &payloads, &registry]() -> std::vector<float> {
            float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
            auto live_rows = shared_impl->extractRows(payloads, registry, /*prefer_latest=*/true);
            if (!live_rows.has_value() || live_rows->num_rows != num_rows) {
                return std::vector<float>(num_rows, kNaN);
            }
            auto const & col = shared_impl->columns[col_idx];
            auto res = evaluateScalarColumn(
                    col, shared_impl->row_source, *live_rows, payloads, registry, /*prefer_latest=*/true, nullptr);
            if (!res.has_value() || res->size() != num_rows) {
                spdlog::warn("TensorDesign lazy column '{}' failed; returning NaN", col.name);
                return std::vector<float>(num_rows, kNaN);
            }
            return std::move(*res);
        };
    }

    [[nodiscard]] static ColumnProviderFn makeDirtyRowScalarColumnProvider(
            std::shared_ptr<Impl const> const & shared_impl,
            std::size_t const col_idx,
            std::shared_ptr<DirtyRowColumnCache> const & row_cache,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) {
        return [shared_impl, col_idx, row_cache, &payloads, &registry]() -> std::vector<float> {
            return row_cache->evaluate(
                    registry,
                    [&](std::span<EntityId const> const dirty_ids, bool const is_full_table)
                            -> std::expected<std::vector<float>, PipelineError> {
                        auto const & col = shared_impl->columns[col_idx];
                        if (is_full_table) {
                            auto live_rows =
                                    shared_impl->extractRows(payloads, registry, /*prefer_latest=*/true);
                            if (live_rows.has_value() && live_rows->entity_ids != nullptr &&
                                std::ranges::equal(*live_rows->entity_ids, dirty_ids)) {
                                return evaluateScalarColumn(
                                        col, shared_impl->row_source, *live_rows,
                                        payloads, registry, /*prefer_latest=*/true, nullptr);
                            }
                        }
                        return evaluateScalarColumnForEntitySubset(
                                col, shared_impl->row_source, shared_impl->row_input_desc,
                                dirty_ids, payloads, registry);
                    });
        };
    }

    [[nodiscard]] static std::expected<TensorData, PipelineError> assembleLazyTensor(
            std::shared_ptr<Impl const> const & shared_impl,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            DataManager * const dm_for_observers,
            TensorData const * const previous_tensor,
            OpNode const * const previous_op) {
        auto initial_rows = shared_impl->extractRows(payloads, registry, /*prefer_latest=*/true);
        if (!initial_rows.has_value()) {
            return std::unexpected(std::move(initial_rows.error()));
        }

        std::size_t const num_rows = initial_rows->num_rows;
        std::vector<ColumnSource> sources;
        std::vector<std::shared_ptr<LazyBlockCache>> block_caches;

        std::shared_ptr<TableDirtyRowState> dirty_table_state;
        if (initial_rows->entity_ids != nullptr) {
            dirty_table_state = std::make_shared<TableDirtyRowState>();
            dirty_table_state->row_entity_ids = initial_rows->entity_ids;
            dirty_table_state->column_caches.reserve(shared_impl->columns.size());
        }

        for (std::size_t c = 0U; c < shared_impl->columns.size(); ++c) {
            auto const & col = shared_impl->columns[c];
            if (std::holds_alternative<TensorBlockColumn>(col.plan)) {
                if (dirty_table_state) dirty_table_state->column_caches.push_back(nullptr);
                auto cell = std::make_shared<LazyBlockCache>(col.width());
                block_caches.push_back(cell);
                for (std::size_t k = 0U; k < col.width(); ++k) {
                    sources.push_back(ColumnSource{
                            .name = col.expanded_names[k],
                            .provider = makeLazyBlockSubColumnProvider(
                                    shared_impl, c, k, num_rows, cell, payloads, registry),
                            .cache = {}});
                }
                continue;
            }

            if (dirty_table_state &&
                columnSupportsDirtyRowCache(shared_impl->row_source, shared_impl->row_input_desc, col)) {
                auto row_cache = std::make_shared<DirtyRowColumnCache>(
                        initial_rows->entity_ids, buildDirtyRowDeps(shared_impl->row_source, col));
                dirty_table_state->column_caches.push_back(row_cache);
                sources.push_back(ColumnSource{
                        .name = col.name,
                        .provider = makeDirtyRowScalarColumnProvider(
                                shared_impl, c, row_cache, payloads, registry),
                        .cache = {}});
            } else {
                if (dirty_table_state) dirty_table_state->column_caches.push_back(nullptr);
                sources.push_back(ColumnSource{
                        .name = col.name,
                        .provider = makeLazyScalarColumnProvider(shared_impl, c, num_rows, payloads, registry),
                        .cache = {}});
            }
        }

        if (dirty_table_state && previous_tensor != nullptr && previous_op != nullptr) {
            seedTableStateFromPrevious(*dirty_table_state, registry, *previous_tensor, *previous_op);
        }

        InvalidationWiringFn base_wiring;
        if (dm_for_observers != nullptr) {
            base_wiring = TensorBuilders::buildInvalidationWiringFnForColumnEntities(
                    *dm_for_observers, shared_impl->provenance.per_column_observed_entities);
        }
        InvalidationWiringFn wiring;
        if (base_wiring || !block_caches.empty() || dirty_table_state) {
            wiring = [bw = std::move(base_wiring),
                      caches = std::move(block_caches),
                      table_state = std::move(dirty_table_state)](
                             LazyColumnTensorStorage & storage, TensorData & tensor) {
                if (table_state) {
                    registerTableDirtyRowState(&storage, table_state);
                    if (auto relay = tensor.ensureLazyInvalidationRelay()) {
                        LazyColumnTensorStorage const * const key = &storage;
                        relay->addCleanup([key, table_state]() noexcept {
                            unregisterTableDirtyRowState(key);
                        });
                    }
                }
                if (!caches.empty()) {
                    static_cast<void>(tensor.addObserver([caches]() {
                        for (auto const & bc: caches) bc->invalidate();
                    }));
                }
                if (bw) bw(storage, tensor);
            };
        }
        return TensorData::createFromLazyColumns(
                num_rows, std::move(sources), std::move(initial_rows->row_descriptor), wiring);
    }

    [[nodiscard]] static std::expected<std::shared_ptr<Impl>, PipelineError> compile(
            DesignSpec const & spec,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            EntityGroupManager const * const groups,
            std::span<OpInputEdge const> const slot_edges) {
        if (auto ok = validateSpecHeader(spec); !ok.has_value()) {
            return std::unexpected(std::move(ok.error()));
        }

        auto impl = std::make_shared<Impl>();
        impl->design_spec = spec;
        auto & prov = impl->provenance;
        CompileSlotResolver resolver{
                .payloads = payloads,
                .registry = registry,
                .slot_edges = slot_edges,
                .prefer_latest = slot_edges.empty(),
                .out_edges = prov.input_edges};

        auto row_bundle = compileRowSource(spec.row_source, groups, resolver);
        if (!row_bundle.has_value()) return std::unexpected(std::move(row_bundle.error()));
        impl->row_source = std::move(row_bundle->source);
        impl->row_input_desc = row_bundle->row_input_desc;
        prov.row_mapping = std::move(row_bundle->row_mapping);

        bool const single_spec = (spec.columns.size() == 1U);
        impl->columns.reserve(spec.columns.size());
        for (std::size_t c = 0U; c < spec.columns.size(); ++c) {
            auto compiled_col = compileOneColumn(
                    spec.columns[c], static_cast<std::uint16_t>(c + 1U), single_spec,
                    impl->row_source, impl->row_input_desc, row_bundle->num_rows, resolver);
            if (!compiled_col.has_value()) return std::unexpected(std::move(compiled_col.error()));

            CouplingStencil const col_stencil = Entity::Lineage::composeCouplingStencils(
                    row_bundle->row_stencil, compiled_col->stencil);
            prov.composed_stencil = (c == 0U)
                                            ? col_stencil
                                            : Entity::Lineage::unionCouplingStencils(prov.composed_stencil, col_stencil);

            std::vector<EntityId> const observed = collectObservedEntities(
                    impl->row_source, compiled_col->column.external_observed_id);
            for (std::size_t k = 0U; k < compiled_col->column.width(); ++k) {
                prov.per_column_observed_entities.push_back(observed);
            }
            impl->columns.push_back(std::move(compiled_col->column));
        }

        if (auto unique_ok = validateUniqueExpandedNames(impl->columns); !unique_ok.has_value()) {
            return std::unexpected(std::move(unique_ok.error()));
        }
        return impl;
    }
};

std::expected<DesignSpec, PipelineError> parseDesignSpecJson(std::string_view const json) {
    auto parsed = rfl::json::read<DesignSpec, rfl::DefaultIfMissing>(std::string{json});
    if (!parsed) return fail(PipelineErrorCode::ParameterParseError, parsed.error().what());
    return std::move(parsed.value());
}

std::string serializeDesignSpecJson(DesignSpec const & spec) { return rfl::json::write(spec); }

CompiledTensorDesignPlan::CompiledTensorDesignPlan(std::shared_ptr<Impl const> impl) noexcept
    : _impl(std::move(impl)) {}

std::expected<CompiledTensorDesignPlan, PipelineError>
CompiledTensorDesignPlan::compileFromSpec(DataManager const & dm, DesignSpec const & spec) {
    auto impl = Impl::compile(spec, dm, *dm.getEntityRegistry(), dm.getEntityGroupManager(), {});
    if (!impl.has_value()) return std::unexpected(std::move(impl.error()));
    return CompiledTensorDesignPlan{std::move(*impl)};
}

std::expected<CompiledTensorDesignPlan, PipelineError> CompiledTensorDesignPlan::compileFromOpNode(
        OpNode const & op,
        IPayloadProvider const & base_payloads,
        EntityRegistry const & registry,
        EntityGroupManager const * const groups) {
    if (op.steps.empty() || op.steps.front().operation_name != "TensorDesign") {
        return fail(PipelineErrorCode::ParameterParseError, "OpNode does not carry a TensorDesign step recipe");
    }
    auto spec = parseDesignSpecJson(op.steps.front().params_json);
    if (!spec.has_value()) return std::unexpected(std::move(spec.error()));
    auto impl = Impl::compile(*spec, base_payloads, registry, groups, op.inputs);
    if (!impl.has_value()) return std::unexpected(std::move(impl.error()));
    return CompiledTensorDesignPlan{std::move(*impl)};
}

DesignSpec const & CompiledTensorDesignPlan::spec() const noexcept { return _impl->design_spec; }
RowInputDescriptor CompiledTensorDesignPlan::rowInputDescriptor() const noexcept { return _impl->row_input_desc; }
ResolvedTensorDesignProvenance const & CompiledTensorDesignPlan::provenance() const noexcept { return _impl->provenance; }

std::expected<TensorData, PipelineError> CompiledTensorDesignPlan::buildLazy(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        DataManager * const dm_for_observers) const {
    return Impl::assembleLazyTensor(_impl, payloads, registry, dm_for_observers, nullptr, nullptr);
}

std::expected<TensorData, PipelineError> CompiledTensorDesignPlan::rebuildLazy(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        TensorData const & previous_tensor,
        OpNode const & previous_op,
        DataManager * const dm_for_observers) const {
    return Impl::assembleLazyTensor(
            _impl, payloads, registry, dm_for_observers, &previous_tensor, &previous_op);
}

std::expected<std::shared_ptr<TensorData>, PipelineError> CompiledTensorDesignPlan::evaluateMaterialized(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry) const {
    auto rows = _impl->extractRows(payloads, registry, /*prefer_latest=*/false);
    if (!rows.has_value()) return std::unexpected(std::move(rows.error()));

    std::size_t const num_rows = rows->num_rows;
    if (_impl->columns.size() == 1U) {
        if (auto const * single_blk = std::get_if<TensorBlockColumn>(&_impl->columns.front().plan)) {
            auto const & col0 = _impl->columns.front();
            auto blk = evaluateTensorBlockPlan(
                    *single_blk, _impl->row_source, num_rows, col0.name,
                    payloads, registry, /*prefer_latest=*/false);
            if (!blk.has_value()) return std::unexpected(std::move(blk.error()));
            if ((*blk)->rows() == rows->row_descriptor && (*blk)->columnNames() == col0.expanded_names) {
                return *blk;
            }
            return std::make_shared<TensorData>(TensorData::create2D(
                    (*blk)->materializeFlat(), num_rows, col0.width(),
                    std::move(rows->row_descriptor), col0.expanded_names));
        }
    }

    std::size_t total_cols = 0U;
    for (auto const & col: _impl->columns) total_cols += col.width();
    std::vector<float> flat_row_major(num_rows * total_cols, 0.0f);
    std::vector<std::string> col_names;
    col_names.reserve(total_cols);
    std::unordered_map<std::string, std::vector<ClockTicksInterval>> win_cache;

    std::size_t out_c = 0U;
    for (auto const & col: _impl->columns) {
        col_names.insert(col_names.end(), col.expanded_names.begin(), col.expanded_names.end());
        if (auto const * block_plan = std::get_if<TensorBlockColumn>(&col.plan)) {
            auto blk = evaluateTensorBlockPlan(
                    *block_plan, _impl->row_source, num_rows, col.name,
                    payloads, registry, /*prefer_latest=*/false);
            if (!blk.has_value()) return std::unexpected(std::move(blk.error()));
            auto const blk_flat = (*blk)->materializeFlat();
            std::size_t const k = col.width();
            for (std::size_t r = 0U; r < num_rows; ++r) {
                std::copy_n(
                        blk_flat.begin() + static_cast<std::ptrdiff_t>(r * k),
                        k,
                        flat_row_major.begin() + static_cast<std::ptrdiff_t>(r * total_cols + out_c));
            }
            out_c += k;
        } else {
            auto vals = evaluateScalarColumn(
                    col, _impl->row_source, *rows, payloads, registry, /*prefer_latest=*/false, &win_cache);
            if (!vals.has_value()) return std::unexpected(std::move(vals.error()));
            if (vals->size() != num_rows) {
                return fail(PipelineErrorCode::ShapeMismatch, "Column output row count mismatch", col.name);
            }
            for (std::size_t r = 0U; r < num_rows; ++r) {
                flat_row_major[r * total_cols + out_c] = (*vals)[r];
            }
            ++out_c;
        }
    }
    return std::make_shared<TensorData>(TensorData::create2D(
            flat_row_major, num_rows, total_cols, std::move(rows->row_descriptor), std::move(col_names)));
}

}// namespace Neuralyzer::TensorDesign

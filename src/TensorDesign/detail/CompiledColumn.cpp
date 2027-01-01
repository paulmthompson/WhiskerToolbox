/**
 * @file CompiledColumn.cpp
 * @brief Implementation of `CompiledColumn` compilation and scalar/block evaluation
 */
#include "TensorDesign/detail/CompiledColumn.hpp"

#include "DataManager/detail/IPayloadProvider.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "TensorDesign/detail/BulkSeriesSampler.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <limits>
#include <utility>

namespace Neuralyzer::TensorDesign::detail {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::IntervalWindowCoupling;
using Transforms::V2::BatchVariant;
using Transforms::V2::ComputeContext;
using Transforms::V2::ElementRegistry;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::RowInputDescriptor;
using Transforms::V2::SampleAtTickParams;
using Transforms::V2::TransformPipeline;

template<class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

void appendUniqueValidId(std::vector<EntityId> & vec, EntityId const id) {
    if (id.isValid() && std::ranges::find(vec, id) == vec.end()) {
        vec.push_back(id);
    }
}

[[nodiscard]] bool headStepTakesEntityId(TransformPipeline const & pipe) {
    if (pipe.empty()) {
        return false;
    }
    auto const * meta = ElementRegistry::instance().getMetadata(pipe.getStepName(0U));
    return meta != nullptr && meta->input_type == std::type_index(typeid(EntityId));
}

[[nodiscard]] bool pipelineOutputsTensorBlock(
        std::type_index const container_type,
        TransformPipeline const & pipe) {
    if (pipe.hasRangeReduction()) {
        return false;
    }
    if (pipe.empty()) {
        return container_type == std::type_index(typeid(TensorData));
    }
    auto const chain = Transforms::V2::resolvePipelineTypeChain(container_type, pipe);
    return chain.all_valid && chain.output_container_type == std::type_index(typeid(TensorData));
}

[[nodiscard]] bool pipelineOutputsBulkFloatSeries(
        std::type_index const container_type,
        TransformPipeline const & pipe) {
    return !pipe.hasRangeReduction() &&
           Transforms::V2::pipelineProducesFloat(container_type, pipe);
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

[[nodiscard]] std::string makeColumnRecipeSignature(ColumnSpec spec_copy) {
    spec_copy.name.clear();
    return rfl::json::write(spec_copy);
}

[[nodiscard]] std::expected<std::shared_ptr<TensorData>, PipelineError> evaluateTensorBlockPlan(
        TensorBlockColumn const & block,
        CompiledRowSource const & row_source,
        std::size_t const expected_rows,
        std::string const & col_name,
        IPayloadProvider const & payloads,
        PayloadResolutionMode const mode) {
    std::optional<DataTypeVariant> src;
    if (block.external_vid.has_value()) {
        src = resolveDesignPayload(payloads, *block.external_vid, mode);
        if (!src.has_value()) {
            return makeDesignError(
                    PipelineErrorCode::MissingInputSource, "Block source unavailable", col_name);
        }
    } else {
        auto rsrc = row_source.evaluateContainerPayload(payloads, mode);
        if (!rsrc.has_value()) {
            return std::unexpected(std::move(rsrc.error()));
        }
        src = std::move(*rsrc);
    }

    DataTypeVariant out_var = *src;
    if (!block.pipeline.empty()) {
        auto res = Transforms::V2::executePipeline(
                *src, block.pipeline, makeDesignComputeContext(payloads));
        if (!res.has_value()) {
            return std::unexpected(std::move(res.error()));
        }
        out_var = std::move(*res);
    }
    auto const * tptr = std::get_if<std::shared_ptr<TensorData>>(&out_var);
    if (tptr == nullptr || !*tptr) {
        return makeDesignError(
                PipelineErrorCode::OutputTypeMismatch, "Expected 2D TensorData output", col_name);
    }
    bool const valid_shape =
            (*tptr)->ndim() == 2U && (*tptr)->numRows() == expected_rows &&
            (*tptr)->numColumns() > 0U &&
            (block.width == 0U || (*tptr)->numColumns() == block.width);
    if (!valid_shape) {
        return makeDesignError(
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
    BatchVariant batch = rows.step0Batch(gather.step0_takes_entity_id);
    if (gather.window_pipeline.has_value()) {
        auto r = gather.window_pipeline->executeElementBatch(std::move(batch), ctx);
        if (!r.has_value()) {
            return std::unexpected(std::move(r.error()));
        }
        batch = std::move(*r);
    }
    auto * vec = std::get_if<std::vector<ClockTicksInterval>>(&batch);
    if (vec == nullptr) {
        return makeDesignError(
                PipelineErrorCode::OutputTypeMismatch, "Expected ClockTicksInterval", col_name);
    }
    return std::move(*vec);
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
        if (step.transform_name != "SampleAtTick") {
            continue;
        }
        auto const * sp = std::any_cast<SampleAtTickParams>(&step.params);
        if (sp == nullptr) {
            continue;
        }
        auto ext = resolver.resolveContainer(
                slot_idx, sp->source_key, EntityId{sp->resolved_source_id});
        if (!ext.has_value()) {
            continue;
        }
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

[[nodiscard]] std::expected<CompiledColumnResult, PipelineError> compileTensorBlockColumn(
        ColumnSpec const & cs,
        std::optional<VersionedEntityId> const external_vid,
        EntityId const external_clock_id,
        TransformPipeline pipeline,
        bool const single_spec,
        CompiledRowSource const & row_source,
        std::size_t const num_rows,
        CompileSlotResolver const & resolver) {
    CouplingStencil stencil = pipeline.computeCouplingStencil();
    TensorBlockColumn block_plan{
            .external_vid = external_vid,
            .pipeline = std::move(pipeline),
            .width = 0U};
    auto blk = evaluateTensorBlockPlan(
            block_plan, row_source, num_rows, cs.name, resolver.payloads, resolver.mode);
    if (!blk.has_value()) {
        return std::unexpected(std::move(blk.error()));
    }
    if (std::holds_alternative<Entity::Lineage::WindowStencil>(stencil) &&
        (*blk)->rowType() == RowType::Ordinal) {
        // WindowStencil bounds cross-row coupling in physical ClockTicks/TimeFrameIndex coordinates.
        // Ordinal tensors lack a physical clock row axis, so cross-row window coupling (e.g.
        // TensorImputeShortGaps bridging ordinal indices) can couple rows arbitrarily far apart
        // in upstream physical ClockTicks.
        stencil = Entity::Lineage::GlobalMomentCoupling{
                .couples_all_times = true,
                .estimated_dofs = 1U};
    }
    block_plan.width = (*blk)->numColumns();
    return CompiledColumnResult{
            .column = CompiledColumn{
                    cs.name,
                    makeColumnRecipeSignature(cs),
                    expandBlockColumnNames(cs.name, **blk, single_spec),
                    ColumnExternalBinding{
                            .container_id = external_vid.value_or(VersionedEntityId{}).id,
                            .clock_id = external_clock_id},
                    std::move(block_plan)},
            .stencil = stencil};
}

[[nodiscard]] std::expected<CompiledColumnResult, PipelineError> compileBulkClockSampleColumn(
        ColumnSpec const & cs,
        VersionedEntityId const target_vid,
        VersionedEntityId const target_clock_vid,
        TransformPipeline pipeline) {
    CouplingStencil const stencil = pipeline.computeCouplingStencil();
    return CompiledColumnResult{
            .column = CompiledColumn{
                    cs.name,
                    makeColumnRecipeSignature(cs),
                    {cs.name},
                    ColumnExternalBinding{
                            .container_id = target_vid.id,
                            .clock_id = target_clock_vid.id},
                    BulkClockSampleColumn{
                            .target_vid = target_vid,
                            .target_clock_vid = target_clock_vid,
                            .pipeline = std::move(pipeline)}},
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
        return makeDesignError(
                PipelineErrorCode::InputTypeMismatch,
                "Gathered pipeline does not reduce target to float",
                cs.name);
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
            return makeDesignError(
                    PipelineErrorCode::ParameterParseError, w_loaded.error().what(), cs.name);
        }
        if (!w_loaded->empty()) {
            auto const w_chain =
                    Transforms::V2::resolveRowPipelineTypeChain(row_input_desc, w_loaded.value());
            if (!w_chain.all_valid || w_loaded->hasRangeReduction() ||
                w_chain.output_element_type != std::type_index(typeid(ClockTicksInterval))) {
                return makeDesignError(
                        PipelineErrorCode::InputTypeMismatch,
                        "window_pipeline must output ClockTicksInterval",
                        cs.name);
            }
            gather.step0_takes_entity_id = headStepTakesEntityId(w_loaded.value());
            win_stencil = w_loaded->computeCouplingStencil();
            gather.window_cache_key = rfl::json::write(*cs.window_pipeline);
            gather.window_pipeline = std::move(w_loaded.value());
        }
    }
    if (!gather.window_pipeline.has_value()) {
        if (row_input_desc.dereferenced_value_type != std::type_index(typeid(ClockTicksInterval))) {
            return makeDesignError(
                    PipelineErrorCode::InputTypeMismatch,
                    "Non-interval row source requires window_pipeline",
                    cs.name);
        }
        gather.window_cache_key = "identity";
    }

    return CompiledColumnResult{
            .column = CompiledColumn{
                    cs.name,
                    makeColumnRecipeSignature(cs),
                    {cs.name},
                    ColumnExternalBinding{.container_id = target_vid.id, .clock_id = target_clock_id},
                    std::move(gather)},
            .stencil = Entity::Lineage::composeCouplingStencils(win_stencil, slice_stencil)};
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
        return makeDesignError(
                PipelineErrorCode::InputTypeMismatch,
                "Column pipeline failed type validation",
                cs.name);
    }

    std::string recipe_sig = makeColumnRecipeSignature(cs);
    ColumnExternalBinding const ext_binding{
            .container_id = sample_target.observed_id,
            .clock_id = sample_target.clock_id};
    if (is_cohort) {
        return CompiledColumnResult{
                .column = CompiledColumn{
                        cs.name,
                        std::move(recipe_sig),
                        {cs.name},
                        ext_binding,
                        CohortScalarColumn{.pipeline = std::move(pipeline)}},
                .stencil = stencil};
    }
    bool const takes_entity = headStepTakesEntityId(pipeline);
    return CompiledColumnResult{
            .column = CompiledColumn{
                    cs.name,
                    std::move(recipe_sig),
                    {cs.name},
                    ext_binding,
                    ElementBatchColumn{
                            .pipeline = std::move(pipeline),
                            .step0_takes_entity_id = takes_entity}},
            .stencil = stencil};
}

}// namespace

CompiledColumn::CompiledColumn(
        std::string name,
        std::string recipe_signature,
        std::vector<std::string> expanded_names,
        ColumnExternalBinding const external_binding,
        PlanVariant plan) noexcept
    : _name(std::move(name)),
      _recipe_signature(std::move(recipe_signature)),
      _expanded_names(std::move(expanded_names)),
      _external_binding(external_binding),
      _plan(std::move(plan)) {}

bool CompiledColumn::isBlock() const noexcept {
    return std::holds_alternative<TensorBlockColumn>(_plan);
}

bool CompiledColumn::supportsDirtyRowCache(CompiledRowSource const & row_source) const {
    if (!row_source.supportsDirtyRowCache()) {
        return false;
    }
    return std::visit(
            Overloaded{
                    [](ElementBatchColumn const & eb) { return !eb.pipeline.hasPreReductions(); },
                    [](CohortScalarColumn const & cs) { return !cs.pipeline.hasPreReductions(); },
                    [](IntervalGatherColumn const & ig) {
                        bool const win_pre =
                                ig.window_pipeline.has_value() &&
                                ig.window_pipeline->hasPreReductions();
                        return !win_pre && !ig.slice_pipeline.hasPreReductions();
                    },
                    [](BulkClockSampleColumn const &) { return true; },
                    [](TensorBlockColumn const &) { return false; }},
            _plan);
}

DirtyRowColumnDeps CompiledColumn::buildDirtyRowDeps(CompiledRowSource const & row_source) const {
    DirtyRowColumnDeps deps{
            .column_name = _name,
            .recipe_signature = _recipe_signature};
    row_source.populateDirtyRowDeps(deps);
    appendUniqueValidId(deps.external_dep_ids, _external_binding.container_id);
    appendUniqueValidId(deps.external_dep_ids, _external_binding.clock_id);
    return deps;
}

std::expected<std::shared_ptr<TensorData>, PipelineError> CompiledColumn::evaluateBlock(
        CompiledRowSource const & row_source,
        std::size_t const expected_rows,
        IPayloadProvider const & payloads,
        PayloadResolutionMode const mode) const {
    auto const * blk = std::get_if<TensorBlockColumn>(&_plan);
    if (blk == nullptr) {
        return makeDesignError(
                PipelineErrorCode::UnsupportedOperation,
                "Scalar column cannot be evaluated as a TensorData block",
                _name);
    }
    return evaluateTensorBlockPlan(*blk, row_source, expected_rows, _name, payloads, mode);
}

std::expected<std::vector<float>, PipelineError> CompiledColumn::evaluateScalar(
        CompiledRowSource const & row_source,
        ExtractedRowAxis const & rows,
        IPayloadProvider const & payloads,
        PayloadResolutionMode const mode,
        WindowMemoMap * const win_cache) const {
    ComputeContext const ctx = makeDesignComputeContext(payloads);
    return std::visit(
            Overloaded{
                    [&](ElementBatchColumn const & eb)
                            -> std::expected<std::vector<float>, PipelineError> {
                        auto out = eb.pipeline.executeElementBatch(
                                rows.step0Batch(eb.step0_takes_entity_id), ctx);
                        if (!out.has_value()) {
                            return std::unexpected(std::move(out.error()));
                        }
                        auto * floats = std::get_if<std::vector<float>>(&*out);
                        if (floats == nullptr) {
                            return makeDesignError(
                                    PipelineErrorCode::OutputTypeMismatch,
                                    "Expected float batch",
                                    _name);
                        }
                        return std::move(*floats);
                    },
                    [&](CohortScalarColumn const & cs)
                            -> std::expected<std::vector<float>, PipelineError> {
                        if (!row_source.isContainerCohort()) {
                            return makeDesignError(
                                    PipelineErrorCode::InputTypeMismatch,
                                    "Expected ContainerCohort row source",
                                    _name);
                        }
                        auto const member_vids = row_source.cohortMemberVids();
                        std::vector<float> out;
                        out.reserve(member_vids.size());
                        for (VersionedEntityId const member_vid: member_vids) {
                            auto const member = resolveDesignPayload(payloads, member_vid, mode);
                            if (!member.has_value()) {
                                return makeDesignError(
                                        PipelineErrorCode::MissingInputSource,
                                        "Cohort container unavailable",
                                        _name);
                            }
                            auto val = Gather::executeContainerPipelineToScalar(
                                    *member, cs.pipeline, ctx);
                            if (!val.has_value()) {
                                if (val.error().code == PipelineErrorCode::NullContainerOutput) {
                                    out.push_back(std::numeric_limits<float>::quiet_NaN());
                                    continue;
                                }
                                return std::unexpected(std::move(val.error()));
                            }
                            out.push_back(*val);
                        }
                        return out;
                    },
                    [&](IntervalGatherColumn const & ig)
                            -> std::expected<std::vector<float>, PipelineError> {
                        auto const target = resolveDesignPayload(payloads, ig.target_vid, mode);
                        if (!target.has_value()) {
                            return makeDesignError(
                                    PipelineErrorCode::MissingInputSource,
                                    "Column source unavailable",
                                    _name);
                        }
                        std::vector<ClockTicksInterval> local_windows;
                        std::span<ClockTicksInterval const> windows;
                        if (win_cache != nullptr) {
                            auto it = win_cache->find(ig.window_cache_key);
                            if (it == win_cache->end()) {
                                auto w = computeGatherWindows(ig, rows, ctx, _name);
                                if (!w.has_value()) {
                                    return std::unexpected(std::move(w.error()));
                                }
                                it = win_cache->emplace(ig.window_cache_key, std::move(*w)).first;
                            }
                            windows = it->second;
                        } else {
                            auto w = computeGatherWindows(ig, rows, ctx, _name);
                            if (!w.has_value()) {
                                return std::unexpected(std::move(w.error()));
                            }
                            local_windows = std::move(*w);
                            windows = local_windows;
                        }
                        return Gather::gatherAndExecutePipelineOnClockWindows(
                                *target, windows, ig.slice_pipeline, ig.half_open, ctx);
                    },
                    [&](BulkClockSampleColumn const & bs)
                            -> std::expected<std::vector<float>, PipelineError> {
                        auto const target = resolveDesignPayload(payloads, bs.target_vid, mode);
                        if (!target.has_value()) {
                            return makeDesignError(
                                    PipelineErrorCode::MissingInputSource,
                                    "Column source unavailable",
                                    _name);
                        }
                        DataTypeVariant series_var = *target;
                        if (!bs.pipeline.empty()) {
                            auto out = Transforms::V2::executePipeline(*target, bs.pipeline, ctx);
                            if (!out.has_value()) {
                                return std::unexpected(std::move(out.error()));
                            }
                            series_var = std::move(*out);
                        }
                        auto const fallback_tf =
                                resolveDesignClock(payloads, bs.target_clock_vid, mode);
                        return sampleFloatSeriesAtRowAxis(series_var, rows, fallback_tf, _name);
                    },
                    [&](TensorBlockColumn const &) -> std::expected<std::vector<float>, PipelineError> {
                        return makeDesignError(
                                PipelineErrorCode::UnsupportedOperation,
                                "Block column requires block evaluator",
                                _name);
                    }},
            _plan);
}

std::expected<std::vector<float>, PipelineError> CompiledColumn::evaluateScalarSubset(
        CompiledRowSource const & row_source,
        std::span<EntityId const> const dirty_ids,
        IPayloadProvider const & payloads) const {
    ComputeContext const ctx = makeDesignComputeContext(payloads);
    if (auto const * cs = std::get_if<CohortScalarColumn>(&_plan)) {
        std::vector<float> out;
        out.reserve(dirty_ids.size());
        for (EntityId const cid: dirty_ids) {
            auto const member = payloads.getLatestPayload(cid);
            if (!member.has_value()) {
                return makeDesignError(
                        PipelineErrorCode::MissingInputSource,
                        "Cohort container unavailable",
                        _name);
            }
            auto val = Gather::executeContainerPipelineToScalar(*member, cs->pipeline, ctx);
            if (!val.has_value()) {
                if (val.error().code == PipelineErrorCode::NullContainerOutput) {
                    out.push_back(std::numeric_limits<float>::quiet_NaN());
                    continue;
                }
                return std::unexpected(std::move(val.error()));
            }
            out.push_back(*val);
        }
        return out;
    }

    auto const & row_input_desc = row_source.inputDescriptor();
    auto shared_ids =
            std::make_shared<std::vector<EntityId> const>(dirty_ids.begin(), dirty_ids.end());
    bool const takes_entity_id = std::visit(
            Overloaded{
                    [](ElementBatchColumn const & eb) { return eb.step0_takes_entity_id; },
                    [](IntervalGatherColumn const & ig) { return ig.step0_takes_entity_id; },
                    [](auto const &) { return false; }},
            _plan);
    if (takes_entity_id) {
        ExtractedRowAxis const id_only_rows{
                .values = BatchVariant{std::vector<float>(dirty_ids.size(), 0.0f)},
                .entity_ids = shared_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(shared_ids, nullptr),
                .input_descriptor = row_input_desc,
                .num_rows = dirty_ids.size()};
        return evaluateScalar(
                row_source, id_only_rows, payloads, PayloadResolutionMode::LiveLatest, nullptr);
    }

    EntityKind const kind = row_input_desc.entity_kind.value_or(EntityKind::ContainerEntity);
    auto subset_rows = extractEntityGroupRows(
            shared_ids, kind, payloads, {}, PayloadResolutionMode::LiveLatest);
    if (!subset_rows.has_value()) {
        return std::unexpected(std::move(subset_rows.error()));
    }
    return evaluateScalar(
            row_source, *subset_rows, payloads, PayloadResolutionMode::LiveLatest, nullptr);
}

std::expected<CompiledColumnResult, PipelineError> compileOneColumn(
        ColumnSpec const & cs,
        std::uint16_t const slot_idx,
        bool const single_spec,
        CompiledRowSource const & row_source,
        std::size_t const num_rows,
        CompileSlotResolver & resolver) {
    auto loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
            cs.pipeline, /*allow_empty=*/true);
    if (!loaded) {
        return makeDesignError(
                PipelineErrorCode::ParameterParseError, loaded.error().what(), cs.name);
    }
    TransformPipeline pipeline = std::move(loaded.value());
    bool const is_cohort = row_source.isContainerCohort();
    auto const & row_input_desc = row_source.inputDescriptor();

    if (!cs.source_key.empty()) {
        if (is_cohort) {
            return makeDesignError(
                    PipelineErrorCode::InputTypeMismatch,
                    "ContainerCohort columns evaluate cohort containers directly",
                    cs.name);
        }
        auto ext = resolver.resolveContainer(slot_idx, cs.source_key);
        if (!ext.has_value()) {
            return makeDesignError(
                    PipelineErrorCode::MissingInputSource, "Column source not found", cs.name);
        }
        std::type_index const target_type = TypeTraits::variantContainerTypeIndex(ext->payload);
        resolver.recordResolvedContainer(slot_idx, *ext);

        if (!cs.window_pipeline.has_value() && pipelineOutputsTensorBlock(target_type, pipeline)) {
            return compileTensorBlockColumn(
                    cs, ext->container_vid, ext->clock_vid.id, std::move(pipeline),
                    single_spec, row_source, num_rows, resolver);
        }
        if (!cs.window_pipeline.has_value() &&
            row_input_desc.dereferenced_value_type == std::type_index(typeid(ClockTicks)) &&
            pipelineOutputsBulkFloatSeries(target_type, pipeline)) {
            return compileBulkClockSampleColumn(
                    cs, ext->container_vid, ext->clock_vid, std::move(pipeline));
        }
        CouplingStencil const slice_stencil = pipeline.computeCouplingStencil();
        return compileIntervalGatherColumn(
                cs, ext->container_vid, ext->clock_vid.id, target_type,
                std::move(pipeline), row_input_desc, slice_stencil);
    }

    if (cs.window_pipeline.has_value()) {
        return makeDesignError(
                PipelineErrorCode::ParameterParseError,
                "window_pipeline requires source_key",
                cs.name);
    }
    if (auto const * dc = row_source.asDataContainer();
        dc != nullptr && pipelineOutputsTensorBlock(dc->output_container_type, pipeline)) {
        return compileTensorBlockColumn(
                cs, std::nullopt, dc->clock_vid.id, std::move(pipeline),
                single_spec, row_source, num_rows, resolver);
    }
    return compileDirectScalarColumn(
            cs, slot_idx, std::move(pipeline), row_input_desc, is_cohort, resolver);
}

}// namespace Neuralyzer::TensorDesign::detail

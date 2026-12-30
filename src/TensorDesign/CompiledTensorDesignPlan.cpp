/**
 * @file CompiledTensorDesignPlan.cpp
 * @brief Implementation of `CompiledTensorDesignPlan` shared compiler and lazy/materialized evaluators
 */
#include "TensorDesign/CompiledTensorDesignPlan.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Entity/EntityRegistry.hpp"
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
using Entity::Lineage::OpInputEdge;
using Entity::Lineage::OpInputKind;
using Entity::Lineage::OpNode;
using Transforms::V2::BatchVariant;
using Transforms::V2::ComputeContext;
using Transforms::V2::ElementRegistry;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::RowInputDescriptor;
using Transforms::V2::SampleAtTickParams;
using Transforms::V2::TransformPipeline;

[[nodiscard]] std::unexpected<PipelineError> fail(
        PipelineErrorCode const code, std::string msg, std::string op = {}) {
    return std::unexpected(PipelineError{
            .code = code,
            .operation_name = std::move(op),
            .message = std::move(msg)});
}

[[nodiscard]] std::optional<DataTypeVariant> resolvePayload(
        IPayloadProvider const & payloads, VersionedEntityId const vid, bool const prefer_latest) {
    if (!vid.id.isValid()) return std::nullopt;
    if (!prefer_latest && vid.version != 0U) {
        if (auto exact = payloads.getPayload(vid); exact.has_value()) return exact;
    }
    return payloads.getLatestPayload(vid.id);
}

[[nodiscard]] std::shared_ptr<TimeFrame> resolveClock(
        IPayloadProvider const & payloads, VersionedEntityId const vid, bool const prefer_latest) {
    if (!vid.id.isValid()) return nullptr;
    if (!prefer_latest && vid.version != 0U) {
        if (auto exact = payloads.getClock(vid)) return exact;
    }
    return payloads.getClock(vid.id);
}

struct CompiledColumn {
    std::string name;
    bool is_gathered = false;
    bool step0_takes_entity_id = false;
    bool half_open = false;
    VersionedEntityId external_vid{};
    std::optional<TransformPipeline> window_pipeline;
    std::string window_cache_key;
    TransformPipeline pipeline;
};

[[nodiscard]] bool headStepTakesEntityId(TransformPipeline const & pipe) {
    if (pipe.empty()) return false;
    auto const * meta = ElementRegistry::instance().getMetadata(pipe.getStepName(0U));
    return meta != nullptr && meta->input_type == std::type_index(typeid(EntityId));
}

[[nodiscard]] std::expected<void, PipelineError> validateSpecHeader(DesignSpec const & spec) {
    if (spec.columns.empty()) {
        return fail(PipelineErrorCode::EmptyPipeline, "DesignSpec must define at least one column");
    }
    std::unordered_set<std::string> names;
    for (auto const & c: spec.columns) {
        if (c.name.empty() || !names.insert(c.name).second) {
            return fail(PipelineErrorCode::ParameterParseError, "Column names must be non-empty and unique", c.name);
        }
    }
    auto const & rs = spec.row_source;
    if (rs.row_pipeline.has_value() || rs.kind == RowSourceKind::EntityGroup) {
        return fail(PipelineErrorCode::UnsupportedOperation, "row_pipeline and EntityGroup are not yet enabled");
    }
    bool const ok_data = (rs.kind == RowSourceKind::DataContainer && !rs.data_key.empty() &&
                          rs.time_key.empty() && rs.group_id == 0U);
    bool const ok_time = (rs.kind == RowSourceKind::TimeFrame && !rs.time_key.empty() &&
                          rs.data_key.empty() && rs.group_id == 0U);
    if (ok_data || ok_time) return {};
    return fail(rs.kind == RowSourceKind::None ? PipelineErrorCode::MissingInputSource
                                               : PipelineErrorCode::ParameterParseError,
                "Invalid RowSourceSpec kind or conflicting active handle fields");
}

}// namespace

struct CompiledTensorDesignPlan::Impl {
    DesignSpec design_spec;
    RowInputDescriptor row_input_desc{};
    VersionedEntityId row_container_vid{};
    VersionedEntityId row_clock_vid{};
    std::vector<CompiledColumn> columns;
    ResolvedTensorDesignProvenance provenance;

    [[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractRows(
            IPayloadProvider const & payloads, bool const prefer_latest) const {
        if (design_spec.row_source.kind == RowSourceKind::TimeFrame) {
            return extractTimeFrameRows(resolveClock(payloads, row_clock_vid, prefer_latest));
        }
        auto const p = resolvePayload(payloads, row_container_vid, prefer_latest);
        if (!p.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Row source payload unavailable");
        return extractContainerRows(*p);
    }

    [[nodiscard]] static std::expected<std::vector<float>, PipelineError> evaluateColumn(
            CompiledColumn const & col,
            ExtractedRowAxis const & rows,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            bool const prefer_latest,
            std::unordered_map<std::string, std::vector<ClockTicksInterval>> * win_cache) {
        ComputeContext ctx{.payload_provider = &payloads, .entity_registry = &registry};
        BatchVariant step0 = (col.step0_takes_entity_id && rows.entity_ids != nullptr)
                                     ? BatchVariant{*rows.entity_ids}
                                     : BatchVariant{rows.values};

        if (!col.is_gathered) {
            auto out = col.pipeline.executeElementBatch(std::move(step0), ctx);
            if (!out.has_value()) return std::unexpected(std::move(out.error()));
            auto * floats = std::get_if<std::vector<float>>(&*out);
            if (floats == nullptr) return fail(PipelineErrorCode::OutputTypeMismatch, "Expected float batch", col.name);
            return std::move(*floats);
        }

        auto const target = resolvePayload(payloads, col.external_vid, prefer_latest);
        if (!target.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Column source unavailable", col.name);

        auto compute_windows = [&]() -> std::expected<std::vector<ClockTicksInterval>, PipelineError> {
            BatchVariant w_batch = std::move(step0);
            if (col.window_pipeline.has_value()) {
                auto r = col.window_pipeline->executeElementBatch(std::move(w_batch), ctx);
                if (!r.has_value()) return std::unexpected(std::move(r.error()));
                w_batch = std::move(*r);
            }
            auto * w_vec = std::get_if<std::vector<ClockTicksInterval>>(&w_batch);
            if (w_vec == nullptr) return fail(PipelineErrorCode::OutputTypeMismatch, "Expected ClockTicksInterval", col.name);
            return std::move(*w_vec);
        };

        if (win_cache != nullptr) {
            auto it = win_cache->find(col.window_cache_key);
            if (it == win_cache->end()) {
                auto w = compute_windows();
                if (!w.has_value()) return std::unexpected(std::move(w.error()));
                it = win_cache->emplace(col.window_cache_key, std::move(*w)).first;
            }
            return Gather::gatherAndExecutePipelineOnClockWindows(*target, it->second, col.pipeline, col.half_open, ctx);
        }
        auto w = compute_windows();
        if (!w.has_value()) return std::unexpected(std::move(w.error()));
        return Gather::gatherAndExecutePipelineOnClockWindows(*target, *w, col.pipeline, col.half_open, ctx);
    }

    [[nodiscard]] static std::expected<std::shared_ptr<Impl>, PipelineError> compile(
            DesignSpec const & spec,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            std::span<OpInputEdge const> slot_edges);
};

std::expected<DesignSpec, PipelineError> parseDesignSpecJson(std::string_view const json) {
    auto parsed = rfl::json::read<DesignSpec, rfl::DefaultIfMissing>(std::string{json});
    if (!parsed) return fail(PipelineErrorCode::ParameterParseError, parsed.error().what());
    return std::move(parsed.value());
}

std::string serializeDesignSpecJson(DesignSpec const & spec) { return rfl::json::write(spec); }

std::expected<std::shared_ptr<CompiledTensorDesignPlan::Impl>, PipelineError>
CompiledTensorDesignPlan::Impl::compile(
        DesignSpec const & spec,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::span<OpInputEdge const> const slot_edges) {
    if (auto ok = validateSpecHeader(spec); !ok.has_value()) return std::unexpected(std::move(ok.error()));

    bool const prefer_latest = slot_edges.empty();
    auto const find_edge = [slot_edges](std::uint16_t const slot, OpInputKind const kind)
            -> std::optional<VersionedEntityId> {
        for (OpInputEdge const & e: slot_edges) {
            if (e.input_slot_idx == slot && e.kind == kind) return e.source;
        }
        return std::nullopt;
    };
    auto const resolve_container = [&](std::uint16_t const slot, std::string_view const key, EntityId const id)
            -> std::optional<std::tuple<DataTypeVariant, VersionedEntityId, VersionedEntityId>> {
        VersionedEntityId const vid = find_edge(slot, OpInputKind::DataContainer)
                                              .value_or(registry.versionedId(id.isValid() ? id : registry.findContainerByKey(key)));
        auto p = resolvePayload(payloads, vid, prefer_latest);
        if (!p.has_value()) return std::nullopt;
        VersionedEntityId clk = find_edge(slot, OpInputKind::TimeFrameClock).value_or(VersionedEntityId{});
        if (!clk.isValid()) {
            if (auto const m = registry.containerMeta(vid.id); m.has_value() && m->clock_entity_id.isValid()) {
                clk = registry.versionedId(m->clock_entity_id);
            }
        }
        return std::make_tuple(std::move(*p), vid, clk);
    };

    auto impl = std::make_shared<CompiledTensorDesignPlan::Impl>();
    impl->design_spec = spec;
    std::expected<ExtractedRowAxis, PipelineError> rows_res = fail(PipelineErrorCode::MissingInputSource, "");

    if (spec.row_source.kind == RowSourceKind::TimeFrame) {
        impl->row_clock_vid = find_edge(0U, OpInputKind::TimeFrameClock)
                                      .value_or(registry.versionedId(registry.findTimeFrameByKey(spec.row_source.time_key)));
        rows_res = extractTimeFrameRows(resolveClock(payloads, impl->row_clock_vid, prefer_latest));
    } else {
        auto rc = resolve_container(0U, spec.row_source.data_key, EntityId{0});
        if (!rc.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Row source not found");
        impl->row_container_vid = std::get<1>(*rc);
        impl->row_clock_vid = std::get<2>(*rc);
        rows_res = extractContainerRows(std::get<0>(*rc));
    }
    if (!rows_res.has_value()) return std::unexpected(std::move(rows_res.error()));

    impl->row_input_desc = rows_res->input_descriptor;
    auto & prov = impl->provenance;
    prov.row_mapping = AffineBijection1To1{.element_count = rows_res->num_rows};

    std::unordered_set<EntityId> recorded_clocks;
    if (impl->row_container_vid.isValid()) {
        prov.input_edges.push_back({.source = impl->row_container_vid, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U});
    }
    if (impl->row_clock_vid.isValid()) {
        prov.input_edges.push_back({.source = impl->row_clock_vid, .kind = OpInputKind::TimeFrameClock, .input_slot_idx = 0U});
        recorded_clocks.insert(impl->row_clock_vid.id);
    }

    for (std::size_t c = 0U; c < spec.columns.size(); ++c) {
        auto const & cs = spec.columns[c];
        auto const slot_idx = static_cast<std::uint16_t>(c + 1U);
        auto loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(cs.pipeline, /*allow_empty=*/true);
        if (!loaded) return fail(PipelineErrorCode::ParameterParseError, loaded.error().what(), cs.name);

        CompiledColumn col{.name = cs.name, .is_gathered = !cs.source_key.empty(), .half_open = cs.half_open, .pipeline = std::move(loaded.value())};
        CouplingStencil col_stencil = col.pipeline.computeCouplingStencil();
        auto const record_ext = [&](VersionedEntityId const vid, VersionedEntityId const clk_vid) {
            col.external_vid = vid;
            if (vid.isValid()) prov.input_edges.push_back({.source = vid, .kind = OpInputKind::DataContainer, .input_slot_idx = slot_idx});
            if (clk_vid.isValid() && recorded_clocks.insert(clk_vid.id).second) {
                prov.input_edges.push_back({.source = clk_vid, .kind = OpInputKind::TimeFrameClock, .input_slot_idx = slot_idx});
            }
        };

        if (col.is_gathered) {
            auto ext = resolve_container(slot_idx, cs.source_key, EntityId{0});
            if (!ext.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Column source not found", cs.name);
            std::type_index const target_type = TypeTraits::variantContainerTypeIndex(std::get<0>(*ext));
            if (!Gather::supportsIntervalGather(target_type) || !Transforms::V2::pipelineProducesFloat(target_type, col.pipeline)) {
                return fail(PipelineErrorCode::InputTypeMismatch, "Gathered pipeline does not reduce target to float", cs.name);
            }
            record_ext(std::get<1>(*ext), std::get<2>(*ext));

            CouplingStencil win_stencil{IntervalWindowCoupling{}};
            if (cs.window_pipeline.has_value()) {
                auto w_loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(*cs.window_pipeline, /*allow_empty=*/true);
                if (!w_loaded) return fail(PipelineErrorCode::ParameterParseError, w_loaded.error().what(), cs.name);
                if (!w_loaded->empty()) {
                    auto const w_chain = Transforms::V2::resolveRowPipelineTypeChain(impl->row_input_desc, w_loaded.value());
                    if (!w_chain.all_valid || w_loaded->hasRangeReduction() ||
                        w_chain.output_element_type != std::type_index(typeid(ClockTicksInterval))) {
                        return fail(PipelineErrorCode::InputTypeMismatch, "window_pipeline must output ClockTicksInterval", cs.name);
                    }
                    col.step0_takes_entity_id = headStepTakesEntityId(w_loaded.value());
                    win_stencil = w_loaded->computeCouplingStencil();
                    col.window_cache_key = rfl::json::write(*cs.window_pipeline);
                    col.window_pipeline = std::move(w_loaded.value());
                }
            }
            if (!col.window_pipeline.has_value()) {
                if (impl->row_input_desc.dereferenced_value_type != std::type_index(typeid(ClockTicksInterval))) {
                    return fail(PipelineErrorCode::InputTypeMismatch, "Non-interval row source requires window_pipeline", cs.name);
                }
                col.window_cache_key = "identity";
            }
            col_stencil = Entity::Lineage::composeCouplingStencils(win_stencil, col_stencil);
        } else {
            if (cs.window_pipeline.has_value()) {
                return fail(PipelineErrorCode::ParameterParseError, "window_pipeline requires source_key", cs.name);
            }
            col.step0_takes_entity_id = headStepTakesEntityId(col.pipeline);
            std::optional<std::type_index> sample_target_type;
            for (std::size_t s = 0U; s < col.pipeline.size(); ++s) {
                auto const & step = col.pipeline.getStep(s);
                if (step.transform_name == "SampleAtTick") {
                    if (auto const * sp = std::any_cast<SampleAtTickParams>(&step.params)) {
                        if (auto ext = resolve_container(slot_idx, sp->source_key, EntityId{sp->resolved_source_id}); ext.has_value()) {
                            SampleAtTickParams bound = *sp;
                            bound.resolved_source_id = std::get<1>(*ext).id.id;
                            step.params = bound;
                            sample_target_type = TypeTraits::variantContainerTypeIndex(std::get<0>(*ext));
                            record_ext(std::get<1>(*ext), std::get<2>(*ext));
                        }
                    }
                }
            }
            auto const lookup = [&sample_target_type](std::string_view, EntityId) { return sample_target_type; };
            auto const chain = Transforms::V2::resolveRowPipelineTypeChain(impl->row_input_desc, col.pipeline, lookup);
            if (!chain.all_valid || !Transforms::V2::rowPipelineProducesColumnBlock(impl->row_input_desc, col.pipeline, lookup)) {
                return fail(PipelineErrorCode::InputTypeMismatch, "Column pipeline failed type validation", cs.name);
            }
            if (chain.output_container_type == std::type_index(typeid(TensorData))) {
                return fail(PipelineErrorCode::UnsupportedOperation, "Multi-column TensorData blocks not yet enabled", cs.name);
            }
        }

        prov.composed_stencil = (c == 0U) ? col_stencil
                                          : Entity::Lineage::unionCouplingStencils(prov.composed_stencil, col_stencil);
        std::vector<EntityId> observed;
        if (impl->row_container_vid.id.isValid()) observed.push_back(impl->row_container_vid.id);
        if (col.external_vid.id.isValid() && std::ranges::find(observed, col.external_vid.id) == observed.end()) {
            observed.push_back(col.external_vid.id);
        }
        prov.per_column_observed_entities.push_back(std::move(observed));
        impl->columns.push_back(std::move(col));
    }
    return impl;
}

CompiledTensorDesignPlan::CompiledTensorDesignPlan(std::shared_ptr<Impl const> impl) noexcept
    : _impl(std::move(impl)) {}

std::expected<CompiledTensorDesignPlan, PipelineError>
CompiledTensorDesignPlan::compileFromSpec(DataManager const & dm, DesignSpec const & spec) {
    auto impl = Impl::compile(spec, dm, *dm.getEntityRegistry(), {});
    if (!impl.has_value()) return std::unexpected(std::move(impl.error()));
    return CompiledTensorDesignPlan{std::move(*impl)};
}

std::expected<CompiledTensorDesignPlan, PipelineError> CompiledTensorDesignPlan::compileFromOpNode(
        OpNode const & op,
        IPayloadProvider const & base_payloads,
        EntityRegistry const & registry,
        EntityGroupManager const * /*groups*/) {
    if (op.steps.empty() || op.steps.front().operation_name != "TensorDesign") {
        return fail(PipelineErrorCode::ParameterParseError, "OpNode does not carry a TensorDesign step recipe");
    }
    auto spec = parseDesignSpecJson(op.steps.front().params_json);
    if (!spec.has_value()) return std::unexpected(std::move(spec.error()));
    auto impl = Impl::compile(*spec, base_payloads, registry, op.inputs);
    if (!impl.has_value()) return std::unexpected(std::move(impl.error()));
    return CompiledTensorDesignPlan{std::move(*impl)};
}

DesignSpec const & CompiledTensorDesignPlan::spec() const noexcept { return _impl->design_spec; }
RowInputDescriptor CompiledTensorDesignPlan::rowInputDescriptor() const noexcept { return _impl->row_input_desc; }
ResolvedTensorDesignProvenance const & CompiledTensorDesignPlan::provenance() const noexcept { return _impl->provenance; }

std::expected<TensorData, PipelineError> CompiledTensorDesignPlan::buildLazy(
        IPayloadProvider const & payloads, EntityRegistry const & registry, DataManager * dm_for_observers) const {
    auto initial_rows = _impl->extractRows(payloads, /*prefer_latest=*/true);
    if (!initial_rows.has_value()) return std::unexpected(std::move(initial_rows.error()));

    std::size_t const num_rows = initial_rows->num_rows;
    std::shared_ptr<Impl const> const shared_impl = _impl;
    std::vector<ColumnSource> sources;
    sources.reserve(_impl->columns.size());

    for (std::size_t c = 0U; c < _impl->columns.size(); ++c) {
        sources.push_back(ColumnSource{
                .name = _impl->columns[c].name,
                .provider = [shared_impl, c, num_rows, &payloads, &registry]() -> std::vector<float> {
                    float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
                    auto live_rows = shared_impl->extractRows(payloads, /*prefer_latest=*/true);
                    if (!live_rows.has_value() || live_rows->num_rows != num_rows) {
                        return std::vector<float>(num_rows, kNaN);
                    }
                    auto res = Impl::evaluateColumn(
                            shared_impl->columns[c], *live_rows, payloads, registry, /*prefer_latest=*/true, nullptr);
                    if (!res.has_value() || res->size() != num_rows) {
                        spdlog::warn("TensorDesign lazy column '{}' failed; returning NaN", shared_impl->columns[c].name);
                        return std::vector<float>(num_rows, kNaN);
                    }
                    return std::move(*res);
                },
                .cache = {}});
    }

    InvalidationWiringFn wiring;
    if (dm_for_observers != nullptr) {
        wiring = TensorBuilders::buildInvalidationWiringFnForColumnEntities(
                *dm_for_observers, _impl->provenance.per_column_observed_entities);
    }
    return TensorData::createFromLazyColumns(num_rows, std::move(sources), std::move(initial_rows->row_descriptor), wiring);
}

std::expected<std::shared_ptr<TensorData>, PipelineError> CompiledTensorDesignPlan::evaluateMaterialized(
        IPayloadProvider const & payloads, EntityRegistry const & registry) const {
    auto rows = _impl->extractRows(payloads, /*prefer_latest=*/false);
    if (!rows.has_value()) return std::unexpected(std::move(rows.error()));

    std::size_t const num_rows = rows->num_rows;
    std::size_t const num_cols = _impl->columns.size();
    std::vector<float> flat_row_major(num_rows * num_cols, 0.0f);
    std::vector<std::string> col_names;
    col_names.reserve(num_cols);
    std::unordered_map<std::string, std::vector<ClockTicksInterval>> win_cache;

    for (std::size_t c = 0U; c < num_cols; ++c) {
        auto const & col = _impl->columns[c];
        col_names.push_back(col.name);
        auto vals = Impl::evaluateColumn(col, *rows, payloads, registry, /*prefer_latest=*/false, &win_cache);
        if (!vals.has_value()) return std::unexpected(std::move(vals.error()));
        if (vals->size() != num_rows) {
            return fail(PipelineErrorCode::ShapeMismatch, "Column output row count mismatch", col.name);
        }
        for (std::size_t r = 0U; r < num_rows; ++r) flat_row_major[r * num_cols + c] = (*vals)[r];
    }
    return std::make_shared<TensorData>(
            TensorData::create2D(flat_row_major, num_rows, num_cols, std::move(rows->row_descriptor), std::move(col_names)));
}

}// namespace Neuralyzer::TensorDesign

/**
 * @file CompiledTensorDesignPlan.cpp
 * @brief Implementation of `CompiledTensorDesignPlan` shared compiler and lazy/materialized evaluators
 */
#include "TensorDesign/CompiledTensorDesignPlan.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Entity/EntityGroupManager.hpp"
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
    if (rs.row_pipeline.has_value() && rs.kind != RowSourceKind::DataContainer) {
        return fail(PipelineErrorCode::ParameterParseError,
                    "row_pipeline is only supported on DataContainer row sources");
    }
    bool const ok_data = (rs.kind == RowSourceKind::DataContainer && !rs.data_key.empty() &&
                          rs.time_key.empty() && rs.group_id == 0U);
    bool const ok_time = (rs.kind == RowSourceKind::TimeFrame && !rs.time_key.empty() &&
                          rs.data_key.empty() && rs.group_id == 0U);
    bool const ok_group = (rs.kind == RowSourceKind::EntityGroup && rs.group_id != 0U &&
                           rs.data_key.empty() && rs.time_key.empty());
    if (ok_data || ok_time || ok_group) return {};
    return fail(rs.kind == RowSourceKind::None ? PipelineErrorCode::MissingInputSource
                                               : PipelineErrorCode::ParameterParseError,
                "Invalid RowSourceSpec kind or conflicting active handle fields");
}

}// namespace

struct CompiledTensorDesignPlan::Impl {
    DesignSpec design_spec;
    RowInputDescriptor row_input_desc{};
    std::vector<VersionedEntityId> row_source_vids;
    VersionedEntityId row_clock_vid{};
    std::optional<TransformPipeline> row_pipeline;
    bool is_container_cohort = false;
    EntityKind group_entity_kind = EntityKind::ContainerEntity;
    std::shared_ptr<std::vector<EntityId> const> group_entity_ids;
    std::vector<CompiledColumn> columns;
    ResolvedTensorDesignProvenance provenance;

    [[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractRows(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            bool const prefer_latest,
            Transforms::V2::PipelineExecutionProvenance * out_row_prov = nullptr) const {
        if (design_spec.row_source.kind == RowSourceKind::TimeFrame) {
            return extractTimeFrameRows(resolveClock(payloads, row_clock_vid, prefer_latest));
        }
        if (design_spec.row_source.kind == RowSourceKind::EntityGroup) {
            if (is_container_cohort) {
                return ExtractedRowAxis{
                        .values = BatchVariant{std::vector<float>{}},
                        .entity_ids = group_entity_ids,
                        .row_descriptor = RowDescriptor::fromEntityIds(
                                group_entity_ids, resolveClock(payloads, row_clock_vid, prefer_latest)),
                        .input_descriptor = row_input_desc,
                        .num_rows = row_source_vids.size()};
            }
            return extractEntityGroupRows(
                    group_entity_ids, group_entity_kind, payloads, registry, row_source_vids, prefer_latest);
        }
        if (row_source_vids.empty()) {
            return fail(PipelineErrorCode::MissingInputSource, "Row source handle missing");
        }
        auto const p = resolvePayload(payloads, row_source_vids.front(), prefer_latest);
        if (!p.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Row source payload unavailable");
        if (!row_pipeline.has_value()) {
            return extractContainerRows(*p);
        }
        auto const src_rows = extractContainerRows(*p);
        Transforms::V2::PipelineExecutionProvenance local_prov;
        auto & rp = (out_row_prov != nullptr) ? *out_row_prov : local_prov;
        ComputeContext const ctx{.payload_provider = &payloads, .entity_registry = &registry};
        auto derived = Transforms::V2::executePipelineWithProvenance(*p, *row_pipeline, rp, ctx);
        if (!derived.has_value()) return std::unexpected(std::move(derived.error()));
        auto derived_rows = extractContainerRows(*derived);
        if (!derived_rows.has_value()) return derived_rows;
        if (src_rows.has_value()) {
            applyRowPipelineSurvivorIds(
                    *src_rows,
                    TypeTraits::variantContainerTypeIndex(*p),
                    *derived_rows,
                    TypeTraits::variantContainerTypeIndex(*derived),
                    rp.mapping);
        }
        return derived_rows;
    }

    [[nodiscard]] std::expected<std::vector<float>, PipelineError> evaluateColumn(
            CompiledColumn const & col,
            ExtractedRowAxis const & rows,
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            bool const prefer_latest,
            std::unordered_map<std::string, std::vector<ClockTicksInterval>> * win_cache) const {
        ComputeContext ctx{.payload_provider = &payloads, .entity_registry = &registry};
        if (is_container_cohort) {
            std::vector<float> out;
            out.reserve(row_source_vids.size());
            for (VersionedEntityId const member_vid: row_source_vids) {
                auto const member = resolvePayload(payloads, member_vid, prefer_latest);
                if (!member.has_value()) {
                    return fail(PipelineErrorCode::MissingInputSource, "Cohort container unavailable", col.name);
                }
                auto val = Gather::executeContainerPipelineToScalar(*member, col.pipeline, ctx);
                if (!val.has_value()) return std::unexpected(std::move(val.error()));
                out.push_back(*val);
            }
            return out;
        }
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
            EntityGroupManager const * groups,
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
        EntityGroupManager const * const groups,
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
    auto const clock_for_container = [&](EntityId const cid) -> VersionedEntityId {
        if (auto const m = registry.containerMeta(cid); m.has_value() && m->clock_entity_id.isValid()) {
            return registry.versionedId(m->clock_entity_id);
        }
        return {};
    };
    auto const resolve_container = [&](std::uint16_t const slot, std::string_view const key, EntityId const id)
            -> std::optional<std::tuple<DataTypeVariant, VersionedEntityId, VersionedEntityId>> {
        VersionedEntityId const vid = find_edge(slot, OpInputKind::DataContainer)
                                              .value_or(registry.versionedId(id.isValid() ? id : registry.findContainerByKey(key)));
        auto p = resolvePayload(payloads, vid, prefer_latest);
        if (!p.has_value()) return std::nullopt;
        VersionedEntityId clk = find_edge(slot, OpInputKind::TimeFrameClock).value_or(clock_for_container(vid.id));
        return std::make_tuple(std::move(*p), vid, clk);
    };

    auto impl = std::make_shared<CompiledTensorDesignPlan::Impl>();
    impl->design_spec = spec;
    auto & prov = impl->provenance;
    std::unordered_set<EntityId> recorded_clocks;
    auto const record_clock = [&](std::uint16_t const slot, VersionedEntityId const clk_vid) {
        if (clk_vid.isValid() && recorded_clocks.insert(clk_vid.id).second) {
            prov.input_edges.push_back({.source = clk_vid, .kind = OpInputKind::TimeFrameClock, .input_slot_idx = slot});
        }
    };

    CouplingStencil row_stencil{Entity::Lineage::PointwiseCoupling{}};
    std::expected<ExtractedRowAxis, PipelineError> rows_res = fail(PipelineErrorCode::MissingInputSource, "");

    if (spec.row_source.kind == RowSourceKind::TimeFrame) {
        impl->row_clock_vid = find_edge(0U, OpInputKind::TimeFrameClock)
                                      .value_or(registry.versionedId(registry.findTimeFrameByKey(spec.row_source.time_key)));
        record_clock(0U, impl->row_clock_vid);
        rows_res = extractTimeFrameRows(resolveClock(payloads, impl->row_clock_vid, prefer_latest));
        if (!rows_res.has_value()) return std::unexpected(std::move(rows_res.error()));
        impl->row_input_desc = rows_res->input_descriptor;
        prov.row_mapping = AffineBijection1To1{.element_count = rows_res->num_rows};
    } else if (spec.row_source.kind == RowSourceKind::DataContainer) {
        auto rc = resolve_container(0U, spec.row_source.data_key, EntityId{0});
        if (!rc.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Row source not found");
        impl->row_source_vids.push_back(std::get<1>(*rc));
        impl->row_clock_vid = std::get<2>(*rc);
        if (std::get<1>(*rc).isValid()) {
            prov.input_edges.push_back({.source = std::get<1>(*rc), .kind = OpInputKind::DataContainer, .input_slot_idx = 0U});
        }
        record_clock(0U, impl->row_clock_vid);

        if (spec.row_source.row_pipeline.has_value()) {
            auto rp_loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
                    *spec.row_source.row_pipeline, /*allow_empty=*/true);
            if (!rp_loaded) return fail(PipelineErrorCode::ParameterParseError, rp_loaded.error().what(), "row_pipeline");
            if (rp_loaded->hasRangeReduction()) {
                return fail(PipelineErrorCode::ParameterParseError, "row_pipeline cannot define a terminal range_reduction");
            }
            if (!rp_loaded->empty()) {
                impl->row_pipeline = std::move(rp_loaded.value());
            }
        }
        Transforms::V2::PipelineExecutionProvenance row_prov;
        rows_res = impl->extractRows(payloads, registry, prefer_latest, impl->row_pipeline ? &row_prov : nullptr);
        if (!rows_res.has_value()) return std::unexpected(std::move(rows_res.error()));
        impl->row_input_desc = rows_res->input_descriptor;
        prov.row_mapping = impl->row_pipeline ? std::move(row_prov.mapping)
                                              : Entity::Lineage::MappingDescriptor{AffineBijection1To1{.element_count = rows_res->num_rows}};
        if (impl->row_pipeline) row_stencil = row_prov.stencil;
    } else {
        GroupId const gid{spec.row_source.group_id};
        std::vector<EntityId> members;
        bool treat_as_cohort = false;
        if (groups != nullptr) {
            auto const gdesc = groups->getGroupDescriptor(gid);
            if (!gdesc.has_value()) return fail(PipelineErrorCode::MissingInputSource, "EntityGroup not found");
            if (gdesc->role == GroupRole::ContainerCohort) {
                treat_as_cohort = true;
                members = groups->resolveLiveCohortContainers(gid, registry);
            } else {
                members = groups->getLiveEntitiesInGroup(gid, registry);
            }
        } else {
            for (OpInputEdge const & e: slot_edges) {
                if (e.input_slot_idx == 0U && e.kind == OpInputKind::DataContainer && e.source.id.isValid()) {
                    impl->row_source_vids.push_back(e.source);
                    members.push_back(e.source.id);
                }
            }
            if (members.empty()) {
                return fail(PipelineErrorCode::MissingInputSource, "EntityGroupManager required to compile EntityGroup");
            }
            treat_as_cohort = true;
        }
        if (members.empty()) return fail(PipelineErrorCode::ShapeMismatch, "EntityGroup has no live members");

        std::vector<ResolvedEntityRouting> routing(members.size());
        registry.resolveBatchRouting(members, routing);
        EntityKind const kind0 = routing.front().kind;
        for (auto const & r: routing) {
            if (!r.alive || r.kind != kind0) {
                return fail(PipelineErrorCode::InputTypeMismatch, "EntityGroup must contain homogeneous live entities");
            }
        }
        if (kind0 == EntityKind::ContainerEntity) treat_as_cohort = true;
        impl->group_entity_ids = std::make_shared<std::vector<EntityId> const>(std::move(members));

        if (treat_as_cohort) {
            impl->is_container_cohort = true;
            if (impl->row_source_vids.empty()) {
                for (EntityId const cid: *impl->group_entity_ids) {
                    impl->row_source_vids.push_back(registry.versionedId(cid));
                }
            }
            std::optional<std::type_index> cohort_type;
            EntityId shared_clk{0};
            bool single_clk = true;
            for (VersionedEntityId const cvid: impl->row_source_vids) {
                auto p = resolvePayload(payloads, cvid, prefer_latest);
                if (!p.has_value()) return fail(PipelineErrorCode::MissingInputSource, "Cohort member payload unavailable");
                std::type_index const ti = TypeTraits::variantContainerTypeIndex(*p);
                if (!cohort_type.has_value()) {
                    cohort_type = ti;
                } else if (*cohort_type != ti) {
                    return fail(PipelineErrorCode::InputTypeMismatch, "ContainerCohort must contain homogeneous container types");
                }
                prov.input_edges.push_back({.source = cvid, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U});
                VersionedEntityId const clk = clock_for_container(cvid.id);
                record_clock(0U, clk);
                if (clk.id.isValid()) {
                    if (!shared_clk.isValid()) shared_clk = clk.id;
                    else if (shared_clk != clk.id)
                        single_clk = false;
                }
            }
            if (single_clk && shared_clk.isValid()) impl->row_clock_vid = registry.versionedId(shared_clk);
            impl->row_input_desc = {.entity_kind = EntityKind::ContainerEntity, .dereferenced_value_type = *cohort_type};
            prov.row_mapping = AffineBijection1To1{.element_count = impl->row_source_vids.size()};
        } else {
            impl->group_entity_kind = kind0;
            std::unordered_set<EntityId> seen_owners;
            for (auto const & r: routing) {
                if (r.owner_container_id.isValid() && r.kind != EntityKind::TimeEntity &&
                    seen_owners.insert(r.owner_container_id).second) {
                    VersionedEntityId const ovid = [&]() {
                        for (OpInputEdge const & e: slot_edges) {
                            if (e.input_slot_idx == 0U && e.kind == OpInputKind::DataContainer &&
                                e.source.id == r.owner_container_id) {
                                return e.source;
                            }
                        }
                        return registry.versionedId(r.owner_container_id);
                    }();
                    impl->row_source_vids.push_back(ovid);
                    prov.input_edges.push_back({.source = ovid, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U});
                }
                if (r.clock_entity_id.isValid()) record_clock(0U, registry.versionedId(r.clock_entity_id));
            }
            rows_res = impl->extractRows(payloads, registry, prefer_latest);
            if (!rows_res.has_value()) return std::unexpected(std::move(rows_res.error()));
            impl->row_input_desc = rows_res->input_descriptor;
            prov.row_mapping = Entity::Lineage::PiecewiseRunMap{};
        }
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
            if (impl->is_container_cohort) {
                return fail(PipelineErrorCode::InputTypeMismatch,
                            "ContainerCohort columns evaluate cohort containers directly",
                            cs.name);
            }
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

        col_stencil = Entity::Lineage::composeCouplingStencils(row_stencil, col_stencil);
        prov.composed_stencil = (c == 0U) ? col_stencil
                                          : Entity::Lineage::unionCouplingStencils(prov.composed_stencil, col_stencil);
        std::vector<EntityId> observed;
        for (VersionedEntityId const rvid: impl->row_source_vids) {
            if (rvid.id.isValid() && std::ranges::find(observed, rvid.id) == observed.end()) {
                observed.push_back(rvid.id);
            }
        }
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
    auto impl = Impl::compile(spec, dm, *dm.getEntityRegistry(), dm.getEntityGroupManager(), {});
    if (!impl.has_value()) return std::unexpected(std::move(impl.error()));
    return CompiledTensorDesignPlan{std::move(*impl)};
}

std::expected<CompiledTensorDesignPlan, PipelineError> CompiledTensorDesignPlan::compileFromOpNode(
        OpNode const & op,
        IPayloadProvider const & base_payloads,
        EntityRegistry const & registry,
        EntityGroupManager const * groups) {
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
        IPayloadProvider const & payloads, EntityRegistry const & registry, DataManager * dm_for_observers) const {
    auto initial_rows = _impl->extractRows(payloads, registry, /*prefer_latest=*/true);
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
                    auto live_rows = shared_impl->extractRows(payloads, registry, /*prefer_latest=*/true);
                    if (!live_rows.has_value() || live_rows->num_rows != num_rows) {
                        return std::vector<float>(num_rows, kNaN);
                    }
                    auto res = shared_impl->evaluateColumn(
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
    auto rows = _impl->extractRows(payloads, registry, /*prefer_latest=*/false);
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
        auto vals = _impl->evaluateColumn(col, *rows, payloads, registry, /*prefer_latest=*/false, &win_cache);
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

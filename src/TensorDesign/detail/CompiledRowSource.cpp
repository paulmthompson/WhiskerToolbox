/**
 * @file CompiledRowSource.cpp
 * @brief Implementation of `CompiledRowSource` compilation, extraction, and dependency tracking
 */
#include "TensorDesign/detail/CompiledRowSource.hpp"

#include "DataManager/detail/IPayloadProvider.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace Neuralyzer::TensorDesign::detail {

namespace {

using Entity::Lineage::AffineBijection1To1;
using Entity::Lineage::CouplingStencil;
using Entity::Lineage::MappingDescriptor;
using Entity::Lineage::OpInputEdge;
using Entity::Lineage::OpInputKind;
using Transforms::V2::BatchVariant;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::PipelineExecutionProvenance;
using Transforms::V2::RowInputDescriptor;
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

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractRowsFromBasePayload(
        DataTypeVariant const & base_payload,
        std::optional<TransformPipeline> const & row_pipeline,
        IPayloadProvider const & payloads,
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
            base_payload, *row_pipeline, prov, makeDesignComputeContext(payloads));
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

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileTimeFrameSource(
        RowSourceSpec const & rs,
        CompileSlotResolver & resolver) {
    VersionedEntityId const clk_vid =
            resolver.findEdge(0U, OpInputKind::TimeFrameClock)
                    .value_or(resolver.registry.versionedId(
                            resolver.registry.findTimeFrameByKey(rs.time_key)));
    resolver.recordClockEdge(0U, clk_vid);
    auto rows = extractTimeFrameRows(resolveDesignClock(resolver.payloads, clk_vid, resolver.mode));
    if (!rows.has_value()) {
        return std::unexpected(std::move(rows.error()));
    }
    return CompiledRowSourceBundle{
            .source = CompiledRowSource{TimeFrameRowSource{.clock_vid = clk_vid}, rows->input_descriptor},
            .num_rows = rows->num_rows,
            .row_mapping = AffineBijection1To1{.element_count = rows->num_rows}};
}

[[nodiscard]] std::expected<CompiledRowSourceBundle, PipelineError> compileDataContainerSource(
        RowSourceSpec const & rs,
        CompileSlotResolver & resolver) {
    auto rc = resolver.resolveContainer(0U, rs.data_key);
    if (!rc.has_value()) {
        return makeDesignError(PipelineErrorCode::MissingInputSource, "Row source not found");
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
            return makeDesignError(
                    PipelineErrorCode::ParameterParseError, rp_loaded.error().what(), "row_pipeline");
        }
        if (rp_loaded->hasRangeReduction()) {
            return makeDesignError(
                    PipelineErrorCode::ParameterParseError,
                    "row_pipeline cannot define a terminal range_reduction");
        }
        if (!rp_loaded->empty()) {
            src.row_pipeline = std::move(rp_loaded.value());
        }
    }

    PipelineExecutionProvenance row_prov;
    auto rows = extractRowsFromBasePayload(
            rc->payload, src.row_pipeline, resolver.payloads,
            src.row_pipeline ? &row_prov : nullptr, &src.output_container_type);
    if (!rows.has_value()) {
        return std::unexpected(std::move(rows.error()));
    }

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
            .source = CompiledRowSource{std::move(src), input_desc},
            .num_rows = rows->num_rows,
            .row_mapping = has_rp ? std::move(row_prov.mapping)
                                  : MappingDescriptor{AffineBijection1To1{.element_count = rows->num_rows}},
            .row_stencil = has_rp ? row_prov.stencil
                                  : CouplingStencil{Entity::Lineage::PointwiseCoupling{}}};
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
        auto payload = resolveDesignPayload(resolver.payloads, cvid, resolver.mode);
        if (!payload.has_value()) {
            return makeDesignError(
                    PipelineErrorCode::MissingInputSource, "Cohort member payload unavailable");
        }
        std::type_index const ti = TypeTraits::variantContainerTypeIndex(*payload);
        if (!cohort_type.has_value()) {
            cohort_type = ti;
        } else if (*cohort_type != ti) {
            return makeDesignError(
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
        return makeDesignError(PipelineErrorCode::ShapeMismatch, "EntityGroup has no live members");
    }
    VersionedEntityId const shared_clk_vid =
            (single_clk && shared_clk.isValid()) ? resolver.registry.versionedId(shared_clk)
                                                 : VersionedEntityId{};
    std::size_t const n = member_vids.size();
    RowInputDescriptor const input_desc{
            .entity_kind = EntityKind::ContainerEntity,
            .dereferenced_value_type = *cohort_type};
    return CompiledRowSourceBundle{
            .source = CompiledRowSource{
                    ContainerCohortRowSource{
                            .member_vids = std::move(member_vids),
                            .member_ids = std::move(member_ids),
                            .shared_clock_vid = shared_clk_vid},
                    input_desc},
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
            member_ids, kind, resolver.payloads, owner_vids, resolver.mode);
    if (!rows.has_value()) {
        return std::unexpected(std::move(rows.error()));
    }
    return CompiledRowSourceBundle{
            .source = CompiledRowSource{
                    ElementGroupRowSource{
                            .kind = kind,
                            .member_ids = std::move(member_ids),
                            .owner_vids = std::move(owner_vids)},
                    rows->input_descriptor},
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
            return makeDesignError(PipelineErrorCode::MissingInputSource, "EntityGroup not found");
        }
        treat_as_cohort = (gdesc->role == GroupRole::ContainerCohort);
        members = treat_as_cohort ? groups->resolveLiveCohortContainers(gid, resolver.registry)
                                  : groups->getLiveEntitiesInGroup(gid, resolver.registry);
    } else {
        for (OpInputEdge const & e: resolver.slot_edges) {
            if (e.input_slot_idx == 0U && e.kind == OpInputKind::DataContainer &&
                e.source.id.isValid()) {
                slot0_vids.push_back(e.source);
                members.push_back(e.source.id);
            }
        }
        if (members.empty()) {
            return makeDesignError(
                    PipelineErrorCode::MissingInputSource,
                    "EntityGroupManager required to compile EntityGroup");
        }
        treat_as_cohort = true;
    }
    if (members.empty()) {
        return makeDesignError(PipelineErrorCode::ShapeMismatch, "EntityGroup has no live members");
    }

    std::vector<ResolvedEntityRouting> routing(members.size());
    resolver.registry.resolveBatchRouting(members, routing);
    EntityKind const kind0 = routing.front().kind;
    for (ResolvedEntityRouting const & r: routing) {
        if (!r.alive || r.kind != kind0) {
            return makeDesignError(
                    PipelineErrorCode::InputTypeMismatch,
                    "EntityGroup must contain homogeneous live entities");
        }
    }
    auto shared_ids = std::make_shared<std::vector<EntityId> const>(std::move(members));
    if (treat_as_cohort || kind0 == EntityKind::ContainerEntity) {
        return compileCohortGroupSource(std::move(shared_ids), std::move(slot0_vids), resolver);
    }
    return compileElementGroupSource(kind0, std::move(shared_ids), routing, resolver);
}

}// namespace

CompiledRowSource::CompiledRowSource(Variant source, RowInputDescriptor const input_desc) noexcept
    : _source(std::move(source)),
      _input_desc(input_desc) {}

bool CompiledRowSource::isContainerCohort() const noexcept {
    return std::holds_alternative<ContainerCohortRowSource>(_source);
}

bool CompiledRowSource::hasRowPipeline() const noexcept {
    auto const * dc = std::get_if<DataContainerRowSource>(&_source);
    return dc != nullptr && dc->row_pipeline.has_value();
}

std::span<VersionedEntityId const> CompiledRowSource::cohortMemberVids() const noexcept {
    if (auto const * cohort = std::get_if<ContainerCohortRowSource>(&_source)) {
        return cohort->member_vids;
    }
    return {};
}

DataContainerRowSource const * CompiledRowSource::asDataContainer() const noexcept {
    return std::get_if<DataContainerRowSource>(&_source);
}

std::expected<ExtractedRowAxis, PipelineError> CompiledRowSource::extractRows(
        IPayloadProvider const & payloads,
        PayloadResolutionMode const mode) const {
    return std::visit(
            Overloaded{
                    [&](TimeFrameRowSource const & s) {
                        return extractTimeFrameRows(resolveDesignClock(payloads, s.clock_vid, mode));
                    },
                    [&](DataContainerRowSource const & s)
                            -> std::expected<ExtractedRowAxis, PipelineError> {
                        auto base = resolveDesignPayload(payloads, s.container_vid, mode);
                        if (!base.has_value()) {
                            return makeDesignError(
                                    PipelineErrorCode::MissingInputSource,
                                    "Row source payload unavailable");
                        }
                        return extractRowsFromBasePayload(*base, s.row_pipeline, payloads);
                    },
                    [&](ContainerCohortRowSource const & s)
                            -> std::expected<ExtractedRowAxis, PipelineError> {
                        return ExtractedRowAxis{
                                .values = BatchVariant{std::vector<float>{}},
                                .entity_ids = s.member_ids,
                                .row_descriptor = RowDescriptor::fromEntityIds(
                                        s.member_ids,
                                        resolveDesignClock(payloads, s.shared_clock_vid, mode)),
                                .input_descriptor = _input_desc,
                                .num_rows = s.member_vids.size()};
                    },
                    [&](ElementGroupRowSource const & s) {
                        return extractEntityGroupRows(
                                s.member_ids, s.kind, payloads, s.owner_vids, mode);
                    }},
            _source);
}

std::expected<DataTypeVariant, PipelineError> CompiledRowSource::evaluateContainerPayload(
        IPayloadProvider const & payloads,
        PayloadResolutionMode const mode) const {
    auto const * dc = std::get_if<DataContainerRowSource>(&_source);
    if (dc == nullptr) {
        return makeDesignError(
                PipelineErrorCode::InputTypeMismatch,
                "Block transform requires a DataContainer row source");
    }
    auto base = resolveDesignPayload(payloads, dc->container_vid, mode);
    if (!base.has_value()) {
        return makeDesignError(
                PipelineErrorCode::MissingInputSource, "Row source payload unavailable");
    }
    if (!dc->row_pipeline.has_value()) {
        return std::move(*base);
    }
    PipelineExecutionProvenance local_prov;
    return Transforms::V2::executePipelineWithProvenance(
            *base, *dc->row_pipeline, local_prov, makeDesignComputeContext(payloads));
}

std::vector<EntityId> CompiledRowSource::collectObservedEntities(EntityId const external_id) const {
    std::vector<EntityId> observed;
    std::visit(
            Overloaded{
                    [](TimeFrameRowSource const &) {},
                    [&](DataContainerRowSource const & s) {
                        appendUniqueValidId(observed, s.container_vid.id);
                    },
                    [&](ContainerCohortRowSource const & s) {
                        for (VersionedEntityId const v: s.member_vids) {
                            appendUniqueValidId(observed, v.id);
                        }
                    },
                    [&](ElementGroupRowSource const & s) {
                        for (VersionedEntityId const v: s.owner_vids) {
                            appendUniqueValidId(observed, v.id);
                        }
                    }},
            _source);
    appendUniqueValidId(observed, external_id);
    return observed;
}

void CompiledRowSource::populateDirtyRowDeps(DirtyRowColumnDeps & deps) const {
    std::visit(
            Overloaded{
                    [](TimeFrameRowSource const &) {},
                    [&](DataContainerRowSource const & s) {
                        deps.expected_single_owner_id = s.container_vid.id;
                        appendUniqueValidId(deps.row_owner_ids, s.container_vid.id);
                        appendUniqueValidId(deps.external_dep_ids, s.clock_vid.id);
                    },
                    [&](ContainerCohortRowSource const & s) {
                        for (VersionedEntityId const v: s.member_vids) {
                            appendUniqueValidId(deps.row_owner_ids, v.id);
                        }
                        appendUniqueValidId(deps.external_dep_ids, s.shared_clock_vid.id);
                    },
                    [&](ElementGroupRowSource const & s) {
                        for (VersionedEntityId const v: s.owner_vids) {
                            appendUniqueValidId(deps.row_owner_ids, v.id);
                        }
                    }},
            _source);
}

std::expected<void, PipelineError> validateRowSourceSpec(RowSourceSpec const & rs) {
    if (rs.row_pipeline.has_value() && rs.kind != RowSourceKind::DataContainer) {
        return makeDesignError(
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
    if (ok_data || ok_time || ok_group) {
        return {};
    }
    return makeDesignError(
            rs.kind == RowSourceKind::None ? PipelineErrorCode::MissingInputSource
                                           : PipelineErrorCode::ParameterParseError,
            "Invalid RowSourceSpec kind or conflicting active handle fields");
}

std::expected<CompiledRowSourceBundle, PipelineError> compileRowSource(
        RowSourceSpec const & rs,
        EntityGroupManager const * const groups,
        CompileSlotResolver & resolver) {
    if (auto ok = validateRowSourceSpec(rs); !ok.has_value()) {
        return std::unexpected(std::move(ok.error()));
    }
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
    return makeDesignError(PipelineErrorCode::MissingInputSource, "RowSourceKind::None is not executable");
}

}// namespace Neuralyzer::TensorDesign::detail

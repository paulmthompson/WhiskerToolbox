/**
 * @file DesignProvenance.cpp
 * @brief Implementation of internal payload resolution and compile-time `OpInputEdge` slot binding
 */
#include "TensorDesign/detail/DesignProvenance.hpp"

#include "DataManager/detail/IPayloadProvider.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <utility>

namespace Neuralyzer::TensorDesign::detail {

using Entity::Lineage::OpInputEdge;
using Entity::Lineage::OpInputKind;
using Transforms::V2::ComputeContext;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;

std::unexpected<PipelineError> makeDesignError(
        PipelineErrorCode const code,
        std::string message,
        std::string operation_name) {
    return std::unexpected(PipelineError{
            .code = code,
            .operation_name = std::move(operation_name),
            .message = std::move(message)});
}

std::optional<DataTypeVariant> resolveDesignPayload(
        IPayloadProvider const & payloads,
        VersionedEntityId const vid,
        PayloadResolutionMode const mode) {
    if (!vid.id.isValid()) {
        return std::nullopt;
    }
    if (mode == PayloadResolutionMode::PinnedRevision && vid.version != 0U) {
        if (auto exact = payloads.getPayload(vid); exact.has_value()) {
            return exact;
        }
    }
    return payloads.getLatestPayload(vid.id);
}

std::shared_ptr<TimeFrame> resolveDesignClock(
        IPayloadProvider const & payloads,
        VersionedEntityId const vid,
        PayloadResolutionMode const mode) {
    if (!vid.id.isValid()) {
        return nullptr;
    }
    if (mode == PayloadResolutionMode::PinnedRevision && vid.version != 0U) {
        if (auto exact = payloads.getClock(vid)) {
            return exact;
        }
    }
    return payloads.getClock(vid.id);
}

ComputeContext makeDesignComputeContext(IPayloadProvider const & payloads) noexcept {
    ComputeContext ctx;
    ctx.payload_provider = &payloads;
    ctx.entity_registry = payloads.entityRegistry();
    return ctx;
}

std::optional<VersionedEntityId> CompileSlotResolver::findEdge(
        std::uint16_t const slot,
        OpInputKind const kind) const {
    for (OpInputEdge const & e: slot_edges) {
        if (e.input_slot_idx == slot && e.kind == kind) {
            return e.source;
        }
    }
    return std::nullopt;
}

VersionedEntityId CompileSlotResolver::findOrCurrentContainerVid(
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

VersionedEntityId CompileSlotResolver::clockForContainer(EntityId const cid) const {
    if (auto const m = registry.containerMeta(cid);
        m.has_value() && m->clock_entity_id.isValid()) {
        return registry.versionedId(m->clock_entity_id);
    }
    return {};
}

void CompileSlotResolver::recordContainerEdge(
        std::uint16_t const slot,
        VersionedEntityId const vid) {
    if (vid.isValid()) {
        out_edges.push_back(OpInputEdge{
                .source = vid,
                .kind = OpInputKind::DataContainer,
                .input_slot_idx = slot});
    }
}

void CompileSlotResolver::recordClockEdge(
        std::uint16_t const slot,
        VersionedEntityId const clk_vid) {
    if (clk_vid.isValid() && recorded_clocks.insert(clk_vid.id).second) {
        out_edges.push_back(OpInputEdge{
                .source = clk_vid,
                .kind = OpInputKind::TimeFrameClock,
                .input_slot_idx = slot});
    }
}

std::optional<ResolvedContainerSlot> CompileSlotResolver::resolveContainer(
        std::uint16_t const slot,
        std::string_view const key,
        EntityId const fallback_id) const {
    EntityId const target_id =
            fallback_id.isValid() ? fallback_id : registry.findContainerByKey(key);
    VersionedEntityId const vid =
            findEdge(slot, OpInputKind::DataContainer).value_or(registry.versionedId(target_id));
    auto payload = resolveDesignPayload(payloads, vid, mode);
    if (!payload.has_value()) {
        return std::nullopt;
    }
    VersionedEntityId const clk =
            findEdge(slot, OpInputKind::TimeFrameClock).value_or(clockForContainer(vid.id));
    return ResolvedContainerSlot{
            .payload = std::move(*payload),
            .container_vid = vid,
            .clock_vid = clk};
}

void CompileSlotResolver::recordResolvedContainer(
        std::uint16_t const slot,
        ResolvedContainerSlot const & rc) {
    recordContainerEdge(slot, rc.container_vid);
    recordClockEdge(slot, rc.clock_vid);
}

}// namespace Neuralyzer::TensorDesign::detail

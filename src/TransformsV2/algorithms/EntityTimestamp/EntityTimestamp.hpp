/**
 * @file EntityTimestamp.hpp
 * @brief Context-aware element transform resolving a discrete or temporal `EntityId` to physical `ClockTicks`
 *
 * Resolves a live temporal entity (`PointEntity`, `LineEntity`, `MaskEntity`, `EventEntity`,
 * `IntervalEntity`, or `TimeEntity`) to its authoritative physical `ClockTicks` timestamp via
 * `ComputeContext::payload_provider->resolveEntityClockTicks(entity_id)` plus a signed `ClockTicks`
 * offset. Allows spatial entities whose raw value struct (`Line2D`, `Mask2D`, `Point2D<float>`)
 * carries no timestamp to anchor downstream cross-container temporal windowing and instant sampling,
 * while remaining coherent across read-only `OverlayPayloadProvider` shadow replays.
 *
 * @note Read-only temporal lookup via `IPayloadProvider`; never mutates `EntityRegistry` or
 *       container storage.
 */
#ifndef NEURALYZER_V2_ENTITY_TIMESTAMP_HPP
#define NEURALYZER_V2_ENTITY_TIMESTAMP_HPP

#include "Entity/EntityId.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/ClockTicksReflector.hpp"

struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

struct ComputeContext;

/**
 * @brief Parameters for `EntityTimestamp` (`EntityId -> ClockTicks`).
 */
struct EntityTimestampParams {
    ClockTicks offset{0};
};

/**
 * @brief Annotate `ParameterSchema` metadata for `EntityTimestampParams`.
 */
void annotateEntityTimestampSchema(ParameterSchema & schema);

/**
 * @brief Resolve @p entity_id to its physical `ClockTicks` timestamp plus `params.offset`.
 *
 * Returns `ClockTicks{std::numeric_limits<std::int64_t>::min()}` when `ctx.payload_provider` is
 * null, @p entity_id is invalid/unknown/tombstoned, @p entity_id refers to a non-temporal entity
 * (`ContainerEntity` or `TimeFrameEntity`), or `params.offset` holds the unresolved `int64_t::min()`
 * sentinel. Otherwise clamps signed addition to `[int64_t::min() + 1, int64_t::max()]`.
 */
[[nodiscard]] ClockTicks entityTimestamp(
        EntityId const & entity_id,
        EntityTimestampParams const & params,
        ComputeContext const & ctx);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_ENTITY_TIMESTAMP_HPP

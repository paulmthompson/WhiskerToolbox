/**
 * @file IPayloadProvider.hpp
 * @brief Internal read-only payload, clock, and element-coordinate resolution base interface
 *
 * Provides the low-level read-only `EntityId` / `VersionedEntityId` lookup seam shared by
 * `DataManager` and detached `OverlayPayloadProvider` instances. Resolves materialized
 * `DataTypeVariant` containers, `TimeFrame` clocks, container-authoritative temporal coordinates,
 * and multi-hop root `EntityId` provenance without exposing mutable workspace state.
 *
 * @note Low-level engine base class; front-facing workspace consumers should accept `DataManager`
 *       directly, using `OverlayPayloadProvider` overloads only where detached replay is required.
 */
#ifndef NEURALYZER_DATAMANAGER_DETAIL_IPAYLOAD_PROVIDER_HPP
#define NEURALYZER_DATAMANAGER_DETAIL_IPAYLOAD_PROVIDER_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/IElementCoordinateResolver.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class EntityRegistry;
class TimeFrame;

/**
 * @brief Read-only base interface for resolving materialized `DataObject` payloads,
 *        `TimeFrame` clocks, and discrete element coordinates by `VersionedEntityId` / `EntityId`.
 *
 * Version semantics:
 * - `getPayload({id, version})`:
 *   - If `version == 0`, returns the latest materialized payload for `id` (if present).
 *   - If `version > 0`, returns the payload **iff** revision `version` of `id` is currently
 *     materialized; returns `std::nullopt` when `id` has been evicted or mutated in place past `version`.
 * - `getClock(clock_id)` / `getClock({clock_id, version})`:
 *   - Resolves the materialized `TimeFrame` for a `TimeFrameEntity` ID.
 */
class IPayloadProvider : public IElementCoordinateResolver {
public:
    IPayloadProvider() = default;
    ~IPayloadProvider() override = default;

    IPayloadProvider(IPayloadProvider const &) = default;
    IPayloadProvider & operator=(IPayloadProvider const &) = default;
    IPayloadProvider(IPayloadProvider &&) noexcept = default;
    IPayloadProvider & operator=(IPayloadProvider &&) noexcept = default;

    /**
     * @brief Resolve a materialized `DataTypeVariant` payload by `(container_id, version)`.
     */
    [[nodiscard]] virtual std::optional<DataTypeVariant>
    getPayload(VersionedEntityId id) const = 0;

    /**
     * @brief Resolve the latest materialized `DataTypeVariant` payload for @p container_id.
     */
    [[nodiscard]] virtual std::optional<DataTypeVariant>
    getLatestPayload(EntityId container_id) const {
        return getPayload(VersionedEntityId{.id = container_id, .version = 0U});
    }

    /**
     * @brief Resolve a materialized `TimeFrame` clock by `TimeFrameEntity` @p clock_id.
     */
    [[nodiscard]] virtual std::shared_ptr<TimeFrame>
    getClock(EntityId clock_id) const = 0;

    /**
     * @brief Resolve a materialized `TimeFrame` clock matching exact `(clock_id, version)`
     *        (or latest when `clock_rev.version == 0`).
     */
    [[nodiscard]] std::shared_ptr<TimeFrame>
    getClock(VersionedEntityId clock_rev) const;

    /**
     * @brief Return the associated `EntityRegistry` catalog (may be `nullptr` on standalone providers).
     */
    [[nodiscard]] EntityRegistry const *
    entityRegistry() const noexcept override {
        return nullptr;
    }

    /**
     * @brief Resolve the live `(storage_frame_index, local_index)` of @p element_id inside @p owner_container_id.
     */
    [[nodiscard]] std::optional<DiscreteElementLogicalCoord>
    describeLiveElement(EntityId owner_container_id, EntityId element_id) const override;

    /**
     * @brief Look up the live `EntityId` at `(storage_frame_index, local_index)` inside @p owner_container_id.
     */
    [[nodiscard]] EntityId findLiveElementByCoord(
            EntityId owner_container_id,
            EntityKind expected_kind,
            TimeFrameIndex storage_frame_index,
            std::int32_t local_index) const override;

    /**
     * @brief Resolve the internal storage `TimeFrameIndex` for a live discrete element or `TimeEntity`
     *        directly from its authoritative owning container (or sparse `TimeEntity` table).
     *
     * Returns `std::nullopt` for unknown/tombstoned entities, `ContainerEntity`, `TimeFrameEntity`,
     * or relative-time `DigitalEventSeries` without `TimeFrameIndex` coordinates.
     */
    [[nodiscard]] std::optional<TimeFrameIndex>
    resolveEntityStorageFrameIndex(EntityId entity_id) const;

    /**
     * @brief Batch-resolve internal storage `TimeFrameIndex`es for `entity_ids` directly inside a
     *        known owning @p owner_container_id (`0` `EntityRegistry` mutex locks; writes
     *        `std::nullopt` for IDs not present in @p owner_container_id).
     *
     * @pre entity_ids.size() == out_frames.size() (enforcement: assert)
     */
    void resolveContainerElementFrameIndices(
            EntityId owner_container_id,
            std::span<EntityId const> entity_ids,
            std::span<std::optional<TimeFrameIndex>> out_frames) const;

    /**
     * @brief Batch-resolve internal storage `TimeFrameIndex`es for `entity_ids` in a SINGLE
     *        `EntityRegistry` mutex acquisition, writing @p unresolved_sentinel for untimed/dead IDs.
     *
     * @pre entity_ids.size() == out_frames.size() (enforcement: assert)
     */
    void resolveEntityStorageFrameIndices(
            std::span<EntityId const> entity_ids,
            std::span<TimeFrameIndex> out_frames,
            TimeFrameIndex unresolved_sentinel = TimeFrameIndex{-1}) const;

    /**
     * @brief Resolve a live temporal entity (`Point`, `Line`, `Mask`, `Event`, `Interval`, or
     *        `TimeEntity`) directly to physical `ClockTicks` via its authoritative owning container
     *        and `TimeFrame` clock.
     *
     * Enforces the cross-object `ClockTicks` boundary rule without leaking raw `TimeFrameIndex`es:
     * - Returns `std::nullopt` if @p entity_id is unknown, tombstoned (`!isAlive`), missing from its
     *   owning container, or a `ContainerEntity` / `TimeFrameEntity`.
     * - Consults `this->getLatestPayload(owner_container_id)` and `this->getClock(clock_id)`
     *   virtually so both live workspace containers and detached replay overlays remain coherent
     *   without mutating `EntityRegistry`.
     */
    [[nodiscard]] std::optional<ClockTicks>
    resolveEntityClockTicks(EntityId entity_id) const;

    /**
     * @brief Resolve the 0-based flat storage index of a live discrete element @p element_id
     *        inside its authoritative owning container (`std::nullopt` if unknown or not discrete).
     */
    [[nodiscard]] std::optional<std::size_t>
    resolveElementFlatIndex(EntityId element_id) const;

    /**
     * @brief Resolve the discrete element `EntityId` stored at 0-based @p flat_index inside
     *        @p container (`container.version == 0` queries latest payload; returns `EntityId{0}`
     *        for non-discrete containers or out-of-range indices).
     */
    [[nodiscard]] EntityId
    resolveEntityIdAtFlatIndex(VersionedEntityId container, std::size_t flat_index) const;

    /**
     * @brief Resolve the 0-based flat storage index at `(storage_frame_index, local_index)`
     *        inside @p container (`container.version == 0` queries latest payload).
     */
    [[nodiscard]] std::optional<std::size_t>
    resolveFlatIndexAtTime(
            VersionedEntityId container,
            TimeFrameIndex storage_frame_index,
            std::size_t local_index = 0U) const;

    /**
     * @brief Trace a live discrete element @p element_id across `EntityRegistry` `OpNode`
     *        index mappings back to all upstream root discrete `EntityId`s in O(M).
     */
    [[nodiscard]] std::vector<EntityId>
    resolveEntityToRootIds(EntityId element_id) const;

    /**
     * @brief Trace the element/sample at `(storage_frame_index, local_index)` inside @p container
     *        across `EntityRegistry` `OpNode` index mappings back to all upstream root discrete
     *        `EntityId`s in O(M + log N).
     */
    [[nodiscard]] std::vector<EntityId>
    resolveTimeElementToRootIds(
            VersionedEntityId container,
            TimeFrameIndex storage_frame_index,
            std::size_t local_index = 0U) const;
};

#endif// NEURALYZER_DATAMANAGER_DETAIL_IPAYLOAD_PROVIDER_HPP

/**
 * @file IElementCoordinateResolver.hpp
 * @brief Low-level container-authoritative coordinate resolver interface for discrete element entities
 * @ingroup Entity
 *
 * Allows `Entity` services (such as `EntityGroupManager::exportGroupsToJson()` and
 * `importGroupsFromJson()`) to query and resolve logical `(storage_frame_index, local_index)`
 * coordinates from live owning containers via `IPayloadProvider` without introducing a
 * circular library dependency from `Entity` onto `DataObjects` or `DataManagerTypes`.
 */
#ifndef NEURALYZER_ENTITY_IELEMENT_COORDINATE_RESOLVER_HPP
#define NEURALYZER_ENTITY_IELEMENT_COORDINATE_RESOLVER_HPP

#include "Entity/EntityId.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstdint>
#include <optional>

class EntityRegistry;

/**
 * @brief Zero-allocation logical storage coordinate of a discrete element inside its owning container.
 */
struct DiscreteElementLogicalCoord {
    TimeFrameIndex storage_frame_index{0};///< Container-internal `TimeFrameIndex` (or `interval.start`)
    std::int32_t local_index{0};          ///< 0-based ordinal among elements sharing `storage_frame_index`
};

/**
 * @brief Container-authoritative resolver interface for discrete-element logical coordinates.
 *
 * Implemented by `IPayloadProvider` (including `DataManager` and `OverlayPayloadProvider`).
 *
 * @see EntityGroupManager::exportGroupsToJson
 * @see EntityGroupManager::importGroupsFromJson
 * @see IPayloadProvider
 */
class IElementCoordinateResolver {
public:
    IElementCoordinateResolver() = default;
    virtual ~IElementCoordinateResolver() = default;

    IElementCoordinateResolver(IElementCoordinateResolver const &) = default;
    IElementCoordinateResolver & operator=(IElementCoordinateResolver const &) = default;
    IElementCoordinateResolver(IElementCoordinateResolver &&) noexcept = default;
    IElementCoordinateResolver & operator=(IElementCoordinateResolver &&) noexcept = default;

    /**
     * @brief Return the read-only `EntityRegistry` catalog, or `nullptr` if detached.
     */
    [[nodiscard]] virtual EntityRegistry const * entityRegistry() const noexcept = 0;

    /**
     * @brief Return the mutable `EntityRegistry` catalog (for lazy `TimeEntity` frame materialization
     *        during `EntityGroupManager::importGroupsFromJson()`), or `nullptr` if read-only/detached.
     */
    [[nodiscard]] virtual EntityRegistry * mutableEntityRegistry() const noexcept {
        return nullptr;
    }

    /**
     * @brief Resolve the live `(storage_frame_index, local_index)` of @p element_id inside @p owner_container_id.
     *
     * Returns `std::nullopt` if @p owner_container_id is not currently resident or does not contain @p element_id.
     */
    [[nodiscard]] virtual std::optional<DiscreteElementLogicalCoord>
    describeLiveElement(EntityId owner_container_id, EntityId element_id) const = 0;

    /**
     * @brief Look up the live `EntityId` at `(storage_frame_index, local_index)` inside @p owner_container_id.
     *
     * Strictly read-only: returns `EntityId{0}` when @p owner_container_id is not resident, does not
     * store @p expected_kind elements, or has no element at `(storage_frame_index, local_index)`.
     */
    [[nodiscard]] virtual EntityId findLiveElementByCoord(
            EntityId owner_container_id,
            EntityKind expected_kind,
            TimeFrameIndex storage_frame_index,
            std::int32_t local_index) const = 0;
};

#endif// NEURALYZER_ENTITY_IELEMENT_COORDINATE_RESOLVER_HPP

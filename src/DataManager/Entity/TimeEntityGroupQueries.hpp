/**
 * @file TimeEntityGroupQueries.hpp
 * @brief Stateless `TimeEntity` registration, lookup, and `EntityGroupManager` cross-clock query helpers.
 *
 * Decouples `TimeEntity` and `EntityGroupManager` temporal queries from `DataManager`,
 * allowing callers (and thread-local `OverlayPayloadProvider` replay workers) to operate
 * directly on `(EntityRegistry, EntityGroupManager, IPayloadProvider)`.
 */
#ifndef NEURALYZER_DATAMANAGER_ENTITY_TIME_ENTITY_GROUP_QUERIES_HPP
#define NEURALYZER_DATAMANAGER_ENTITY_TIME_ENTITY_GROUP_QUERIES_HPP

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class DataManager;
class EntityGroupManager;
class EntityRegistry;
class IPayloadProvider;

namespace Neuralyzer::Entity {

/**
 * @brief Register (or retrieve) a `TimeEntity` for `(clock_id, index)` directly in @p registry ($O(1)$ zero string lookup).
 */
[[nodiscard]] EntityId ensureTimeEntityId(
        EntityRegistry & registry,
        EntityId clock_id,
        TimeFrameIndex index);

/**
 * @brief Register (or retrieve) a `TimeEntity` for `(time_key, index)` in @p registry,
 *        attaching to the live `TimeFrameEntity` clock when registered.
 */
[[nodiscard]] EntityId ensureTimeEntityId(
        EntityRegistry & registry,
        TimeKey const & time_key,
        TimeFrameIndex index);

[[nodiscard]] EntityId ensureTimeEntityId(
        DataManager & dm,
        TimeKey const & time_key,
        TimeFrameIndex index);

/**
 * @brief Batch-register `TimeEntity` IDs for a contiguous inclusive range `[start, end]` on @p clock_id.
 */
[[nodiscard]] std::vector<EntityId> ensureTimeEntityIds(
        EntityRegistry & registry,
        EntityId clock_id,
        TimeFrameIndex start,
        TimeFrameIndex end);

/**
 * @brief Batch-register `TimeEntity` IDs for a contiguous inclusive range `[start, end]` on @p time_key.
 */
[[nodiscard]] std::vector<EntityId> ensureTimeEntityIds(
        EntityRegistry & registry,
        TimeKey const & time_key,
        TimeFrameIndex start,
        TimeFrameIndex end);

[[nodiscard]] std::vector<EntityId> ensureTimeEntityIds(
        DataManager & dm,
        TimeKey const & time_key,
        TimeFrameIndex start,
        TimeFrameIndex end);

/**
 * @brief Resolve a live `TimeEntity` back to its current `(TimeKey, TimeFrameIndex)`.
 * @return `std::nullopt` if @p id is unregistered, tombstoned, or not an `EntityKind::TimeEntity`.
 */
[[nodiscard]] std::optional<std::pair<TimeKey, TimeFrameIndex>>
resolveTimeEntity(EntityRegistry const & registry, EntityId id);

[[nodiscard]] std::optional<std::pair<TimeKey, TimeFrameIndex>>
resolveTimeEntity(DataManager const & dm, EntityId id);

/**
 * @brief Return all live `TimeFrameIndex` values in @p group_id belonging to @p target_clock_id.
 */
[[nodiscard]] std::vector<TimeFrameIndex> getTimeIndicesInGroup(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        GroupId group_id,
        EntityId target_clock_id);

/**
 * @brief Return all live `TimeFrameIndex` values in @p group_id matching @p time_key.
 */
[[nodiscard]] std::vector<TimeFrameIndex> getTimeIndicesInGroup(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        GroupId group_id,
        TimeKey const & time_key);

[[nodiscard]] std::vector<TimeFrameIndex> getTimeIndicesInGroup(
        DataManager const & dm,
        GroupId group_id,
        TimeKey const & time_key);

/**
 * @brief Return all live `TimeEntity` indices in @p group_id converted into @p target_clock_id
 *        via @p payloads (`IPayloadProvider::getClock`).
 */
[[nodiscard]] std::vector<TimeFrameIndex> getTimeIndicesInGroupConverted(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        IPayloadProvider const & payloads,
        GroupId group_id,
        EntityId target_clock_id);

[[nodiscard]] std::vector<TimeFrameIndex> getTimeIndicesInGroupConverted(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        IPayloadProvider const & payloads,
        GroupId group_id,
        TimeKey const & target_key);

[[nodiscard]] std::vector<TimeFrameIndex> getTimeIndicesInGroupConverted(
        DataManager const & dm,
        GroupId group_id,
        TimeKey const & target_key);

}// namespace Neuralyzer::Entity

#endif// NEURALYZER_DATAMANAGER_ENTITY_TIME_ENTITY_GROUP_QUERIES_HPP

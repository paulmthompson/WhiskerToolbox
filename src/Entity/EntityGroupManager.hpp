/**
 * @file EntityGroupManager.hpp
 * @brief User-defined grouping of entities with per-group edit_version tracking,
 *        mutually exclusive Condition Factors, ContainerEntity cohorts, and
 *        session-preserving logical JSON serialization.
 * @ingroup Entity
 */
#ifndef ENTITYGROUPMANAGER_HPP
#define ENTITYGROUPMANAGER_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/IElementCoordinateResolver.hpp"
#include "Observer/Observer_Data.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class EntityRegistry;

/**
 * @brief Logical semantic role of a group in `EntityGroupManager`.
 */
enum class GroupRole : std::uint8_t {
    Scratchpad = 0,    ///< Ad-hoc, potentially overlapping selection or staging bucket (default)
    ConditionLevel = 1,///< Mutually exclusive categorical level belonging to a `ConditionFactorId`
    ContainerCohort = 2///< Cohort of `ContainerEntity` IDs (e.g., 400 spike units or 12 keypoints)
};

/**
 * @brief Descriptor for a user-defined group containing metadata and mutation revision state.
 */
struct GroupDescriptor {
    GroupId id{0};
    std::string name;
    std::string description;
    std::size_t entity_count{0};
    std::uint32_t edit_version{1};
    GroupRole role{GroupRole::Scratchpad};
    ConditionFactorId factor_id{0};
    DM_DataType cohort_data_type{DM_DataType::Unknown};
};

/**
 * @brief Descriptor for a named experimental Condition Factor (e.g., `"TrialChoice"` with levels
 *        `"Lick_Left"` and `"Lick_Right"`).
 */
struct ConditionFactorDescriptor {
    ConditionFactorId id{0};
    std::string name;
    std::string description;
    std::vector<GroupId> level_group_ids;
    std::uint32_t edit_version{1};
};

/**
 * @brief Summary report returned by `EntityGroupManager::importGroupsFromJson()`.
 */
struct GroupImportResult {
    bool success{false};
    std::string error_message;
    std::size_t groups_imported{0};
    std::size_t factors_imported{0};
    std::size_t members_resolved{0};
    std::size_t members_unresolved{0};
};

/**
 * @brief Manages user-defined groups of `EntityId`s for cross-data linking, experimental condition
 *        factors, `ContainerEntity` population cohorts, and visualization.
 *
 * @note Thread Safety: This class is **not** thread-safe. Callers must synchronize access when
 *       using from multiple threads.
 */
class EntityGroupManager {
public:
    // ========== Group Lifecycle & Metadata ==========

    /**
     * @brief Create a new empty `Scratchpad` group with the given name (`edit_version == 1`).
     */
    [[nodiscard]] GroupId createGroup(
            std::string const & name,
            std::string const & description = "");

    /**
     * @brief Delete a group and remove it from all entities (and its owning Condition Factor, if any).
     */
    [[nodiscard]] bool deleteGroup(GroupId group_id);

    /**
     * @brief Check if a group exists.
     */
    [[nodiscard]] bool hasGroup(GroupId group_id) const;

    /**
     * @brief Get metadata and 1-based `edit_version` for a group (`std::nullopt` if missing).
     */
    [[nodiscard]] std::optional<GroupDescriptor> getGroupDescriptor(GroupId group_id) const;

    /**
     * @brief Return the current 1-based `edit_version` of @p group_id (`0` if group does not exist).
     */
    [[nodiscard]] std::uint32_t groupEditVersion(GroupId group_id) const;

    /**
     * @brief Update the name and/or description of a group.
     *
     * Bumps `edit_version` only when @p name or @p description actually differs from current state.
     */
    [[nodiscard]] bool updateGroup(
            GroupId group_id,
            std::string const & name,
            std::string const & description = "");

    /**
     * @brief Get all group IDs.
     */
    [[nodiscard]] std::vector<GroupId> getAllGroupIds() const;

    /**
     * @brief Get all group descriptors.
     */
    [[nodiscard]] std::vector<GroupDescriptor> getAllGroupDescriptors() const;

    // ========== Experimental Condition Factors (Mutually Exclusive Levels) ==========

    /**
     * @brief Create a named experimental Condition Factor (`edit_version == 1`).
     * @return Non-zero `ConditionFactorId`.
     */
    [[nodiscard]] ConditionFactorId createConditionFactor(
            std::string const & name,
            std::string const & description = "");

    /**
     * @brief Delete a Condition Factor.
     *
     * @param factor_id Factor to delete.
     * @param delete_level_groups If true, also deletes all level groups belonging to @p factor_id;
     *        if false (default), detaches its level groups back to `GroupRole::Scratchpad`.
     */
    [[nodiscard]] bool deleteConditionFactor(
            ConditionFactorId factor_id,
            bool delete_level_groups = false);

    /**
     * @brief Check whether @p factor_id exists.
     */
    [[nodiscard]] bool hasConditionFactor(ConditionFactorId factor_id) const;

    /**
     * @brief Retrieve descriptor for @p factor_id (`std::nullopt` if missing).
     */
    [[nodiscard]] std::optional<ConditionFactorDescriptor> getConditionFactor(
            ConditionFactorId factor_id) const;

    /**
     * @brief Return the 1-based `edit_version` of @p factor_id (`0` if missing).
     */
    [[nodiscard]] std::uint32_t factorEditVersion(ConditionFactorId factor_id) const;

    /**
     * @brief Update name/description of @p factor_id (bumps `edit_version` only on actual change).
     */
    [[nodiscard]] bool updateConditionFactor(
            ConditionFactorId factor_id,
            std::string const & name,
            std::string const & description = "");

    /**
     * @brief Return all existing `ConditionFactorId`s.
     */
    [[nodiscard]] std::vector<ConditionFactorId> getAllConditionFactorIds() const;

    /**
     * @brief Return descriptors for all existing Condition Factors.
     */
    [[nodiscard]] std::vector<ConditionFactorDescriptor> getAllConditionFactors() const;

    /**
     * @brief Create a new `GroupRole::ConditionLevel` group attached to @p factor_id.
     * @return Created `GroupId`, or `0` if @p factor_id does not exist.
     */
    [[nodiscard]] GroupId createFactorLevelGroup(
            ConditionFactorId factor_id,
            std::string const & level_name,
            std::string const & description = "");

    /**
     * @brief Attach an existing `Scratchpad` group as a mutually exclusive level of @p factor_id.
     *
     * Any entities in @p group_id that already exist in an earlier sibling level of @p factor_id
     * are automatically evicted from the earlier sibling level (newly attached level wins),
     * bumping the `edit_version` of affected groups and @p factor_id.
     *
     * @return `false` if @p factor_id or @p group_id does not exist, if @p group_id is a
     *         `ContainerCohort`, or if @p group_id is already attached to a different factor.
     */
    [[nodiscard]] bool attachGroupToFactor(ConditionFactorId factor_id, GroupId group_id);

    /**
     * @brief Detach a `ConditionLevel` group from its Condition Factor back to `GroupRole::Scratchpad`.
     */
    [[nodiscard]] bool detachGroupFromFactor(GroupId group_id);

    /**
     * @brief Return the `ConditionFactorId` owning @p group_id (`0` if none or missing).
     */
    [[nodiscard]] ConditionFactorId getFactorForGroup(GroupId group_id) const;

    /**
     * @brief Return which level `GroupId` of @p factor_id currently contains @p entity_id
     *        (`std::nullopt` if @p factor_id does not exist or @p entity_id is unlabeled in it).
     */
    [[nodiscard]] std::optional<GroupId> getEntityFactorLevel(
            ConditionFactorId factor_id,
            EntityId entity_id) const;

    // ========== ContainerEntity Cohorts & Liveness-Filtered Queries ==========

    /**
     * @brief Create a `GroupRole::ContainerCohort` group for `ContainerEntity` IDs
     *        (e.g., 400 spike-sorted `DigitalEventSeries` units or 12 `PointData` keypoints).
     *
     * @param expected_data_type Optional `DM_DataType` filter enforced by `resolveLiveCohortContainers`
     *        (`DM_DataType::Unknown` allows any `ContainerEntity` data type).
     */
    [[nodiscard]] GroupId createContainerCohort(
            std::string const & name,
            DM_DataType expected_data_type = DM_DataType::Unknown,
            std::string const & description = "");

    /**
     * @brief Return all currently live `EntityId`s in @p group_id (`registry.isAlive(id) == true`),
     *        sorted ascending by `EntityId`. Does not mutate the group.
     */
    [[nodiscard]] std::vector<EntityId> getLiveEntitiesInGroup(
            GroupId group_id,
            EntityRegistry const & registry) const;

    /**
     * @brief Return live `ContainerEntity` IDs in @p cohort_id matching its optional
     *        `cohort_data_type`, sorted ascending by `EntityId` (skipping tombstoned or
     *        non-container entries in O(|G|) array reads).
     */
    [[nodiscard]] std::vector<EntityId> resolveLiveCohortContainers(
            GroupId cohort_id,
            EntityRegistry const & registry) const;

    /**
     * @brief Return current non-empty logical container names (`registry.containerName(cid)`)
     *        for `resolveLiveCohortContainers(cohort_id, registry)`.
     *
     * Automatically reflects `RenameData` in O(1) and drops `DeleteData`-tombstoned containers.
     */
    [[nodiscard]] std::vector<std::string> resolveLiveCohortKeys(
            GroupId cohort_id,
            EntityRegistry const & registry) const;

    // ========== Entity Membership Management ==========

    /**
     * @brief Add a single entity to a group.
     *
     * If @p group_id belongs to a Condition Factor (`factor_id != 0`), @p entity_id is
     * automatically evicted from any sibling level in that factor, bumping `edit_version`
     * on the evicted sibling, @p group_id, and the factor.
     */
    bool addEntityToGroup(GroupId group_id, EntityId entity_id);

    /**
     * @brief Add multiple entities to a group in a single batch (`edit_version` increments at most once).
     */
    template<std::ranges::range R>
    std::size_t addEntitiesToGroup(GroupId group_id, R const & entity_ids) {
        if constexpr (std::ranges::contiguous_range<R> &&
                      std::same_as<std::remove_cvref_t<std::ranges::range_value_t<R>>, EntityId>) {
            return _addEntitiesSpan(
                    group_id,
                    std::span<EntityId const>(
                            std::ranges::data(entity_ids), std::ranges::size(entity_ids)));
        } else {
            std::vector<EntityId> buffer;
            if constexpr (std::ranges::sized_range<R>) {
                buffer.reserve(std::ranges::size(entity_ids));
            }
            for (EntityId const eid: entity_ids) {
                buffer.push_back(eid);
            }
            return _addEntitiesSpan(group_id, buffer);
        }
    }

    /**
     * @brief Remove a single entity from a group (bumps `edit_version` when removed).
     */
    [[nodiscard]] bool removeEntityFromGroup(GroupId group_id, EntityId entity_id);

    /**
     * @brief Remove multiple entities from a group (`edit_version` increments at most once).
     */
    std::size_t removeEntitiesFromGroup(
            GroupId group_id,
            std::span<EntityId const> entity_ids);

    std::size_t removeEntitiesFromGroup(
            GroupId group_id,
            std::vector<EntityId> const & entity_ids);

    /**
     * @brief Get all entities in a group (raw weak handles, including any tombstoned IDs).
     */
    [[nodiscard]] std::vector<EntityId> getEntitiesInGroup(GroupId group_id) const;

    /**
     * @brief Check if an entity is in a specific group.
     */
    [[nodiscard]] bool isEntityInGroup(GroupId group_id, EntityId entity_id) const;

    /**
     * @brief Get all groups that contain a specific entity.
     */
    [[nodiscard]] std::vector<GroupId> getGroupsContainingEntity(EntityId entity_id) const;

    /**
     * @brief Get the number of entities in a group.
     */
    [[nodiscard]] std::size_t getGroupSize(GroupId group_id) const;

    /**
     * @brief Clear all entities from a group without deleting the group
     *        (bumps `edit_version` only when the group was non-empty).
     */
    bool clearGroup(GroupId group_id);

    /**
     * @brief Clear all groups, Condition Factors, and entities (session reset).
     */
    void clear();

    /**
     * @brief Get total number of groups.
     */
    [[nodiscard]] std::size_t getGroupCount() const;

    /**
     * @brief Get total number of unique entities across all groups.
     */
    [[nodiscard]] std::size_t getTotalEntityCount() const;

    // ========== Session-Preserving Logical JSON Serialization ==========

    /**
     * @brief Serialize all groups, Condition Factors, and live member coordinates to JSON.
     *
     * Resolves discrete-element `(time_value, local_index)` coordinates directly from their live
     * owning containers via @p provider (`IPayloadProvider`), `TimeEntity` frame coordinates from
     * `EntityRegistry`, and `{owner_key, kind}` for `ContainerEntity`/`TimeFrameEntity` members,
     * automatically pruning tombstoned or unloaded handles.
     */
    [[nodiscard]] std::string exportGroupsToJson(IElementCoordinateResolver const & provider) const;

    /**
     * @brief Restore groups, Condition Factors, and member bindings from logical JSON against
     *        @p provider (`IPayloadProvider`, such as `DataManager` or `OverlayPayloadProvider`).
     *
     * Discrete element tuples are resolved strictly read-only against the live owning container
     * via `provider.findLiveElementByCoord()` so missing elements on disk never mint orphaned
     * slots in `EntityRegistry`; `TimeEntity` frame tuples on live `TimeFrameEntity` clocks are
     * resolved (or lazily materialized) via `EntityRegistry::ensureTimeEntityId()`.
     *
     * @param clear_existing If true, clears existing groups/factors after JSON parsing succeeds
     *        before importing; if false (default), appends imported groups/factors under fresh IDs.
     */
    [[nodiscard]] GroupImportResult importGroupsFromJson(
            IElementCoordinateResolver const & provider,
            std::string_view json,
            bool clear_existing = false);

    /**
     * @brief Explicit `EntityRegistry &` overload of `importGroupsFromJson` for standalone
     *        read-only `IElementCoordinateResolver` implementations.
     */
    [[nodiscard]] GroupImportResult importGroupsFromJson(
            EntityRegistry & registry,
            IElementCoordinateResolver const & provider,
            std::string_view json,
            bool clear_existing = false);

    // ========== Observer Integration for UI Updates ==========

    [[nodiscard]] ObserverData & getGroupObservers() { return m_group_observers; }

    void notifyGroupsChanged() {
        ++m_generation;
        m_group_observers.notifyObservers();
    }

    [[nodiscard]] uint64_t generation() const { return m_generation; }

private:
    struct GroupRecord {
        std::string name;
        std::string description;
        std::unordered_set<EntityId> entities;
        std::uint32_t edit_version{1};
        GroupRole role{GroupRole::Scratchpad};
        ConditionFactorId factor_id{0};
        DM_DataType cohort_data_type{DM_DataType::Unknown};
    };

    struct ConditionFactorRecord {
        std::string name;
        std::string description;
        std::vector<GroupId> level_group_ids;
        std::uint32_t edit_version{1};
    };

    static GroupDescriptor _makeGroupDescriptor(GroupId id, GroupRecord const & rec);
    static ConditionFactorDescriptor _makeFactorDescriptor(
            ConditionFactorId id,
            ConditionFactorRecord const & rec);

    std::size_t _addEntitiesSpan(GroupId group_id, std::span<EntityId const> entity_ids);
    std::size_t _removeEntitiesSpan(GroupId group_id, std::span<EntityId const> entity_ids);
    void _eraseReverseGroupLink(EntityId entity_id, GroupId group_id);
    void _bumpGroupAndFactorVersion(GroupRecord & rec);
    void _evictFromSiblingFactorLevels(
            ConditionFactorRecord const & factor,
            GroupId keep_group_id,
            EntityId entity_id,
            std::unordered_set<GroupId> & bumped_siblings);

    std::unordered_map<GroupId, GroupRecord> m_groups;
    std::unordered_map<ConditionFactorId, ConditionFactorRecord> m_factors;
    std::unordered_map<EntityId, std::unordered_set<GroupId>> m_entity_groups;

    std::uint64_t m_next_group_id{1};
    std::uint64_t m_next_factor_id{1};

    ObserverData m_group_observers;
    uint64_t m_generation{0};
};

#endif// ENTITYGROUPMANAGER_HPP

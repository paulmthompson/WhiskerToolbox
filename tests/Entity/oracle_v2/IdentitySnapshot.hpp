/**
 * @file IdentitySnapshot.hpp
 * @brief Pre/post identity snapshot, set-delta diffing, and tombstone ledger for ShadowOracle v2
 *
 * Implements Phase S1 Step S1.1 of the ShadowOracle v2 roadmap:
 * - captureIdentitySnapshot(): non-mutating extraction of container, element, clock,
 *   group, and EntityRegistry liveness/tombstone state from a DataManager.
 * - diffIdentitySnapshots() / formatSnapshotDiff(): linear flat-vector set-algebra
 *   delta and human-readable failure diagnostics.
 * - TombstoneLedger: O(1) direct-indexed monotonic ledger verifying across multi-step
 *   traces that tombstoned EntityIds are never resurrected and fresh mints are disjoint
 *   from all previously allocated EntityIds.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_IDENTITY_SNAPSHOT_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_IDENTITY_SNAPSHOT_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityId.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class DataManager;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Return the expected discrete EntityKind for @p data_type, or std::nullopt for non-discrete types.
 */
[[nodiscard]] constexpr std::optional<EntityKind> expectedEntityKind(DM_DataType data_type) noexcept {
    return Neuralyzer::Entity::expectedElementEntityKind(data_type);
}

/**
 * @brief Return true when @p data_type stores per-element EntityIds (Points, Line, Mask, DigitalEvent, DigitalInterval).
 */
[[nodiscard]] constexpr bool isDiscreteEntityBearingType(DM_DataType data_type) noexcept {
    return Neuralyzer::Entity::isDiscreteEntityBearingDataType(data_type);
}

/**
 * @brief Snapshot of a single discrete entity inside a container or TimeFrame clock.
 */
struct ElementIdentityRecord {
    EntityId id{0};
    std::int64_t time_value{0};
    std::int64_t end_time_value{0};
    std::int32_t local_index{0};
    std::uint32_t edit_version{1};

    [[nodiscard]] bool operator==(ElementIdentityRecord const &) const noexcept = default;
};

/**
 * @brief Snapshot of a TimeFrame clock and any already-registered TimeEntity slots on it.
 */
struct ClockIdentitySnapshot {
    EntityId clock_entity_id{0};
    std::string time_key;
    std::size_t frame_count{0};
    std::uint32_t edit_version{1};
    std::vector<ElementIdentityRecord> registered_time_entities;

    [[nodiscard]] bool operator==(ClockIdentitySnapshot const &) const noexcept = default;
};

/**
 * @brief Snapshot of a DataObject hosted in DataManager.
 */
struct ContainerIdentitySnapshot {
    EntityId container_id{0};
    std::string current_key;
    DM_DataType data_type{DM_DataType::Unknown};
    std::string time_key;
    bool is_owning{true};
    std::size_t element_count{0};
    std::uint32_t container_version{1};
    std::uint64_t merkle_hash{0};

    /// Elements in container iteration order (populated for entity-bearing containers).
    std::vector<ElementIdentityRecord> elements;

    /// Sorted, deduplicated non-zero EntityIds for cache-friendly O(N) set algebra.
    std::vector<EntityId> sorted_unique_ids;

    /// True when two or more elements in this container share the same non-zero EntityId.
    bool has_duplicate_entity_ids{false};

    [[nodiscard]] bool containsEntity(EntityId id) const noexcept;
    [[nodiscard]] bool operator==(ContainerIdentitySnapshot const &) const noexcept = default;
};

/**
 * @brief Snapshot of a single group in EntityGroupManager.
 */
struct GroupIdentitySnapshot {
    GroupId group_id{0};
    std::string name;
    std::uint32_t edit_version{1};
    std::vector<EntityId> sorted_member_ids;

    [[nodiscard]] bool operator==(GroupIdentitySnapshot const &) const noexcept = default;
};

/**
 * @brief Compact direct-indexed snapshot of a single EntityRegistry slot.
 *
 * Owner data_key strings are interned per IdentitySnapshot in
 * IdentitySnapshot::interned_registry_keys so capturing large registries
 * avoids per-slot std::string heap allocations.
 */
struct RegistrySlotSnapshot {
    bool registered{false};
    bool alive{false};
    EntityKind kind{EntityKind::PointEntity};
    std::int32_t owner_key_index{-1};
    std::int64_t time_value{0};
    std::int32_t local_index{0};
    std::uint32_t edit_version{1};

    [[nodiscard]] bool operator==(RegistrySlotSnapshot const &) const noexcept = default;
};

/**
 * @brief Options controlling captureIdentitySnapshot().
 */
struct SnapshotCaptureOptions {
    /// Scan allocated EntityIds 1..max_id via read-only EntityRegistry::get()/isAlive()
    /// to populate registry live/tombstoned sets, slot descriptors, and registered TimeEntity slots.
    bool scan_registry_history{true};
};

/**
 * @brief Complete non-mutating snapshot of DataManager identity, ownership, group, and clock state.
 */
struct IdentitySnapshot {
    std::map<std::string, ContainerIdentitySnapshot> containers_by_key;
    std::map<std::string, ClockIdentitySnapshot> clocks_by_key;
    std::map<GroupId, GroupIdentitySnapshot> groups_by_id;

    /// Sorted union of non-zero EntityIds stored across all owning DataObjects.
    std::vector<EntityId> sorted_owning_container_live_ids;

    /// Sorted EntityIds reporting EntityRegistry::isAlive(id) == true (includes TimeEntity).
    std::vector<EntityId> sorted_registry_live_ids;

    /// Sorted EntityIds present in EntityRegistry::get(id) with isAlive(id) == false.
    std::vector<EntityId> sorted_registry_tombstoned_ids;

    /// Highest EntityId ever allocated in EntityRegistry at capture time.
    EntityId max_allocated_entity_id{0};

    /// Interned data_key table referenced by RegistrySlotSnapshot::owner_key_index.
    std::vector<std::string> interned_registry_keys;

    /// Direct EntityId-indexed registry slot descriptors (index == id.id; empty if registry scan disabled).
    std::vector<RegistrySlotSnapshot> registry_slots_by_id;

    [[nodiscard]] RegistrySlotSnapshot const * findRegistrySlot(EntityId id) const noexcept;
    [[nodiscard]] std::string_view registryOwnerKey(EntityId id) const noexcept;
    std::int32_t internRegistryKey(std::string_view key);
    void setRegistrySlotOwnerKey(EntityId id, std::string_view new_owner_key);

    /**
     * @brief Recompute derived sorted ID vectors, duplicate flags, and registry live/tombstoned sets.
     *
     * Useful after mutating container elements or registry_slots_by_id in synthetic tests.
     */
    void rebuildDerivedIndexes();

    [[nodiscard]] bool operator==(IdentitySnapshot const & other) const noexcept;
};

/**
 * @brief Per-container delta between two IdentitySnapshots.
 */
struct ContainerSnapshotDelta {
    std::string key;
    bool identity_unchanged{true};
    bool element_id_sequence_unchanged{true};
    bool version_incremented{false};
    std::size_t count_before{0};
    std::size_t count_after{0};
    std::uint32_t version_before{1};
    std::uint32_t version_after{1};

    std::vector<EntityId> gained_ids;
    std::vector<EntityId> lost_ids;
    std::vector<EntityId> retained_ids;
};

/**
 * @brief Complete structural delta between a pre-operation and post-operation IdentitySnapshot.
 */
struct SnapshotDiff {
    std::vector<std::string> added_container_keys;
    std::vector<std::string> removed_container_keys;
    std::map<std::string, ContainerSnapshotDelta> container_deltas;

    /// EntityIds newly present in owning containers (S_after.owning_live \ S_before.owning_live).
    std::vector<EntityId> newly_present_in_owning_containers;

    /// EntityIds no longer present in any owning container (S_before.owning_live \ S_after.owning_live).
    std::vector<EntityId> vanished_from_owning_containers;

    /// EntityIds newly tombstoned in EntityRegistry (S_after.tombstoned \ S_before.tombstoned).
    std::vector<EntityId> newly_tombstoned_in_registry;

    /// EntityIds that were tombstoned in S_before but are no longer tombstoned in S_after (illegal).
    std::vector<EntityId> resurrected_in_registry;

    bool clocks_unchanged{true};
    bool groups_unchanged{true};
    bool registry_live_unchanged{true};
    bool registry_tombstoned_unchanged{true};

    /// True iff zero containers, clocks, groups, or registry live/tombstoned sets changed.
    [[nodiscard]] bool isIdentityNoOp() const noexcept;
};

/**
 * @brief Direct-indexed O(1) cross-step ledger tracking historical EntityId lifecycles.
 *
 * Guarantees across long multi-step fuzz traces that tombstoned EntityIds are never
 * resurrected as live or container-resident entities and identifies genuinely fresh mints.
 */
class TombstoneLedger {
public:
    enum class SlotState : std::uint8_t {
        Unseen = 0,
        SeenLive = 1,
        Tombstoned = 2
    };

    /**
     * @brief Ingest an IdentitySnapshot, advancing slot states and reporting any resurrection violations.
     *
     * @param snapshot Captured IdentitySnapshot to record.
     * @return Empty vector when valid; human-readable violation strings if any tombstoned ID resurrected.
     */
    [[nodiscard]] std::vector<std::string> recordSnapshot(IdentitySnapshot const & snapshot);

    [[nodiscard]] SlotState stateOf(EntityId id) const noexcept;
    [[nodiscard]] bool wasEverSeen(EntityId id) const noexcept;
    [[nodiscard]] bool isTombstoned(EntityId id) const noexcept;
    [[nodiscard]] std::size_t everSeenCount() const noexcept { return m_ever_seen_count; }
    [[nodiscard]] std::size_t tombstonedCount() const noexcept { return m_tombstoned_count; }

    void reset() noexcept;

private:
    void ensureCapacity(EntityId max_id);

    std::vector<SlotState> m_states;
    std::size_t m_ever_seen_count{0};
    std::size_t m_tombstoned_count{0};
};

/**
 * @brief Capture a non-mutating IdentitySnapshot from @p dm.
 *
 * @param dm DataManager to inspect (non-const because DataManager::getData/getTimeKey are non-const).
 * @param options Capture options.
 * @return Complete IdentitySnapshot.
 * @post Neither @p dm, its hosted DataObjects, nor its EntityRegistry is mutated.
 */
[[nodiscard]] IdentitySnapshot captureIdentitySnapshot(
        DataManager & dm,
        SnapshotCaptureOptions const & options = {});

/**
 * @brief Capture a non-mutating IdentitySnapshot into an existing @p out buffer,
 *        reusing internal map nodes and vector capacities across multi-step fuzz traces.
 */
void captureIdentitySnapshotInto(
        DataManager & dm,
        IdentitySnapshot & snap,
        SnapshotCaptureOptions const & options = {});

/**
 * @brief Compute the set-algebraic delta between @p before and @p after.
 */
[[nodiscard]] SnapshotDiff diffIdentitySnapshots(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after);

/**
 * @brief Compute the set-algebraic delta between @p before and @p after into @p out,
 *        reusing internal map nodes and vector capacities across multi-step fuzz traces.
 */
void diffIdentitySnapshotsInto(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff & diff);

/**
 * @brief Render a concise human-readable diagnostic summary of a SnapshotDiff.
 */
[[nodiscard]] std::string formatSnapshotDiff(
        SnapshotDiff const & diff,
        std::size_t max_ids_per_list = 8);

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_IDENTITY_SNAPSHOT_HPP

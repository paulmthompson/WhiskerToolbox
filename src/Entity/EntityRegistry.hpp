/**
 * @file EntityRegistry.hpp
 * @brief Thread-safe flat-arena registry for session-scoped entity, container, and clock identifiers
 * @ingroup Entity
 *
 * Stores session-scoped entities in a direct `EntityId`-indexed `std::vector<EntitySlot>` (24 B/slot),
 * interns logical key strings once (`DataKeyId`), tracks `ContainerMeta` entries for `DataObject`
 * containers (`ContainerEntity`) and `TimeFrame` clocks (`TimeFrameEntity`), and maintains a compact
 * open-addressed `(owner_meta_idx, kind, time_value, local_index) -> EntityId` index.
 */
#ifndef ENTITYREGISTRY_HPP
#define ENTITYREGISTRY_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/**
 * @brief Interned logical string-key identifier inside EntityRegistry (`0` = empty `""` / detached).
 */
using DataKeyId = std::uint32_t;

/**
 * @brief Materialization / lifecycle state of a ContainerEntity or TimeFrameEntity in EntityRegistry.
 */
enum class AnchorState : std::uint8_t {
    LiveInMemory = 0,    ///< Materialized in DataManager (or live detached DataObject)
    PinnedByConsumer = 1,///< Retained in memory as an active consumer checkpoint
    DiskBackedAnchor = 2,///< Root container backed by a reproducible file on disk
    GeneratorAnchor = 3, ///< Root container synthesized deterministically from parameters
    EvictedEphemeral = 4 ///< Unloaded intermediate container whose provenance recipe remains in DAG
};

/**
 * @brief Session catalog entry for a DataObject (`ContainerEntity`) or TimeFrame (`TimeFrameEntity`).
 */
struct ContainerMeta {
    EntityId container_id{0};                              ///< Back-link to ContainerEntity/TimeFrameEntity slot (0 if implicit key-only)
    DataKeyId current_key_id{0};                           ///< Current interned DataManager alias (`0` if unbound/detached)
    DM_DataType data_type{DM_DataType::Unknown};           ///< DataObject runtime category (`DM_DataType::Time` for clocks)
    EntityId clock_entity_id{0};                           ///< Associated TimeFrameEntity ID (`0` if unset)
    AnchorState anchor_state{AnchorState::LiveInMemory};   ///< Materialization / DAG anchor state
    std::uint32_t head_op_id{0};                           ///< Latest incoming OpNode index in provenance arena (Phase 5)
    std::uint64_t merkle_hash{0};                          ///< Current revision Merkle hash (Phase 5)
    EntityKind container_kind{EntityKind::ContainerEntity};///< `ContainerEntity` or `TimeFrameEntity`
};

/**
 * @brief Compact 24-byte direct-indexed arena slot for an allocated EntityId (`m_slots[id.id]`).
 */
struct EntitySlot {
    static constexpr std::uint8_t kAliveFlag = 0x01U;

    std::int64_t time_value{0};              ///< 8 B: TimeFrameIndex (interval start_time for IntervalEntity; 0 for containers)
    std::int32_t local_index{0};             ///< 4 B: True 0-based ordinal at time_value
    std::uint32_t edit_version{1};           ///< 4 B: Monotonic per-entity/container edit counter (starts at 1)
    std::uint32_t owner_or_meta_idx{0};      ///< 4 B: Index into `m_containers` (owner for elements; self for containers/clocks)
    EntityKind kind{EntityKind::PointEntity};///< 1 B: Element, TimeEntity, ContainerEntity, or TimeFrameEntity
    std::uint8_t flags{0};                   ///< 1 B: Bit 0 (`kAliveFlag`) = 1 when alive, 0 when tombstoned
    std::uint16_t reserved{0};               ///< 2 B: Explicit alignment padding -> 24 bytes total

    [[nodiscard]] constexpr bool isAlive() const noexcept {
        return (flags & kAliveFlag) != 0U;
    }
};
static_assert(sizeof(EntitySlot) == 24, "EntitySlot must remain exactly 24 bytes");

/**
 * @brief Zero-string reverse-lookup tuple key used inside EntityRegistry.
 */
struct CompactTupleKey {
    std::int64_t time_value{0};
    std::uint32_t owner_meta_idx{0};
    std::int32_t local_index{0};
    EntityKind kind{EntityKind::PointEntity};

    [[nodiscard]] constexpr bool operator==(CompactTupleKey const &) const noexcept = default;
};

/**
 * @brief Central thread-safe flat-arena registry of session-scoped entity, container, and clock IDs.
 */
class EntityRegistry {
public:
    EntityRegistry();

    /**
     * @brief Get or create an EntityId for `(data_key, kind, time, local_index)`.
     *
     * @param data_key Logical key for the owning data object or TimeFrame (empty allowed)
     * @param kind Entity kind (Point, Line, Event, Interval, Mask, TimeEntity, ContainerEntity, TimeFrameEntity)
     * @param time TimeFrameIndex for the entity (interval start_time for IntervalEntity)
     * @param local_index True 0-based ordinal at @p time
     * @return EntityId for the tuple; idempotent while alive, never resurrects tombstoned IDs
     *
     * @pre local_index >= 0 (enforcement: assert)
     * @note Thread-safe
     */
    [[nodiscard]] EntityId ensureId(std::string const & data_key,
                                    EntityKind kind,
                                    TimeFrameIndex const & time,
                                    int local_index);

    /**
     * @brief Register (or promote an implicit key entry to) a `ContainerEntity` catalog slot.
     *
     * If @p data_key is empty, allocates an independent unbound `ContainerMeta` and `ContainerEntity`
     * ID (suitable for detached preview DataObjects). If @p data_key is non-empty and an implicit
     * `ContainerMeta` without a `container_id` already exists for @p data_key, attaches the newly
     * minted `ContainerEntity` ID to that existing `ContainerMeta` so previously registered elements
     * under @p data_key automatically report it as their owner.
     *
     * @note Thread-safe
     */
    [[nodiscard]] EntityId registerContainer(std::string_view data_key,
                                             DM_DataType data_type,
                                             EntityId clock_entity_id = EntityId{0},
                                             AnchorState anchor_state = AnchorState::LiveInMemory);

    /**
     * @brief Register (or promote an implicit clock-key entry to) a `TimeFrameEntity` catalog slot.
     * @note Thread-safe
     */
    [[nodiscard]] EntityId registerTimeFrame(std::string_view time_key,
                                             AnchorState anchor_state = AnchorState::LiveInMemory);

    /**
     * @brief Lookup historical or live descriptor for an EntityId in O(1).
     *
     * @param id EntityId to look up.
     * @return EntityDescriptor if @p id was ever allocated on this registry (before `clear()`),
     *         otherwise `std::nullopt`.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<EntityDescriptor> get(EntityId id) const;

    /**
     * @brief Lookup `ContainerMeta` for a container/clock ID, or the owning `ContainerMeta` for an element ID.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<ContainerMeta> containerMeta(EntityId id) const;

    /**
     * @brief Return the owning `ContainerEntity` / `TimeFrameEntity` ID for @p element_id,
     *        or `EntityId{0}` if unknown or owned by an implicit key-only container.
     * @note Thread-safe
     */
    [[nodiscard]] EntityId ownerContainer(EntityId element_id) const;

    /**
     * @brief Resolve the live `ContainerEntity` currently bound to @p data_key, or `EntityId{0}` if none.
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findContainerByKey(std::string_view data_key) const;

    /**
     * @brief Resolve the live `TimeFrameEntity` currently bound to @p time_key, or `EntityId{0}` if none.
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findTimeFrameByKey(std::string_view time_key) const;

    /**
     * @brief Rebind an existing EntityId to a new `(time, local_index)` tuple within its current owner.
     *
     * @pre local_index >= 0 (enforcement: assert)
     * @note Thread-safe; no-op if @p id is unknown
     */
    void rebindKey(EntityId id, TimeFrameIndex const & time, int local_index);

    /**
     * @brief Rebind a single element EntityId to a new owning `data_key` while keeping `(time, local_index)`.
     * @note Thread-safe; no-op if @p id is unknown
     */
    void rebindDataKey(EntityId id, std::string const & new_data_key);

    /**
     * @brief Atomically rebind an element EntityId to a new owning `data_key` and `(time, new_local_index)`.
     *
     * Used when moving elements across containers (`moveByEntityIds`) or compacting same-frame
     * sibling `local_index`es so two live entities never collide on `(owner, kind, time, local_index)`.
     *
     * @pre new_local_index >= 0 (enforcement: assert)
     * @note Thread-safe; no-op if @p id is unknown or is a container-level entity
     */
    void rebindOwnerAndIndex(EntityId id,
                             std::string_view new_data_key,
                             TimeFrameIndex const & time,
                             int new_local_index);

    /**
     * @brief Atomically rebind an element EntityId to a new owning `ContainerEntity` / `TimeFrameEntity`
     *        and `(time, new_local_index)`.
     *
     * @pre new_local_index >= 0 (enforcement: assert)
     * @note Thread-safe; no-op if @p id or @p new_owner_container_id is unknown
     */
    void rebindOwnerAndIndex(EntityId id,
                             EntityId new_owner_container_id,
                             TimeFrameIndex const & time,
                             int new_local_index);

    /**
     * @brief Rename or promote a `ContainerEntity` / `TimeFrameEntity` to @p new_key in O(1).
     *
     * Updates 1 `ContainerMeta::current_key_id` entry without touching any owned element slots,
     * rehashing the tuple table, or advancing `edit_version`.
     *
     * @note Thread-safe; no-op if @p container_id is not a registered container/clock entity
     */
    void rebindContainerKey(EntityId container_id, std::string_view new_key);

    /**
     * @brief Tombstone an EntityId as deleted (`isAlive(id) == false`) while preserving `get(id)`.
     * @note Thread-safe; idempotent and no-op if @p id is unknown
     */
    void markDeleted(EntityId id);

    /**
     * @brief Check whether @p id was allocated on this registry and has not been tombstoned.
     * @note Thread-safe
     */
    [[nodiscard]] bool isAlive(EntityId id) const;

    /**
     * @brief Return the current monotonic 32-bit `edit_version` of @p id (starts at `1`; `0` if unknown).
     * @note Thread-safe
     */
    [[nodiscard]] std::uint32_t editVersion(EntityId id) const;

    /**
     * @brief Return `{id, editVersion(id)}` for a registered @p id, or `{EntityId{0}, 0}` if unknown.
     * @note Thread-safe
     */
    [[nodiscard]] VersionedEntityId versionedId(EntityId id) const;

    /**
     * @brief Increment `edit_version` of a live registered entity or container by 1.
     * @note Thread-safe; no-op if @p id is unknown or tombstoned
     */
    void bumpVersion(EntityId id);

    /**
     * @brief Increment `edit_version` of a batch of live registered entities under a single mutex lock.
     * @note Thread-safe; skips unknown or tombstoned IDs
     */
    void bumpVersions(std::span<EntityId const> ids);

    /**
     * @brief Return the total number of EntityIds allocated in this session (live + tombstoned).
     * @note Thread-safe
     */
    [[nodiscard]] std::size_t slotCount() const;

    /**
     * @brief Return an estimate of dynamic heap memory (in bytes) owned by this EntityRegistry.
     * @note Thread-safe
     */
    [[nodiscard]] std::size_t memoryUsageBytes() const;

    /**
     * @brief Clear all registered entities, containers, and interned keys (session reset).
     * @note Thread-safe
     */
    void clear();

private:
    struct TransparentStringHash {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
    };

    static constexpr std::uint32_t kEmptyBucket = 0U;
    static constexpr std::uint32_t kTombstoneBucket = 0xFFFFFFFFU;

    [[nodiscard]] static std::size_t hashTupleKey(CompactTupleKey const & k) noexcept;
    [[nodiscard]] static bool slotMatchesKey(EntitySlot const & slot, CompactTupleKey const & key) noexcept;

    void resetUnlocked();
    [[nodiscard]] DataKeyId internKeyUnlocked(std::string_view key);
    [[nodiscard]] std::optional<DataKeyId> findKeyIdUnlocked(std::string_view key) const;
    [[nodiscard]] std::uint32_t ensureOrGetOwnerMetaForKeyUnlocked(DataKeyId key_id, bool is_clock);
    [[nodiscard]] EntityId registerContainerOrClockUnlocked(std::string_view key,
                                                            EntityKind container_kind,
                                                            DM_DataType data_type,
                                                            EntityId clock_entity_id,
                                                            AnchorState anchor_state);
    void rebindElementUnlocked(EntityId id,
                               std::uint32_t new_meta_idx,
                               std::int64_t new_time_value,
                               std::int32_t new_local_index);

    [[nodiscard]] EntityId findTupleUnlocked(CompactTupleKey const & key) const noexcept;
    void insertOrAssignTupleUnlocked(CompactTupleKey const & key, std::uint32_t slot_idx);
    void eraseTupleUnlocked(CompactTupleKey const & key, std::uint32_t expected_slot_idx) noexcept;
    void rehashTupleTableIfNeededUnlocked();
    void rebuildTupleTableUnlocked(std::size_t new_bucket_count);

    mutable std::mutex m_mutex;

    /// Direct EntityId-indexed arena (`m_slots[0]` is reserved null sentinel for `EntityId{0}`).
    std::vector<EntitySlot> m_slots;

    /// Container & clock metadata side table (`m_containers[0]` is reserved null sentinel).
    std::vector<ContainerMeta> m_containers;

    /// Interned key string pool (`m_key_names[0] == ""`).
    std::vector<std::string> m_key_names;
    std::unordered_map<std::string, DataKeyId, TransparentStringHash, std::equal_to<>> m_key_to_id;

    /// Separate alias namespaces for DataObjects (`ContainerEntity`) vs TimeFrames (`TimeFrameEntity`).
    std::unordered_map<DataKeyId, std::uint32_t> m_data_key_to_meta;
    std::unordered_map<DataKeyId, std::uint32_t> m_clock_key_to_meta;

    /// Flat power-of-2 open-addressed reverse tuple index storing 32-bit `m_slots` indices.
    std::vector<std::uint32_t> m_tuple_buckets;
    std::size_t m_tuple_live_count{0};
    std::size_t m_tuple_tombstone_count{0};
};

#endif// ENTITYREGISTRY_HPP

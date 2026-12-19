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
#include "Entity/ContainerIdentity.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

/**
 * @brief Interned logical string-key identifier inside EntityRegistry (`0` = empty `""` / detached).
 */
using DataKeyId = std::uint32_t;

/**
 * @brief Outcome of an atomic Mode 2 in-place container revision in `EntityRegistry`.
 */
enum class RevisionApplyStatus : std::uint8_t {
    Applied = 0,
    TargetNotAlive = 1,
    DataTypeMismatch = 2,
    ProtectedInMemoryRoot = 3
};

/**
 * @brief Result returned by `EntityRegistry::applyContainerRevision()`.
 */
struct RevisionApplyResult {
    RevisionApplyStatus status{RevisionApplyStatus::TargetNotAlive};
    std::uint32_t new_version{0};
    AnchorState effective_anchor_state{AnchorState::LiveInMemory};
};

/**
 * @brief Clock-paired internal storage coordinate for a live discrete element or `TimeEntity`.
 *
 * Returned ONLY when an `EntityId` is alive and carries an internal `TimeFrameIndex`
 * (`isDiscreteElementEntityKind(kind) || kind == EntityKind::TimeEntity`).
 * Never returned for tombstoned entities, `ContainerEntity`, or `TimeFrameEntity`
 * (preventing a container slot's `0` field from ever masquerading as frame `0`), and
 * pairs `storage_frame_index` with `clock_entity_id` and `owner_container_id` with
 * zero `std::string` heap allocations.
 */
struct ClockScopedStorageLocation {
    EntityId owner_container_id{0};///< Owning `ContainerEntity` (or `TimeFrameEntity` for `TimeEntity`)
    EntityId clock_entity_id{0};   ///< `TimeFrameEntity` clock defining `storage_frame_index`
    DataKeyId owner_key_id{0};     ///< Current interned logical alias ID of owner (`0` if detached/unnamed)
    EntityKind kind{EntityKind::PointEntity};
    TimeFrameIndex storage_frame_index{0};
    std::int32_t local_index{0};
    std::uint32_t edit_version{1};
};
static_assert(std::is_trivially_copyable_v<ClockScopedStorageLocation>,
              "ClockScopedStorageLocation must remain trivially copyable with zero heap allocations");

/**
 * @brief Complete zero-allocation historical audit record for an allocated `EntityId` (live or tombstoned).
 *
 * Explicitly carries `is_alive` and hides `storage_frame_index` behind `std::optional`
 * (`std::nullopt` for `ContainerEntity` and `TimeFrameEntity`). Use `EntityRegistry::keyName()`
 * only when formatting human-readable diagnostics or serializing JSON.
 */
struct HistoricalEntityRecord {
    EntityId owner_container_id{0};
    EntityId clock_entity_id{0};
    DataKeyId current_owner_key_id{0};///< Current interned logical alias ID of owner/self (`0` if detached)
    EntityKind kind{EntityKind::PointEntity};
    bool is_alive{false};
    std::optional<TimeFrameIndex> storage_frame_index{};
    std::int32_t local_index{0};
    std::uint32_t edit_version{1};
};
static_assert(std::is_trivially_copyable_v<HistoricalEntityRecord>,
              "HistoricalEntityRecord must remain trivially copyable with zero heap allocations");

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
    std::size_t live_element_count{0};                     ///< Live non-container element/frame slots owned by this meta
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
class EntityRegistry : public std::enable_shared_from_this<EntityRegistry> {
public:
    EntityRegistry();
    ~EntityRegistry();

    EntityRegistry(EntityRegistry const &) = delete;
    EntityRegistry & operator=(EntityRegistry const &) = delete;
    EntityRegistry(EntityRegistry &&) = delete;
    EntityRegistry & operator=(EntityRegistry &&) = delete;

    /**
     * @brief Get or create an EntityId for `(data_key, kind, time, local_index)`.
     *
     * @param data_key Logical key for the owning data object or TimeFrame (empty allowed; zero string alloc on hit)
     * @param kind Entity kind (Point, Line, Event, Interval, Mask, TimeEntity, ContainerEntity, TimeFrameEntity)
     * @param time TimeFrameIndex for the entity (interval start_time for IntervalEntity)
     * @param local_index True 0-based ordinal at @p time
     * @return EntityId for the tuple; idempotent while alive, never resurrects tombstoned IDs
     *
     * @pre local_index >= 0 (enforcement: assert)
     * @note Thread-safe
     */
    [[nodiscard]] EntityId ensureId(std::string_view data_key,
                                    EntityKind kind,
                                    TimeFrameIndex const & time,
                                    int local_index);

    /**
     * @brief Get or create an element/frame EntityId directly under an owning `ContainerEntity` / `TimeFrameEntity`.
     *
     * Zero string-key hashing or allocation.
     *
     * @pre owner_container_id must identify a registered container or clock entity (enforcement: assert)
     * @pre local_index >= 0 (enforcement: assert)
     * @note Thread-safe
     */
    [[nodiscard]] EntityId ensureId(EntityId owner_container_id,
                                    EntityKind kind,
                                    TimeFrameIndex const & time,
                                    int local_index);

    /**
     * @brief Batch-register EntityIds for parallel `(times, local_indices)` spans under a single mutex lock.
     *
     * Automatically uses the single-resize fresh contiguous `[base_id, base_id + N)` fast path when
     * the owning container currently has zero live elements and `(times, local_indices)` are strictly increasing.
     *
     * @pre times.size() == local_indices.size() && times.size() == out_ids.size() (enforcement: assert)
     * @pre every entry in local_indices is >= 0 (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once; 0 times when `times.empty()`)
     */
    void ensureIds(std::string_view data_key,
                   EntityKind kind,
                   std::span<TimeFrameIndex const> times,
                   std::span<int const> local_indices,
                   std::span<EntityId> out_ids);

    /**
     * @brief Batch-register EntityIds for parallel `(times, local_indices)` spans under @p owner_container_id.
     * @pre times.size() == local_indices.size() && times.size() == out_ids.size() (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureIds(EntityId owner_container_id,
                   EntityKind kind,
                   std::span<TimeFrameIndex const> times,
                   std::span<int const> local_indices,
                   std::span<EntityId> out_ids);

    /**
     * @brief Batch-register EntityIds for a span of timestamps grouped into contiguous equal-time runs.
     *
     * Computes 0-based `local_index` on the fly (`0` at each new timestamp, incrementing within
     * contiguous equal-timestamp runs) with zero temporary index-buffer allocation and 1 mutex lock.
     * Uses the single-resize fresh contiguous `[base_id, base_id + N)` fast path when the container
     * currently has zero live elements and @p grouped_times is monotonically non-decreasing.
     *
     * @pre grouped_times.size() == out_ids.size() (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureIdsGroupedByTime(std::string_view data_key,
                                EntityKind kind,
                                std::span<TimeFrameIndex const> grouped_times,
                                std::span<EntityId> out_ids);

    /**
     * @brief `ContainerEntity`-addressed overload of `ensureIdsGroupedByTime` (zero string hashing).
     * @pre grouped_times.size() == out_ids.size() (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureIdsGroupedByTime(EntityId owner_container_id,
                                EntityKind kind,
                                std::span<TimeFrameIndex const> grouped_times,
                                std::span<EntityId> out_ids);

    /**
     * @brief Batch-register `out_ids.size()` entities at a single @p time with ordinals
     *        `[start_local_index, start_local_index + out_ids.size())` under 1 mutex lock.
     *
     * @pre start_local_index >= 0 (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureIdsAtTime(std::string_view data_key,
                         EntityKind kind,
                         TimeFrameIndex time,
                         int start_local_index,
                         std::span<EntityId> out_ids);

    /**
     * @brief `ContainerEntity`-addressed overload of `ensureIdsAtTime` (zero string hashing).
     * @pre start_local_index >= 0 (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureIdsAtTime(EntityId owner_container_id,
                         EntityKind kind,
                         TimeFrameIndex time,
                         int start_local_index,
                         std::span<EntityId> out_ids);

    /**
     * @brief Batch-register `out_ids.size()` entities at sequential timestamps
     *        `[start_time, start_time + out_ids.size())` with `local_index = 0` under 1 mutex lock.
     *
     * Ideal for dense `TimeEntity` frame registration (`TimeFrameTableModel`, etc.).
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureSequentialIds(std::string_view key,
                             EntityKind kind,
                             TimeFrameIndex start_time,
                             std::span<EntityId> out_ids);

    /**
     * @brief `ContainerEntity` / `TimeFrameEntity`-addressed overload of `ensureSequentialIds`
     *        (zero string hashing).
     * @note Thread-safe (acquires `m_mutex` at most once)
     */
    void ensureSequentialIds(EntityId owner_container_id,
                             EntityKind kind,
                             TimeFrameIndex start_time,
                             std::span<EntityId> out_ids);

    /**
     * @brief Register (or promote an implicit key entry to) a `ContainerEntity` catalog slot.
     *
     * If @p data_key is empty, allocates an independent unbound `ContainerMeta` and `ContainerEntity`
     * ID (suitable for detached preview DataObjects). If @p data_key is non-empty and an implicit
     * `ContainerMeta` without a `container_id` already exists for @p data_key, attaches the newly
     * minted `ContainerEntity` ID to that existing `ContainerMeta` so previously registered elements
     * under @p data_key automatically report it as their owner.
     *
     * @param notify Whether to notify `catalogObservers()` outside `m_mutex` when catalog state changes.
     * @param initial_version Initial 1-based `edit_version` when minting a new container slot.
     * @note Thread-safe (`catalogObservers()` fires after releasing `m_mutex`)
     */
    [[nodiscard]] EntityId registerContainer(std::string_view data_key,
                                             DM_DataType data_type,
                                             EntityId clock_entity_id = EntityId{0},
                                             AnchorState anchor_state = AnchorState::LiveInMemory,
                                             NotifyObservers notify = NotifyObservers::Yes,
                                             std::uint32_t initial_version = 1U);

    /**
     * @brief Atomically register (or promote) a `ContainerEntity` and batch-register its
     *        `grouped_times` discrete elements under a SINGLE `m_mutex` lock.
     *
     * Preserves the 1-lock bulk registration contract in `DataManager::setData()` even for
     * 200,000-element datasets while binding all elements directly to the `ContainerEntity`.
     *
     * @pre grouped_times.size() == out_element_ids.size() (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` once)
     */
    [[nodiscard]] EntityId registerContainerWithGroupedElements(
            std::string_view data_key,
            DM_DataType data_type,
            EntityId clock_entity_id,
            AnchorState anchor_state,
            std::uint32_t initial_version,
            EntityKind element_kind,
            std::span<TimeFrameIndex const> grouped_times,
            std::span<EntityId> out_element_ids,
            NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Register (or promote an implicit clock-key entry to) a `TimeFrameEntity` catalog slot.
     * @param notify Whether to notify `catalogObservers()` outside `m_mutex` when catalog state changes.
     * @param initial_version Initial 1-based `edit_version` when minting a new clock slot.
     * @note Thread-safe (`catalogObservers()` fires after releasing `m_mutex`)
     */
    [[nodiscard]] EntityId registerTimeFrame(std::string_view time_key,
                                             AnchorState anchor_state = AnchorState::LiveInMemory,
                                             NotifyObservers notify = NotifyObservers::Yes,
                                             std::uint32_t initial_version = 1U);

    /**
     * @brief Lookup the raw 24-byte `EntitySlot` ONLY if @p id is currently alive (`0` allocations).
     *
     * Returns `std::nullopt` if @p id is unknown or tombstoned.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<EntitySlot> getSlotIfAlive(EntityId id) const;

    /**
     * @brief Lookup clock-paired internal storage coordinates for a live temporal entity
     *        (`Point`, `Line`, `Mask`, `Event`, `Interval`, or `TimeEntity`) with zero allocations.
     *
     * Returns `std::nullopt` if @p id is unknown, tombstoned, or a `ContainerEntity` / `TimeFrameEntity`
     * (so container/clock slots can never masquerade as `TimeFrameIndex{0}`).
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<ClockScopedStorageLocation>
    findLiveStorageLocation(EntityId id) const;

    /**
     * @brief Explicitly tombstone-inclusive zero-allocation historical audit lookup for @p id.
     *
     * Surfaces `bool is_alive` and sets `storage_frame_index` to `std::nullopt` on
     * `ContainerEntity` / `TimeFrameEntity` slots. Reserved for provenance, `undo()`,
     * and invariant/oracle audits.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<HistoricalEntityRecord> getHistorical(EntityId id) const;

    /**
     * @brief Read-only lookup of a live element or `TimeEntity` by `(owner_container_id, kind, time, local_index)`.
     *
     * Never allocates or mints new `EntityId`s (returns `EntityId{0}` if @p owner_container_id is
     * invalid/tombstoned or no live slot matches the tuple).
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findId(EntityId owner_container_id,
                                  EntityKind kind,
                                  TimeFrameIndex const & time,
                                  int local_index = 0) const;

    /**
     * @brief Read-only lookup of a live element or `TimeEntity` by `(key, kind, time, local_index)`.
     *
     * Never allocates or mints new `EntityId`s (returns `EntityId{0}` if no live slot matches).
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findId(std::string_view key,
                                  EntityKind kind,
                                  TimeFrameIndex const & time,
                                  int local_index = 0) const;

    /**
     * @brief Lookup the raw 24-byte `EntitySlot` for @p id in O(1) with zero `std::string` allocation.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<EntitySlot> getSlot(EntityId id) const;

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
     * @brief Return the current logical name for a `ContainerEntity`, `TimeFrameEntity`, or owned element,
     *        or an empty string if @p id is unknown or detached (`""`).
     * @note Thread-safe
     */
    [[nodiscard]] std::string containerName(EntityId id) const;

    /**
     * @brief Non-mutating zero-allocation lookup of an already-interned key string (`0` for `""`,
     *        `std::nullopt` if @p key has never been interned in this registry).
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<DataKeyId> findInternedKeyId(std::string_view key) const;

    /**
     * @brief Return the current interned `DataKeyId` for a live `EntityId`'s owner (or self for
     *        containers/clocks), or `std::nullopt` if @p id is unknown or tombstoned (`0` allocations).
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<DataKeyId> findLiveOwnerKeyId(EntityId id) const;

    /**
     * @brief Return the string corresponding to @p key_id (or `""` if out of range / `0`).
     *        Intended only for JSON serialization and human-readable diagnostic messages.
     * @note Thread-safe
     */
    [[nodiscard]] std::string keyName(DataKeyId key_id) const;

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
     * @brief Resolve the live `TimeFrameEntity` currently bound to interned @p key_id (`0` allocations).
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findTimeFrameByKeyId(DataKeyId key_id) const;

    /**
     * @brief Return all `ContainerEntity` IDs that have ever been bound to @p data_key in this session,
     *        in chronological order (most recent holder at `.back()`; empty if never existed).
     *
     * Scans zero element slots (`O(1)` lookup in the container key-history catalog).
     * @note Thread-safe
     */
    [[nodiscard]] std::vector<EntityId> historicalContainersForKey(std::string_view data_key) const;

    /**
     * @brief Return all `TimeFrameEntity` IDs that have ever been bound to @p time_key in this session,
     *        in chronological order (most recent holder at `.back()`; empty if never existed).
     * @note Thread-safe
     */
    [[nodiscard]] std::vector<EntityId> historicalTimeFramesForKey(std::string_view time_key) const;

    /**
     * @brief Return all live `ContainerEntity` IDs in registration order (optionally filtered by @p filter_type).
     *
     * Walks only the narrow `m_containers` side-table, never the element arena `m_slots`.
     * @note Thread-safe
     */
    [[nodiscard]] std::vector<EntityId> liveContainers(
            std::optional<DM_DataType> filter_type = std::nullopt) const;

    /**
     * @brief Return all live `TimeFrameEntity` clock IDs in registration order.
     *
     * Walks only the narrow `m_containers` side-table, never the element arena `m_slots`.
     * @note Thread-safe
     */
    [[nodiscard]] std::vector<EntityId> liveTimeFrames() const;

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
    void rebindDataKey(EntityId id, std::string_view new_data_key);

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
     * @brief Authoritatively rename, promote (`"" -> new_key`), or detach (`old_key -> ""`) a live
     *        `ContainerEntity` or `TimeFrameEntity` in O(1) with collision rejection.
     *
     * Updates 1 `ContainerMeta::current_key_id` entry without touching any owned element slots,
     * rehashing the tuple table, or advancing `edit_version`. Rejects the rename (`returns false`)
     * if @p container_id is not a live container/clock entity, or if @p new_key is non-empty and
     * already bound to a different live container/clock in the same namespace.
     *
     * @param container_id Target `ContainerEntity` or `TimeFrameEntity` ID.
     * @param new_key New logical alias (empty `""` detaches the container from the active alias table).
     * @param notify Whether to fire `catalogObservers()` outside `m_mutex` when the alias actually changes.
     * @return `true` if renamed (or already had @p new_key); `false` if invalid/tombstoned or colliding.
     * @note Thread-safe (`catalogObservers()` fires after releasing `m_mutex`)
     */
    [[nodiscard]] bool renameContainer(EntityId container_id,
                                       std::string_view new_key,
                                       NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Compatibility alias for `renameContainer(container_id, new_key, notify)`.
     */
    bool rebindContainerKey(EntityId container_id,
                            std::string_view new_key,
                            NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Tombstone an EntityId as deleted (`isAlive(id) == false`) while preserving `get(id)`.
     *
     * When @p id is a live `ContainerEntity` or `TimeFrameEntity`, unbinds its active key alias
     * (preserving historical name & key history) and notifies `catalogObservers()` outside `m_mutex`
     * when `notify == NotifyObservers::Yes`. Element-level deletions never fire `catalogObservers()`.
     *
     * @note Thread-safe; idempotent and no-op if @p id is unknown
     */
    void markDeleted(EntityId id, NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Tombstone a batch of EntityIds under a single `m_mutex` lock.
     *
     * Fires `catalogObservers()` at most once outside `m_mutex` if any container/clock entity
     * was tombstoned and `notify == NotifyObservers::Yes`.
     *
     * @note Thread-safe (acquires `m_mutex` at most once; 0 times when `ids.empty()`)
     */
    void markDeletedBatch(std::span<EntityId const> ids,
                          NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Update `ContainerMeta::clock_entity_id` for a live `ContainerEntity`.
     * @note Thread-safe; no-op if @p container_id is not a live `ContainerEntity`
     */
    void setContainerClock(EntityId container_id, EntityId clock_entity_id);

    /**
     * @brief Query `ContainerMeta::anchor_state` for a container, clock, or owned element ID.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<AnchorState> anchorState(EntityId id) const;

    /**
     * @brief Update `ContainerMeta::anchor_state` for a live `ContainerEntity` or `TimeFrameEntity`.
     * @note Thread-safe (`catalogObservers()` fires outside `m_mutex` when `notify == NotifyObservers::Yes`)
     */
    void setAnchorState(EntityId container_id,
                        AnchorState anchor_state,
                        NotifyObservers notify = NotifyObservers::No);

    /**
     * @brief Single-lock fast path for `DataManager` to resolve @p time_key, check whether
     *        @p data_key already maps to a live hosted container, and—when fresh—atomically
     *        register (or promote) the `ContainerEntity` and its `grouped_times` elements.
     *
     * Acquires `m_mutex` **once** even for 200,000-element datasets.
     */
    [[nodiscard]] HostedRegistrationResult tryRegisterFreshHostedContainer(
            std::string_view data_key,
            std::string_view time_key,
            DM_DataType data_type,
            AnchorState anchor_state,
            std::uint32_t initial_version,
            EntityId detached_preview_id,
            bool has_discrete_elements,
            EntityKind element_kind,
            std::span<TimeFrameIndex const> grouped_times,
            std::span<EntityId> out_element_ids,
            bool (*is_clock_hosted)(void const *, EntityId) noexcept,
            bool (*is_container_hosted)(void const *, EntityId) noexcept,
            void const * host_ctx,
            NotifyObservers notify = NotifyObservers::No);

    /**
     * @brief Atomically apply a Mode 2 (`InPlaceRevision`) transition to @p container_id under
     *        a single `m_mutex` lock: enforces `AnchorState::InMemoryRoot` protection unless
     *        @p allow_destructive_in_memory_root_overwrite is true, tombstones @p dropped_element_ids,
     *        rebinds/bumps surviving carried-forward element IDs, mints fresh IDs for `EntityId{0}`
     *        entries in @p in_out_element_ids, and increments @p container_id's `edit_version`.
     */
    [[nodiscard]] RevisionApplyResult applyContainerRevision(
            EntityId container_id,
            DM_DataType expected_data_type,
            EntityId new_clock_id,
            bool allow_destructive_in_memory_root_overwrite,
            bool has_discrete_elements,
            EntityKind element_kind,
            std::span<EntityId const> dropped_element_ids,
            std::span<TimeFrameIndex const> revised_grouped_times,
            std::span<EntityId> in_out_element_ids);

    /**
     * @brief Synchronize a live entity or container slot's `edit_version` to `max(1, version)`.
     * @note Thread-safe; no-op if @p id is unknown or tombstoned
     */
    void setEditVersion(EntityId id, std::uint32_t version);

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
     * @brief Return the cumulative number of `m_mutex` lock acquisitions on this registry.
     *
     * Read via relaxed atomic without acquiring `m_mutex`, enabling deterministic verification
     * that bulk registration acquires `m_mutex` exactly once.
     */
    [[nodiscard]] std::uint64_t mutexLockCount() const noexcept {
        return m_mutex_lock_count.load(std::memory_order_relaxed);
    }

    /**
     * @brief Access the container/clock catalog observer channel.
     *
     * Fires outside `m_mutex` whenever a `ContainerEntity` or `TimeFrameEntity` is registered,
     * renamed/promoted/detached, or tombstoned. Never fires on element-level operations.
     */
    [[nodiscard]] ObserverData & catalogObservers() noexcept { return m_catalog_observers; }
    [[nodiscard]] ObserverData const & catalogObservers() const noexcept { return m_catalog_observers; }

    /**
     * @brief Clear all registered entities, containers, and interned keys (session reset).
     * @note Thread-safe
     */
    void clear();

    /**
     * @brief Return a weak lifetime token for stack-allocated `EntityRegistry` instances
     *        not managed by `std::shared_ptr<EntityRegistry>` (used in standalone unit tests).
     *
     * Cleared to `nullptr` inside `~EntityRegistry()` so `ContainerIdentity` handles never dangle.
     * @note Thread-safe
     */
    [[nodiscard]] std::weak_ptr<EntityRegistry *> stackLifetimeToken();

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
    void recordLockAcquiredUnlocked() const noexcept {
        m_mutex_lock_count.fetch_add(1U, std::memory_order_relaxed);
    }
    [[nodiscard]] DataKeyId internKeyUnlocked(std::string_view key);
    [[nodiscard]] std::optional<DataKeyId> findKeyIdUnlocked(std::string_view key) const;
    [[nodiscard]] std::uint32_t ensureOrGetOwnerMetaForKeyUnlocked(DataKeyId key_id, bool is_clock);
    [[nodiscard]] std::uint32_t resolveOwnerMetaForContainerUnlocked(EntityId owner_container_id) const noexcept;
    [[nodiscard]] EntityId ensureIdForMetaUnlocked(std::uint32_t meta_idx,
                                                   EntityKind kind,
                                                   std::int64_t time_value,
                                                   std::int32_t local_index);
    void ensureIdsForMetaUnlocked(std::uint32_t meta_idx,
                                  EntityKind kind,
                                  std::span<TimeFrameIndex const> times,
                                  std::span<int const> local_indices,
                                  std::span<EntityId> out_ids);
    void ensureIdsGroupedByTimeForMetaUnlocked(std::uint32_t meta_idx,
                                               EntityKind kind,
                                               std::span<TimeFrameIndex const> grouped_times,
                                               std::span<EntityId> out_ids);
    void ensureIdsAtTimeForMetaUnlocked(std::uint32_t meta_idx,
                                        EntityKind kind,
                                        TimeFrameIndex time,
                                        std::int32_t start_local_index,
                                        std::span<EntityId> out_ids);
    void ensureSequentialIdsForMetaUnlocked(std::uint32_t meta_idx,
                                            EntityKind kind,
                                            TimeFrameIndex start_time,
                                            std::span<EntityId> out_ids);
    [[nodiscard]] EntityId registerContainerOrClockUnlocked(std::string_view key,
                                                            EntityKind container_kind,
                                                            DM_DataType data_type,
                                                            EntityId clock_entity_id,
                                                            AnchorState anchor_state,
                                                            std::uint32_t initial_version,
                                                            bool & out_catalog_changed);
    [[nodiscard]] bool markDeletedSingleUnlocked(EntityId id);
    void recordKeyHistoryUnlocked(DataKeyId key_id, EntityId container_id, bool is_clock);
    void rebindElementUnlocked(EntityId id,
                               std::uint32_t new_meta_idx,
                               std::int64_t new_time_value,
                               std::int32_t new_local_index);

    [[nodiscard]] EntityId findTupleUnlocked(CompactTupleKey const & key) const noexcept;
    void insertOrAssignTupleUnlocked(CompactTupleKey const & key, std::uint32_t slot_idx);
    void insertFreshUniqueTuplePreallocatedUnlocked(CompactTupleKey const & key, std::uint32_t slot_idx) noexcept;
    void eraseTupleUnlocked(CompactTupleKey const & key, std::uint32_t expected_slot_idx) noexcept;
    void rehashTupleTableIfNeededUnlocked();
    void reserveTupleCapacityForAdditionalLiveUnlocked(std::size_t additional_live);
    void rebuildTupleTableUnlocked(std::size_t new_bucket_count);

    mutable std::mutex m_mutex;
    mutable std::atomic<std::uint64_t> m_mutex_lock_count{0};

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

    /// Append-only chronological history of `ContainerEntity` / `TimeFrameEntity` IDs per interned key.
    std::unordered_map<DataKeyId, std::vector<EntityId>> m_data_key_history;
    std::unordered_map<DataKeyId, std::vector<EntityId>> m_clock_key_history;

    /// Flat power-of-2 open-addressed reverse tuple index storing 32-bit `m_slots` indices.
    std::vector<std::uint32_t> m_tuple_buckets;
    std::size_t m_tuple_live_count{0};
    std::size_t m_tuple_tombstone_count{0};

    /// Observer channel for container/clock catalog changes (invoked strictly outside `m_mutex`).
    ObserverData m_catalog_observers{"EntityRegistryCatalog"};

    /// Lazily allocated lifetime token for stack-allocated `EntityRegistry` instances in unit tests.
    std::shared_ptr<EntityRegistry *> m_stack_token;
};

/**
 * @brief Scoped live handle to an `EntityRegistry` acquired safely from a `ContainerIdentity`.
 *
 * Keeps `std::shared_ptr<EntityRegistry>` alive for the duration of the caller's scope when
 * `shared_ptr`-managed (e.g., `DataManager`), or validates the stack lifetime token for
 * standalone unit-test `EntityRegistry` instances.
 */
struct LockedEntityRegistry {
    std::shared_ptr<EntityRegistry> shared_owner{};
    std::shared_ptr<EntityRegistry *> stack_token{};
    EntityRegistry * ptr{nullptr};

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return ptr != nullptr; }
    [[nodiscard]] constexpr EntityRegistry * get() const noexcept { return ptr; }
    [[nodiscard]] constexpr EntityRegistry * operator->() const noexcept { return ptr; }
    [[nodiscard]] constexpr EntityRegistry & operator*() const noexcept { return *ptr; }
};

/**
 * @brief Safely lock the `EntityRegistry` associated with @p identity (returns empty handle if
 *        unbound or if the `EntityRegistry` has already been destroyed).
 */
[[nodiscard]] LockedEntityRegistry acquireContainerRegistry(ContainerIdentity const & identity) noexcept;

/**
 * @brief Bind @p identity to a `std::shared_ptr<EntityRegistry>` and @p container_id.
 */
void bindContainerIdentityToRegistry(
        ContainerIdentity & identity,
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        bool owns_detached_preview_slot = false,
        std::uint32_t synced_version = 0U) noexcept;

/**
 * @brief Bind @p identity to a raw `EntityRegistry *` (automatically upgrading to `weak_from_this()`
 *        when `shared_ptr`-managed, or `stackLifetimeToken()` for stack-allocated test registries).
 */
void bindContainerIdentityToRawRegistry(
        ContainerIdentity & identity,
        EntityRegistry * registry,
        EntityId container_id,
        bool owns_detached_preview_slot = false) noexcept;

/**
 * @brief Allocate (or reuse in place) a single unbound preview `ContainerEntity` (`key == ""`)
 *        for an interactive detached widget preview, with automatic RAII teardown if never promoted.
 */
[[nodiscard]] EntityId registerDetachedPreviewContainer(
        ContainerIdentity & identity,
        std::shared_ptr<EntityRegistry> const & registry,
        DM_DataType data_type,
        EntityId clock_entity_id = EntityId{0});

#endif// ENTITYREGISTRY_HPP

/**
 * @file EntityRegistry.hpp
 * @brief Thread-safe flat-arena registry for session-scoped entity, container, and clock identifiers
 * @ingroup Entity
 *
 * Stores session-scoped entities in a direct `EntityId`-indexed `std::vector<EntitySlot>` (12 B/slot),
 * interns logical key strings once (`DataKeyId`), tracks `ContainerMeta` entries and bipartite
 * `OpNode` provenance records for containers (`ContainerEntity`) and clocks (`TimeFrameEntity`), and
 * maintains a dedicated sparse open-addressed `(clock_meta_idx, TimeFrameIndex) <-> EntityId` index
 * strictly for `EntityKind::TimeEntity` frames. Owning discrete containers remain the sole
 * authoritative store of their elements' internal `TimeFrameIndex` timestamps and ordinals.
 *
 * @note Owns session identity, catalog metadata, declarative provenance graphs, and the session
 *       `EntityGroupManager`; never stores container payload buffers or executes domain algorithms.
 */
#ifndef ENTITYREGISTRY_HPP
#define ENTITYREGISTRY_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/ContainerIdentity.hpp"
#include "Entity/ContainerRegistration.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

class EntityGroupManager;

/**
 * @brief Interned logical string-key identifier inside EntityRegistry (`0` = empty `""` / detached).
 */
using DataKeyId = std::uint32_t;

/**
 * @brief Outcome of an atomic in-place container revision in `EntityRegistry`.
 *
 * @see EntityRegistry::applyContainerRevision
 * @see DataManager::reviseDataInPlace
 */
enum class RevisionApplyStatus : std::uint8_t {
    Applied = 0,
    TargetNotAlive = 1,
    DataTypeMismatch = 2,
    ProtectedManualOrigin = 3
};

/**
 * @brief Result returned by `EntityRegistry::applyContainerRevision()`.
 */
struct RevisionApplyResult {
    RevisionApplyStatus status{RevisionApplyStatus::TargetNotAlive};
    std::uint32_t new_version{0};
    ContainerOrigin effective_origin{ContainerOrigin::Derived};
};

/**
 * @brief Zero-allocation live ownership record for any currently alive `EntityId`.
 *
 * For discrete elements, `owner_container_id` and `clock_entity_id` identify the owning
 * `ContainerEntity` and its `TimeFrameEntity` clock so `IPayloadProvider` can resolve temporal
 * positions directly from the authoritative container.
 */
struct LiveEntityOwnership {
    EntityId owner_container_id{0};///< Owning `ContainerEntity` (`TimeFrameEntity` for `TimeEntity`; self for containers/clocks)
    EntityId clock_entity_id{0};   ///< Associated `TimeFrameEntity` clock (`EntityId{0}` if unset)
    DataKeyId owner_key_id{0};     ///< Current interned logical alias ID of owner/self (`0` if detached/unnamed)
    EntityKind kind{EntityKind::PointEntity};
    std::uint32_t edit_version{1};
};
static_assert(std::is_trivially_copyable_v<LiveEntityOwnership>,
              "LiveEntityOwnership must remain trivially copyable with zero heap allocations");

/**
 * @brief Zero-allocation live clock-frame coordinate returned exclusively for `EntityKind::TimeEntity`.
 *
 * Never returned for tombstoned slots, discrete container elements, `ContainerEntity`, or `TimeFrameEntity`.
 */
struct TimeEntityLocation {
    EntityId clock_entity_id{0};  ///< Owning `TimeFrameEntity` (`EntityId{0}` if implicit key-only clock)
    DataKeyId clock_key_id{0};    ///< Current interned `TimeKey` ID
    TimeFrameIndex frame_index{0};///< Immutable frame index within that `TimeFrame`
    std::uint32_t edit_version{1};
};
static_assert(std::is_trivially_copyable_v<TimeEntityLocation>,
              "TimeEntityLocation must remain trivially copyable with zero heap allocations");

/**
 * @brief Single-lock batch routing entry populated by `EntityRegistry::resolveBatchRouting()`.
 */
struct ResolvedEntityRouting {
    EntityId owner_container_id{0};
    EntityId clock_entity_id{0};
    EntityKind kind{EntityKind::ContainerEntity};
    bool alive{false};
    TimeFrameIndex time_entity_frame{-1};///< Populated when `alive && kind == EntityKind::TimeEntity`
};
static_assert(std::is_trivially_copyable_v<ResolvedEntityRouting>,
              "ResolvedEntityRouting must remain trivially copyable");

/**
 * @brief Complete zero-allocation historical audit record for an allocated `EntityId` (live or tombstoned).
 *
 * Explicitly carries `is_alive` and populates `time_entity_frame` strictly when
 * `kind == EntityKind::TimeEntity` (`std::nullopt` for discrete elements, `ContainerEntity`,
 * and `TimeFrameEntity`, because discrete elements store timestamps solely inside their owning
 * `DataObject` containers).
 */
struct HistoricalEntityRecord {
    EntityId owner_container_id{0};
    EntityId clock_entity_id{0};
    DataKeyId current_owner_key_id{0};///< Current interned logical alias ID of owner/self (`0` if detached)
    EntityKind kind{EntityKind::PointEntity};
    bool is_alive{false};
    std::optional<TimeFrameIndex> time_entity_frame{};
    std::uint32_t edit_version{1};
};
static_assert(std::is_trivially_copyable_v<HistoricalEntityRecord>,
              "HistoricalEntityRecord must remain trivially copyable with zero heap allocations");

/**
 * @brief Session catalog entry for a DataObject (`ContainerEntity`) or TimeFrame (`TimeFrameEntity`).
 */
struct ContainerMeta {
    EntityId container_id{0};                               ///< Back-link to ContainerEntity/TimeFrameEntity slot (0 if implicit key-only)
    DataKeyId current_key_id{0};                            ///< Current interned DataManager alias (`0` if unbound/detached)
    DM_DataType data_type{DM_DataType::Unknown};            ///< DataObject runtime category (`DM_DataType::Time` for clocks)
    EntityId clock_entity_id{0};                            ///< Associated TimeFrameEntity ID (`0` if unset)
    ContainerOrigin origin{ContainerOrigin::ManualInMemory};///< How this container/clock entered the session
    std::uint32_t head_op_id{0};                            ///< Latest incoming OpNode index in provenance arena (`0` if root)
    std::uint64_t merkle_hash{0};                           ///< Current revision content/provenance Merkle hash
    std::size_t live_element_count{0};                      ///< Live non-container element/frame slots owned by this meta
    EntityKind container_kind{EntityKind::ContainerEntity}; ///< `ContainerEntity` or `TimeFrameEntity`
};

/**
 * @brief Compact 12-byte direct-indexed arena slot for an allocated EntityId (`m_slots[id.id]`).
 */
struct EntitySlot {
    static constexpr std::uint8_t kAliveFlag = 0x01U;

    std::uint32_t edit_version{1};           ///< 4 B: Monotonic per-entity/container edit counter (starts at 1)
    std::uint32_t owner_or_meta_idx{0};      ///< 4 B: Index into `m_containers` (owner for elements; self for containers/clocks)
    EntityKind kind{EntityKind::PointEntity};///< 1 B: Element, TimeEntity, ContainerEntity, or TimeFrameEntity
    std::uint8_t flags{0};                   ///< 1 B: Bit 0 (`kAliveFlag`) = 1 when alive, 0 when tombstoned
    std::uint16_t reserved{0};               ///< 2 B: Explicit alignment padding -> 12 bytes total

    [[nodiscard]] constexpr bool isAlive() const noexcept {
        return (flags & kAliveFlag) != 0U;
    }
};
static_assert(sizeof(EntitySlot) == 12, "EntitySlot must remain exactly 12 bytes");
static_assert(sizeof(EntitySlot) <= 16, "EntitySlot must not exceed 16 bytes");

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

    // ======= Discrete Element Minting (Coordinate-Free, Zero Hash Inserts) =======

    /**
     * @brief Mint a fresh discrete element `EntityId` directly under @p owner_container_id.
     *
     * Performs zero hash-table inserts or string allocations; owning containers remain the sole
     * authoritative store of element timestamps and within-frame ordinals.
     *
     * @pre isDiscreteElementEntityKind(kind) (enforcement: assert)
     * @pre owner_container_id must identify a registered `ContainerEntity` (enforcement: assert)
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] EntityId mintElementId(EntityId owner_container_id, EntityKind kind);

    /**
     * @brief Mint a fresh discrete element `EntityId` under logical key @p data_key
     *        (attaching to an existing or implicit `ContainerMeta` entry).
     *
     * @pre isDiscreteElementEntityKind(kind) (enforcement: assert)
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] EntityId mintElementId(std::string_view data_key, EntityKind kind);

    /**
     * @brief Batch-mint `out_ids.size()` fresh contiguous `[base_id, base_id + N)` discrete element
     *        `EntityId`s under @p owner_container_id in O(1) (`m_slots.resize()` + counter bump,
     *        zero hash-table allocations or inserts).
     *
     * @pre isDiscreteElementEntityKind(kind) (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` once; 0 times when `out_ids.empty()`)
     */
    void mintElementIds(EntityId owner_container_id,
                        EntityKind kind,
                        std::span<EntityId> out_ids);

    /**
     * @brief Batch-mint `out_ids.size()` fresh contiguous discrete element `EntityId`s under @p data_key.
     *
     * @pre isDiscreteElementEntityKind(kind) (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` once; 0 times when `out_ids.empty()`)
     */
    void mintElementIds(std::string_view data_key,
                        EntityKind kind,
                        std::span<EntityId> out_ids);

    /**
     * @brief Ensure every element slot in @p in_out_ids holds a live discrete `EntityId` owned by
     *        @p owner_container_id, preserving any entry already alive and owned by @p owner_container_id
     *        and minting fresh IDs for `EntityId{0}` or foreign/dead entries.
     *
     * Used by `rebuildAllEntityIds()` so calling it on an already-populated container is idempotent
     * and leak-free while calling it on a freshly loaded `EntityId{0}` buffer allocates a contiguous
     * `[base_id, base_id + N)` range in 1 lock with zero hash-table inserts.
     *
     * @pre isDiscreteElementEntityKind(kind) (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` once; 0 times when `in_out_ids.empty()`)
     */
    void ensureContainerElementIds(EntityId owner_container_id,
                                   EntityKind kind,
                                   std::span<EntityId> in_out_ids);

    // ======= Dedicated Sparse TimeEntity Frame Interning =======

    /**
     * @brief Get or lazily mint the `EntityKind::TimeEntity` handle for `(clock_entity_id, frame_index)`.
     *
     * Idempotent while alive; never resurrects tombstoned IDs.
     * @pre clock_entity_id must identify a registered `TimeFrameEntity` (enforcement: assert)
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] EntityId ensureTimeEntityId(EntityId clock_entity_id, TimeFrameIndex frame_index);

    /**
     * @brief Get or lazily mint the `EntityKind::TimeEntity` handle for `(time_key, frame_index)`.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] EntityId ensureTimeEntityId(std::string_view time_key, TimeFrameIndex frame_index);

    /**
     * @brief Batch-ensure `out_ids.size()` `EntityKind::TimeEntity` handles at sequential frame
     *        indices `[start_frame, start_frame + out_ids.size())` under @p clock_entity_id in 1 lock.
     * @note Thread-safe (acquires `m_mutex` at most once; 0 times when `out_ids.empty()`)
     */
    void ensureSequentialTimeEntityIds(EntityId clock_entity_id,
                                       TimeFrameIndex start_frame,
                                       std::span<EntityId> out_ids);

    /**
     * @brief Key-addressed overload of `ensureSequentialTimeEntityIds`.
     * @note Thread-safe (acquires `m_mutex` at most once; 0 times when `out_ids.empty()`)
     */
    void ensureSequentialTimeEntityIds(std::string_view time_key,
                                       TimeFrameIndex start_frame,
                                       std::span<EntityId> out_ids);

    /**
     * @brief Read-only lookup of a live `EntityKind::TimeEntity` by `(clock_entity_id, frame_index)`.
     *
     * Never allocates or mints new slots (returns `EntityId{0}` if not yet registered or tombstoned).
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findTimeEntityId(EntityId clock_entity_id,
                                            TimeFrameIndex frame_index) const;

    /**
     * @brief Read-only lookup of a live `EntityKind::TimeEntity` by `(time_key, frame_index)`.
     * @note Thread-safe
     */
    [[nodiscard]] EntityId findTimeEntityId(std::string_view time_key,
                                            TimeFrameIndex frame_index) const;

    // ======= Container & TimeFrame Catalog Registration =======

    /**
     * @brief Register (or promote an implicit key entry to) a `ContainerEntity` catalog slot.
     *
     * @param notify Whether to notify `catalogObservers()` outside `m_mutex` when catalog state changes.
     * @param initial_version Initial 1-based `edit_version` when minting a new container slot.
     * @note Thread-safe (`catalogObservers()` fires after releasing `m_mutex`)
     */
    [[nodiscard]] EntityId registerContainer(
            std::string_view data_key,
            DM_DataType data_type,
            EntityId clock_entity_id = EntityId{0},
            NotifyObservers notify = NotifyObservers::Yes,
            std::uint32_t initial_version = 1U,
            ContainerOrigin origin = ContainerOrigin::ManualInMemory);

    /**
     * @brief Atomically register (or promote) a `ContainerEntity` and batch-mint
     *        `out_element_ids.size()` contiguous discrete elements under a SINGLE `m_mutex` lock
     *        with zero hash-table inserts.
     *
     * @pre isDiscreteElementEntityKind(element_kind) (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` once)
     */
    [[nodiscard]] EntityId registerContainerWithElements(
            std::string_view data_key,
            DM_DataType data_type,
            EntityId clock_entity_id,
            std::uint32_t initial_version,
            EntityKind element_kind,
            std::span<EntityId> out_element_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            ContainerOrigin origin = ContainerOrigin::ManualInMemory);

    /**
     * @brief Register (or promote an implicit clock-key entry to) a `TimeFrameEntity` catalog slot.
     * @note Thread-safe (`catalogObservers()` fires after releasing `m_mutex`)
     */
    [[nodiscard]] EntityId registerTimeFrame(
            std::string_view time_key,
            ContainerOrigin origin = ContainerOrigin::ManualInMemory,
            NotifyObservers notify = NotifyObservers::Yes,
            std::uint32_t initial_version = 1U);

    // ======= Lookups & Ownership Introspection =======

    /**
     * @brief Lookup the raw 12-byte `EntitySlot` ONLY if @p id is currently alive (`0` allocations).
     *
     * Returns `std::nullopt` if @p id is unknown or tombstoned.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<EntitySlot> getSlotIfAlive(EntityId id) const;

    /**
     * @brief Lookup live ownership & clock routing for @p id (`0` allocations).
     *
     * Returns `std::nullopt` if @p id is unknown or tombstoned.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<LiveEntityOwnership> findLiveOwnership(EntityId id) const;

    /**
     * @brief Lookup the live `(clock_entity_id, clock_key_id, frame_index)` of a `TimeEntity` (`0` allocations).
     *
     * Returns `std::nullopt` if @p id is unknown, tombstoned, or not an `EntityKind::TimeEntity`.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<TimeEntityLocation> findLiveTimeEntity(EntityId id) const;

    /**
     * @brief Populate ownership/clock routing for a batch of `EntityId`s under a SINGLE `m_mutex` lock.
     *
     * Eliminates per-row mutex overhead in batch scatter-plot and feature-table frame resolution.
     * @pre ids.size() == out_routing.size() (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once; 0 times when `ids.empty()`)
     */
    void resolveBatchRouting(std::span<EntityId const> ids,
                             std::span<ResolvedEntityRouting> out_routing) const;

    /**
     * @brief Explicitly tombstone-inclusive zero-allocation historical audit lookup for @p id.
     *
     * Surfaces `bool is_alive` and sets `time_entity_frame` strictly on `EntityKind::TimeEntity` slots.
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::optional<HistoricalEntityRecord> getHistorical(EntityId id) const;

    /**
     * @brief Lookup the raw 12-byte `EntitySlot` for @p id in O(1) with zero `std::string` allocation.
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
     *        or `EntityId{0}` if unknown or owned by an implicit/detached container.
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
     * @note Thread-safe
     */
    [[nodiscard]] std::vector<EntityId> liveContainers(
            std::optional<DM_DataType> filter_type = std::nullopt) const;

    /**
     * @brief Return all live `TimeFrameEntity` clock IDs in registration order.
     * @note Thread-safe
     */
    [[nodiscard]] std::vector<EntityId> liveTimeFrames() const;

    // ======= Pure Ownership Transfer & Container Naming =======

    /**
     * @brief Transfer ownership of a discrete element @p id to @p new_owner_container_id
     *        (or detach to anonymous owner `DataKeyId{0}` when `new_owner_container_id == EntityId{0}`).
     *
     * Updates `owner_or_meta_idx` and `live_element_count` in O(1) with zero hash-table operations.
     * @note Thread-safe; no-op if @p id is unknown or is not a discrete element entity
     */
    void rebindOwner(EntityId id, EntityId new_owner_container_id);

    /**
     * @brief Batch-transfer ownership of discrete elements @p ids to @p new_owner_container_id
     *        (or detach when `new_owner_container_id == EntityId{0}`) under a SINGLE `m_mutex` lock.
     * @note Thread-safe (acquires `m_mutex` at most once; 0 times when `ids.empty()`)
     */
    void rebindOwners(std::span<EntityId const> ids, EntityId new_owner_container_id);

    /**
     * @brief Authoritatively rename, promote (`"" -> new_key`), or detach (`old_key -> ""`) a live
     *        `ContainerEntity` or `TimeFrameEntity` in O(1) with collision rejection.
     * @note Thread-safe (`catalogObservers()` fires after releasing `m_mutex`)
     */
    [[nodiscard]] bool renameContainer(EntityId container_id,
                                       std::string_view new_key,
                                       NotifyObservers notify = NotifyObservers::Yes);

    // ======= Tombstoning, Revisions, & Diagnostics =======

    /**
     * @brief Tombstone an EntityId as deleted (`isAlive(id) == false`) while preserving historical metadata.
     * @note Thread-safe; idempotent and no-op if @p id is unknown
     */
    void markDeleted(EntityId id, NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Tombstone a batch of EntityIds under a single `m_mutex` lock.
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
     * @brief Query `ContainerMeta::origin` for a container, clock, or owned element ID.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<ContainerOrigin> containerOrigin(EntityId id) const;

    /**
     * @brief Update `ContainerMeta::origin` for a live `ContainerEntity` or `TimeFrameEntity`.
     * @note Thread-safe (`catalogObservers()` fires outside `m_mutex` when `notify == NotifyObservers::Yes`)
     */
    void setContainerOrigin(EntityId container_id,
                            ContainerOrigin origin,
                            NotifyObservers notify = NotifyObservers::No);

    /**
     * @brief Single-lock fast path for `DataManager::writeData()` to resolve `request.time_key`,
     *        check whether `request.data_key` already maps to a live resident container, and—when
     *        fresh—atomically register (or promote) the `ContainerEntity` and batch-mint
     *        `out_element_ids.size()` contiguous discrete elements with zero hash-table inserts.
     */
    [[nodiscard]] FreshContainerBindResult tryRegisterFreshContainer(
            FreshContainerBindRequest const & request,
            DM_DataType data_type,
            std::uint32_t initial_version,
            EntityId detached_preview_id,
            bool has_discrete_elements,
            EntityKind element_kind,
            std::span<EntityId> out_element_ids,
            NotifyObservers notify = NotifyObservers::No);

    /**
     * @brief Atomically apply an in-place container revision to @p container_id under a single
     *        `m_mutex` lock: enforces `ContainerOrigin::ManualInMemory` protection unless
     *        @p allow_destructive_manual_overwrite is true, tombstones @p dropped_element_ids,
     *        rebinds/bumps surviving carried-forward element IDs, mints fresh IDs for `EntityId{0}`
     *        entries in @p in_out_element_ids, and increments @p container_id's `edit_version`.
     */
    [[nodiscard]] RevisionApplyResult applyContainerRevision(
            EntityId container_id,
            DM_DataType expected_data_type,
            EntityId new_clock_id,
            bool allow_destructive_manual_overwrite,
            bool has_discrete_elements,
            EntityKind element_kind,
            std::span<EntityId const> dropped_element_ids,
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
     * @brief Read live 1-based `EntitySlot::edit_version` values for @p ids into @p out_versions
     *        under a single `m_mutex` lock (`0` for unknown, tombstoned, or non-matching owner IDs).
     *
     * Unlike historical `editVersion(EntityId)`, tombstoned slots always write `0` so callers
     * tracking cached row entities detect deletions directly from the version snapshot. When
     * @p expected_owner_container_id is valid (non-zero), also requires each slot's live owner to
     * match @p expected_owner_container_id (writing `0` if an element was transferred to another
     * container or if @p expected_owner_container_id is no longer a live `ContainerEntity`).
     *
     * @pre `out_versions.size() == ids.size()` (enforcement: assert)
     * @note Thread-safe (acquires `m_mutex` at most once; `0` times when `ids.empty()`, `0` heap allocations)
     */
    void resolveBatchEditVersions(
            std::span<EntityId const> ids,
            std::span<std::uint32_t> out_versions,
            EntityId expected_owner_container_id = EntityId{0}) const;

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

    // ======= Provenance Arena & Root Anchors =======

    /**
     * @brief Commit an `OpNode` into the bipartite `(VersionedEntityId) <-> (OpNode)` provenance arena.
     *
     * Normalizes `version == 0` input/output handles to the current `edit_version` of live registered
     * slots, verifies strict acyclicity in `VersionedEntityId` space, computes a chained 64-bit
     * `merkle_hash`, and updates `ContainerMeta::head_op_id` and `ContainerMeta::merkle_hash` on each
     * target container. For unnamed detached preview slots (`containerName(id).empty()`), reuses the
     * slot's terminal `OpNodeId` in place so high-frequency preview updates allocate zero new nodes.
     *
     * @return Assigned 1-based `OpNodeId`, or `0` if `node.outputs` is empty, references an invalid
     *         target `EntityId{0}`, or would introduce a cycle in `VersionedEntityId` space.
     * @note Thread-safe (1 mutex acquisition)
     */
    Neuralyzer::Entity::Lineage::OpNodeId commitOpNode(Neuralyzer::Entity::Lineage::OpNode node);

    /**
     * @brief Lookup a committed `OpNode` by its 1-based `OpNodeId`.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<Neuralyzer::Entity::Lineage::OpNode> findOpNode(
            Neuralyzer::Entity::Lineage::OpNodeId op_id) const;

    /**
     * @brief Lookup the `OpNode` that produced @p target (`target.version == 0` queries current `editVersion`).
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<Neuralyzer::Entity::Lineage::OpNode> findProducerOp(
            VersionedEntityId target) const;

    /**
     * @brief Return committed `OpNode`s that consume the exact revision @p source (`source.version == 0`
     *        queries the current `editVersion` of a live registered entity) and still have at least one
     *        produced `OpOutputEdge::target` container alive at its recorded `edit_version`.
     *
     * Automatically excludes stale consumer operations whose input revision has been superseded on
     * @p source or whose produced outputs have all been tombstoned or mutated to newer revisions.
     * When @p operation_name is non-empty, restricts results to nodes whose leading
     * `StepRecipe::operation_name` equals @p operation_name.
     *
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::vector<Neuralyzer::Entity::Lineage::OpNode> findConsumerOps(
            VersionedEntityId source,
            std::string_view operation_name = {}) const;

    /**
     * @brief Return the number of committed `OpNode` entries in this session's provenance arena.
     * @note Thread-safe
     */
    [[nodiscard]] std::size_t opNodeCount() const;

    /**
     * @brief Return the 64-bit Merkle hash recorded for @p entity (`version == 0` queries current
     *        `editVersion`; falls back to deterministic baseline hash if unanchored).
     * @note Thread-safe
     */
    [[nodiscard]] std::uint64_t revisionMerkleHash(VersionedEntityId entity) const;

    /**
     * @brief Attach a disk-backed `FileOriginRecord` to a registered `ContainerEntity` or
     *        `TimeFrameEntity`, setting its origin to `ContainerOrigin::LoadedFromFile` and updating
     *        its root Merkle hash.
     * @note Thread-safe
     */
    void setFileOrigin(EntityId container_id, Neuralyzer::Entity::Lineage::FileOriginRecord origin);

    /**
     * @brief Query the `FileOriginRecord` attached to @p container_id, if any.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> fileOrigin(
            EntityId container_id) const;

    /**
     * @brief Remove any `FileOriginRecord` attached to @p container_id.
     * @note Thread-safe
     */
    void clearFileOrigin(EntityId container_id);

    /**
     * @brief Attach a deterministic `GeneratorRecipeRecord` to a registered `ContainerEntity` or
     *        `TimeFrameEntity`, setting its origin to `ContainerOrigin::Synthesized` and updating
     *        its root Merkle hash.
     * @note Thread-safe
     */
    void setGeneratorRecipe(EntityId container_id,
                            Neuralyzer::Entity::Lineage::GeneratorRecipeRecord recipe);

    /**
     * @brief Query the `GeneratorRecipeRecord` attached to @p container_id, if any.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<Neuralyzer::Entity::Lineage::GeneratorRecipeRecord> generatorRecipe(
            EntityId container_id) const;

    /**
     * @brief Remove any `GeneratorRecipeRecord` attached to @p container_id.
     * @note Thread-safe
     */
    void clearGeneratorRecipe(EntityId container_id);

    /**
     * @brief Multi-hop O(M) flat-index lineage traversal back to root anchor `(VersionedEntityId, flat_index)`
     *        pairs (`target_container.version == 0` queries current `editVersion`).
     * @note Thread-safe (1 mutex acquisition)
     */
    [[nodiscard]] std::vector<std::pair<VersionedEntityId, std::size_t>> resolveElementToRoots(
            VersionedEntityId target_container,
            std::size_t target_flat_index) const;

    /**
     * @brief Multi-hop O(M) backward temporal support dilation in physical `ClockTicks` across
     *        upstream `OpNode` stencils and heterogeneous `TimeFrame` clocks.
     *
     * @note Thread-safe; @p clock_lookup is invoked strictly after releasing `m_mutex` so callers
     *       may safely query session services that read `EntityRegistry`.
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::ClockTicksWindow resolveInfluenceWindow(
            VersionedEntityId target_container,
            Neuralyzer::Entity::Lineage::ClockTicksWindow query,
            std::function<std::shared_ptr<TimeFrame const>(EntityId)> const & clock_lookup) const;

    /**
     * @brief Export the session's bipartite provenance graph as a Mermaid `flowchart LR` diagram.
     * @note Thread-safe
     */
    [[nodiscard]] std::string exportProvenanceMermaid() const;

    /**
     * @brief Export the session's bipartite provenance graph as a Graphviz `digraph` DOT document.
     * @note Thread-safe
     */
    [[nodiscard]] std::string exportProvenanceDot() const;

    /**
     * @brief Export the session's provenance arena and root anchors as a canonical JSON document.
     * @note Thread-safe
     */
    [[nodiscard]] std::string exportProvenanceJson() const;

    /**
     * @brief Return the total number of EntityIds allocated in this session (live + tombstoned).
     * @note Thread-safe
     */
    [[nodiscard]] std::size_t slotCount() const;

    /**
     * @brief Return the number of allocated buckets in the sparse `TimeEntity` forward hash table
     *        (`0` when only discrete elements, containers, and clocks have been registered).
     * @note Thread-safe
     */
    [[nodiscard]] std::size_t timeEntityTableBucketCount() const;

    /**
     * @brief Return an estimate of dynamic heap memory (in bytes) owned by this EntityRegistry.
     * @note Thread-safe
     */
    [[nodiscard]] std::size_t memoryUsageBytes() const;

    /**
     * @brief Return the cumulative number of `m_mutex` lock acquisitions on this registry.
     */
    [[nodiscard]] std::uint64_t mutexLockCount() const noexcept {
        return m_mutex_lock_count.load(std::memory_order_relaxed);
    }

    /**
     * @brief Access the container/clock catalog observer channel.
     */
    [[nodiscard]] ObserverData & catalogObservers() noexcept { return m_catalog_observers; }
    [[nodiscard]] ObserverData const & catalogObservers() const noexcept { return m_catalog_observers; }

    /**
     * @brief Access the session-scoped `EntityGroupManager` owned by this `EntityRegistry`.
     *
     * Returned directly without acquiring `m_mutex` so `EntityGroupManager` observer callbacks
     * may query `EntityRegistry` without lock-inversion hazards; concurrent `const` reads across
     * detached replay workers are safe while group mutations remain main-thread synchronized.
     */
    [[nodiscard]] EntityGroupManager & groupManager() noexcept;
    [[nodiscard]] EntityGroupManager const & groupManager() const noexcept;

    /**
     * @brief Clear all registered entities, containers, interned keys, and session groups.
     * @note Thread-safe (`m_mutex` is released before clearing `groupManager()`)
     */
    void clear();

    /**
     * @brief Return a weak lifetime token for stack-allocated `EntityRegistry` instances
     *        not managed by `std::shared_ptr<EntityRegistry>` (used in standalone unit tests).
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

    struct TimeEntityForwardBucket {
        std::int64_t frame_value{0};
        std::uint32_t clock_meta_idx{0};
        std::uint32_t slot_idx{0};///< `0` = empty, `kTombstoneSlot` = tombstoned
    };

    struct TimeEntitySlotBucket {
        std::uint32_t slot_idx{0};///< `0` = empty (append-only until `clear()`)
        std::uint32_t pad{0};
        std::int64_t frame_value{0};
    };

    static constexpr std::uint32_t kEmptySlot = 0U;
    static constexpr std::uint32_t kTombstoneSlot = 0xFFFFFFFFU;

    [[nodiscard]] static std::size_t hashTimeEntityForward(
            std::uint32_t clock_meta_idx,
            TimeFrameIndex frame_index) noexcept;
    [[nodiscard]] static std::size_t hashSlotIndex(std::uint32_t slot_idx) noexcept;

    void resetUnlocked();
    void recordLockAcquiredUnlocked() const noexcept {
        m_mutex_lock_count.fetch_add(1U, std::memory_order_relaxed);
    }
    [[nodiscard]] DataKeyId internKeyUnlocked(std::string_view key);
    [[nodiscard]] std::optional<DataKeyId> findKeyIdUnlocked(std::string_view key) const;
    [[nodiscard]] std::uint32_t ensureOrGetOwnerMetaForKeyUnlocked(DataKeyId key_id, bool is_clock);
    [[nodiscard]] std::uint32_t resolveOwnerMetaForContainerUnlocked(
            EntityId owner_container_id,
            EntityKind required_container_kind) const noexcept;

    [[nodiscard]] EntityId mintElementIdForMetaUnlocked(std::uint32_t meta_idx, EntityKind kind);
    void mintElementIdsForMetaUnlocked(std::uint32_t meta_idx,
                                       EntityKind kind,
                                       std::span<EntityId> out_ids);
    void ensureContainerElementIdsForMetaUnlocked(std::uint32_t meta_idx,
                                                  EntityKind kind,
                                                  std::span<EntityId> in_out_ids);

    [[nodiscard]] EntityId ensureTimeEntityForMetaUnlocked(std::uint32_t clock_meta_idx,
                                                           TimeFrameIndex frame_index);
    void ensureSequentialTimeEntitiesForMetaUnlocked(std::uint32_t clock_meta_idx,
                                                     TimeFrameIndex start_frame,
                                                     std::span<EntityId> out_ids);
    [[nodiscard]] EntityId findTimeEntityUnlocked(std::uint32_t clock_meta_idx,
                                                  TimeFrameIndex frame_index) const noexcept;
    void insertTimeEntityForwardUnlocked(std::uint32_t clock_meta_idx,
                                         TimeFrameIndex frame_index,
                                         std::uint32_t slot_idx);
    void eraseTimeEntityForwardUnlocked(std::uint32_t clock_meta_idx,
                                        TimeFrameIndex frame_index,
                                        std::uint32_t expected_slot_idx) noexcept;
    void rehashTimeForwardIfNeededUnlocked(std::size_t additional_live = 1U);
    void rebuildTimeForwardTableUnlocked(std::size_t new_bucket_count);

    void recordTimeSlotFrameUnlocked(std::uint32_t slot_idx, TimeFrameIndex frame_index);
    [[nodiscard]] std::optional<TimeFrameIndex> findTimeSlotFrameUnlocked(
            std::uint32_t slot_idx) const noexcept;
    void reserveTimeSlotFramesUnlocked(std::size_t additional_entries);

    [[nodiscard]] EntityId registerContainerOrClockUnlocked(std::string_view key,
                                                            EntityKind container_kind,
                                                            DM_DataType data_type,
                                                            EntityId clock_entity_id,
                                                            ContainerOrigin origin,
                                                            std::uint32_t initial_version,
                                                            bool & out_catalog_changed);
    [[nodiscard]] bool markDeletedSingleUnlocked(EntityId id);
    void recordKeyHistoryUnlocked(DataKeyId key_id, EntityId container_id, bool is_clock);
    void rebindElementOwnerUnlocked(EntityId id, std::uint32_t new_meta_idx) noexcept;
    void syncAnchorOriginsUnlocked(EntityId container_id, ContainerOrigin new_origin);
    [[nodiscard]] VersionedEntityId normalizeVersionedIdUnlocked(
            VersionedEntityId vid) const noexcept;
    [[nodiscard]] std::uint64_t lookupOrComputeRevisionMerkleUnlocked(
            VersionedEntityId vid) const noexcept;
    [[nodiscard]] bool wouldCreateProvenanceCycleUnlocked(
            std::span<Neuralyzer::Entity::Lineage::OpInputEdge const> inputs,
            std::span<Neuralyzer::Entity::Lineage::OpOutputEdge const> outputs) const;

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

    /// Sparse power-of-2 open-addressed `(clock_meta_idx, frame_value) -> slot_idx` table strictly for `TimeEntity`.
    std::vector<TimeEntityForwardBucket> m_time_forward_buckets;
    std::size_t m_time_forward_live_count{0};
    std::size_t m_time_forward_tombstone_count{0};

    /// Sparse power-of-2 open-addressed `slot_idx -> frame_value` table strictly for `TimeEntity` (live + tombstoned).
    std::vector<TimeEntitySlotBucket> m_time_slot_buckets;
    std::size_t m_time_slot_count{0};

    /// Bipartite provenance `OpNode` arena (`m_op_nodes[0]` is reserved null sentinel for `OpNodeId == 0`).
    std::vector<Neuralyzer::Entity::Lineage::OpNode> m_op_nodes;
    std::unordered_map<VersionedEntityId, Neuralyzer::Entity::Lineage::OpNodeId>
            m_producer_by_versioned_target;
    std::unordered_map<VersionedEntityId, std::vector<Neuralyzer::Entity::Lineage::OpNodeId>>
            m_consumers_by_versioned_source;
    std::unordered_map<VersionedEntityId, std::uint64_t> m_merkle_by_versioned_entity;
    std::unordered_map<EntityId, Neuralyzer::Entity::Lineage::FileOriginRecord> m_file_origins;
    std::unordered_map<EntityId, Neuralyzer::Entity::Lineage::GeneratorRecipeRecord>
            m_generator_recipes;

    /// Observer channel for container/clock catalog changes (invoked strictly outside `m_mutex`).
    ObserverData m_catalog_observers{"EntityRegistryCatalog"};

    /// Session-scoped entity group and condition-factor manager (owned by this registry).
    std::unique_ptr<EntityGroupManager> m_group_manager;

    /// Lazily allocated lifetime token for stack-allocated `EntityRegistry` instances in unit tests.
    std::shared_ptr<EntityRegistry *> m_stack_token;
};

/**
 * @brief Scoped live handle to an `EntityRegistry` acquired safely from a `ContainerIdentity`.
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

/**
 * @file OwningDigitalEventStorage.hpp
 * @brief Owning digital event storage backend.
 */

#ifndef OWNING_DIGITAL_EVENT_STORAGE_HPP
#define OWNING_DIGITAL_EVENT_STORAGE_HPP

#include "DigitalEventStorageBase.hpp"
#include "DigitalEventStorageCache.hpp"

#include "Entity/EntityTypes.hpp"
#include "Entity/LazyEntityIdIndex.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

// =============================================================================
// Owning Storage (SoA Layout)
// =============================================================================

/**
 * @brief Owning digital event storage using Structure of Arrays layout.
 *
 * Stores event data in parallel vectors for cache-friendly access:
 * - _events[i]     - TimeFrameIndex for event i (sorted)
 * - _entity_ids[i] - EntityId for event i
 *
 * Maintains acceleration structures:
 * - Events are always sorted by time
 * - O(log n) lookup by time using binary search
 * - O(1)  lookup by EntityId using hash map
 */
class OwningDigitalEventStorage : public DigitalEventStorageBase<OwningDigitalEventStorage> {
public:
    OwningDigitalEventStorage() = default;

    /**
     * @brief Construct from existing event vector (will sort).
     */
    explicit OwningDigitalEventStorage(std::vector<TimeFrameIndex> events);

    /**
     * @brief Construct from existing event and entity ID vectors.
     * @note Both vectors must be the same size.
     */
    OwningDigitalEventStorage(std::vector<TimeFrameIndex> events, std::vector<EntityId> entity_ids);

    // ========== Modification ==========

    /**
     * @brief Add an event at the specified time.
     *
     * If an event already exists at this exact time, it is not added (returns false).
     *
     * @param time The event time.
     * @param entity_id The EntityId for this event.
     * @return true if added, false if duplicate time.
     */
    bool addEvent(TimeFrameIndex time, EntityId entity_id);

    /**
     * @brief Remove an event at the specified time.
     * @return true if removed, false if not found.
     */
    bool removeEvent(TimeFrameIndex time);

    /**
     * @brief Remove an event by EntityId.
     * @return true if removed, false if not found.
     */
    bool removeByEntityId(EntityId id);

    /**
     * @brief Remove multiple events matching @p ids in a single O(n) compaction pass.
     *
     * Sentinel `EntityId{0}` entries are never removed.
     *
     * @param ids Set of non-zero EntityIds to remove.
     * @return Number of events actually removed.
     */
    size_t removeByEntityIds(std::unordered_set<EntityId> const & ids);

    /**
     * @brief Remove events at strictly ascending storage indices in a single zero-allocation O(n) pass.
     *
     * @pre @p sorted_indices must be strictly ascending and every element `< size()`.
     * @param sorted_indices Strictly ascending 0-based indices to erase.
     * @return Number of events removed (`sorted_indices.size()`).
     */
    size_t removeBySortedIndices(std::span<size_t const> sorted_indices);

    /**
     * @brief Clear all events.
     */
    void clear();

    /**
     * @brief Reserve capacity for expected number of events.
     */
    void reserve(size_t capacity);

    /**
     * @brief Set all entity IDs (must match event count).
     */
    void setEntityIds(std::vector<EntityId> ids);

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const { return _events.size(); }

    [[nodiscard]] TimeFrameIndex getEventImpl(size_t idx) const { return _events[idx]; }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const {
        return idx < _entity_ids.size() ? _entity_ids[idx] : EntityId{0};
    }

    [[nodiscard]] std::optional<size_t> findByTimeImpl(TimeFrameIndex time) const;

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const;

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const;

    [[nodiscard]] static DigitalEventTimeDomain getTimeDomainImpl() {
        return DigitalEventTimeDomain::TimeFrameIndex;
    }

    [[nodiscard]] static DigitalEventStorageType getStorageTypeImpl() {
        return DigitalEventStorageType::Owning;
    }

    /**
     * @brief Get cache with pointers to contiguous data.
     *
     * OwningDigitalEventStorage stores data contiguously in SoA layout,
     * so it always returns a valid cache for fast-path iteration.
     */
    [[nodiscard]] DigitalEventStorageCache tryGetCacheImpl() const {
        return DigitalEventStorageCache{
                .time_domain = DigitalEventTimeDomain::TimeFrameIndex,
                .events_ptr = _events.data(),
                .relative_events_ptr = nullptr,
                .entity_ids_ptr = _entity_ids.data(),
                .cache_size = _events.size(),
                .is_contiguous = true};// is_contiguous
    }

    // ========== Direct Array Access ==========

    [[nodiscard]] std::vector<TimeFrameIndex> const & events() const { return _events; }
    [[nodiscard]] std::vector<EntityId> const & entityIds() const { return _entity_ids; }

    [[nodiscard]] std::span<TimeFrameIndex const> eventsSpan() const { return _events; }
    [[nodiscard]] std::span<EntityId const> entityIdsSpan() const { return _entity_ids; }

    [[nodiscard]] LazyEntityIdIndex const & entityIndex() const noexcept { return _entity_index; }

private:
    void _sortEvents();

    void _sortEventsWithEntityIds();

    std::vector<TimeFrameIndex> _events;
    std::vector<EntityId> _entity_ids;
    LazyEntityIdIndex _entity_index;
};

#endif// OWNING_DIGITAL_EVENT_STORAGE_HPP

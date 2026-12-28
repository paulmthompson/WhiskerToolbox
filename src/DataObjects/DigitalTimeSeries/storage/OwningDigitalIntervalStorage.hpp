/**
 * @file OwningDigitalIntervalStorage.hpp
 * @brief Owning Structure-of-Arrays digital interval storage backend with LazyEntityIdIndex acceleration
 *
 * Maintains sorted parallel arrays of `TimeFrameInterval` bounds and `EntityId` handles with
 * $O(\log N)$ binary-search interval queries, lazy `prefix_max_end` overlap pruning for
 * non-disjoint layouts, and 3-tier `LazyEntityIdIndex` reverse `EntityId` lookups.
 *
 * @note Owns contiguous in-memory interval and `EntityId` buffers; Copy-on-Write view slicing,
 *       lazy range evaluation, and `EntityRegistry` lifecycle registration belong to sibling
 *       storage backends and `DigitalIntervalSeries`.
 */
#ifndef OWNING_DIGITAL_INTERVAL_STORAGE_HPP
#define OWNING_DIGITAL_INTERVAL_STORAGE_HPP

#include "DigitalIntervalStorageBase.hpp"
#include "DigitalIntervalStorageCache.hpp"

#include "Entity/EntityTypes.hpp"
#include "Entity/LazyEntityIdIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <atomic>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

// =============================================================================
// Owning Storage (SoA Layout)
// =============================================================================

/**
 * @brief Owning digital interval storage using Structure of Arrays layout
 * 
 * Stores interval data in parallel vectors for cache-friendly access:
 * - _intervals[i] - Interval for entry i (sorted by start time)
 * - _entity_ids[i] - EntityId for entry i
 * 
 * Maintains acceleration structures:
 * - Intervals are always sorted by start time
 * - O(log n) lookup by start time using binary search
 * - O(1) lookup by EntityId using hash map
 */
class OwningDigitalIntervalStorage : public DigitalIntervalStorageBase<OwningDigitalIntervalStorage> {
public:
    OwningDigitalIntervalStorage() = default;

    /**
     * @brief Construct from existing interval vector (will sort)
     */
    explicit OwningDigitalIntervalStorage(std::vector<TimeFrameInterval> intervals);

    /**
     * @brief Construct from existing interval and entity ID vectors
     * @note Both vectors must be the same size
     */
    OwningDigitalIntervalStorage(std::vector<TimeFrameInterval> intervals, std::vector<EntityId> entity_ids);

    // ========== Modification ==========

    /**
     * @brief Add an interval in canonical `(start, end)` sorted order.
     *
     * If an interval with the same start and end already exists, it is not added (`returns false`).
     *
     * @param interval The interval to add
     * @param entity_id The EntityId for this interval
     * @param out_inserted_index Optional output receiving the 0-based flat index where @p interval was inserted
     * @return true if added, false if duplicate
     */
    bool addInterval(
            TimeFrameInterval const & interval,
            EntityId entity_id,
            std::size_t * out_inserted_index = nullptr);

    /**
     * @brief Remove an interval by exact match
     * @return true if removed, false if not found
     */
    bool removeInterval(TimeFrameInterval const & interval);

    /**
     * @brief Remove an interval by EntityId
     * @return true if removed, false if not found
     */
    bool removeByEntityId(EntityId id);

    /**
     * @brief Remove multiple intervals matching @p ids in a single O(n) compaction pass.
     *
     * Sentinel `EntityId{0}` entries are never removed.
     *
     * @param ids Set of non-zero EntityIds to remove.
     * @return Number of intervals actually removed.
     */
    size_t removeByEntityIds(std::unordered_set<EntityId> const & ids);

    /**
     * @brief Remove intervals at strictly ascending storage indices in a single zero-allocation O(n) pass.
     *
     * @pre @p sorted_indices must be strictly ascending and every element `< size()`.
     * @param sorted_indices Strictly ascending 0-based indices to erase.
     * @return Number of intervals removed (`sorted_indices.size()`).
     */
    size_t removeBySortedIndices(std::span<size_t const> sorted_indices);

    /**
     * @brief Clear all intervals
     */
    void clear();

    /**
     * @brief Reserve capacity for expected number of intervals
     */
    void reserve(size_t capacity);

    /**
     * @brief Set all entity IDs (must match interval count)
     */
    void setEntityIds(std::vector<EntityId> ids);

    /**
     * @brief Set entity ID at a specific index
     */
    void setEntityId(size_t idx, EntityId id);

    /**
     * @brief Set interval at a specific index (does not re-sort)
     */
    void setInterval(size_t idx, TimeFrameInterval interval);

    /**
     * @brief Remove interval at a specific index
     */
    void removeAt(size_t idx);

    /**
     * @brief Sort intervals and entity IDs together
     */
    void sort();

    /**
     * @brief Set whether intervals are assumed disjoint for range-query fast paths.
     *
     * When `true` (default), @ref getOverlappingRangeImpl() uses O(log n) binary search,
     * which requires intervals to be sorted by start and pairwise non-overlapping.
     * When `false`, falls back to an O(n) linear scan that is correct for overlapping
     * intervals. Set via @ref DigitalIntervalSeries::_syncStorageDisjointHint() from
     * `IntervalLayout`.
     *
     * @see assumeDisjointIntervals()
     * @see getOverlappingRangeImpl()
     * @see ViewDigitalIntervalStorage::filterByOverlappingRange()
     * @see LazyDigitalIntervalStorage::getOverlappingRangeImpl()
     */
    void setAssumeDisjointIntervals(bool assume_disjoint) { _assume_disjoint_intervals = assume_disjoint; }

    /**
     * @brief Whether intervals are assumed disjoint for range-query fast paths.
     * @see setAssumeDisjointIntervals()
     */
    [[nodiscard]] bool assumeDisjointIntervals() const { return _assume_disjoint_intervals; }

    /**
     * @brief Whether stored intervals are verified strictly pairwise disjoint (`prev.end < next.start`).
     */
    [[nodiscard]] bool isKnownPairwiseDisjoint() const noexcept { return _known_pairwise_disjoint; }

    /**
     * @brief Check whether any stored interval completely contains @p target (`existing.start <= target.start && existing.end >= target.end`).
     *
     * Runs in O(log n) when @ref isKnownPairwiseDisjoint() is true.
     */
    [[nodiscard]] bool containsInterval(TimeFrameInterval const & target) const;

    /**
     * @brief Return candidate index range `[first, last)` for intervals overlapping or contiguous with @p target.
     *
     * When @ref isKnownPairwiseDisjoint() is true, returns the exact merge range in O(log n);
     * otherwise returns `{0, size()}` as a safe superset.
     */
    [[nodiscard]] std::pair<size_t, size_t> getDisjointMergeCandidateRange(TimeFrameInterval const & target) const;

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const { return _intervals.size(); }

    [[nodiscard]] TimeFrameInterval const & getIntervalImpl(size_t idx) const { return _intervals[idx]; }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const {
        return idx < _entity_ids.size() ? _entity_ids[idx] : EntityId{0};
    }

    [[nodiscard]] std::optional<size_t> findByIntervalImpl(TimeFrameInterval const & interval) const;

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const;

    [[nodiscard]] bool hasIntervalAtTimeImpl(TimeFrameIndex time) const;

    /**
     * @brief Get index range of intervals overlapping [start, end].
     *
     * **Disjoint fast path** (`assumeDisjointIntervals() && isKnownPairwiseDisjoint()`):
     * O(log n) binary search on sorted starts and ends with zero extra memory.
     *
     * **Overlapping path**: O(log n) `upper_bound` on `start <= end` + O(log n) `lower_bound`
     * on lazy thread-safe `_prefix_max_end` (`prefix_max_end[i] = max_{j <= i} end_j`), followed
     * by a bounded backward trim to locate the exact `[first_overlapping, last_overlapping + 1)`
     * bounds without touching `[0, first_overlapping)` or `[hi, size())`.
     *
     * @see setAssumeDisjointIntervals()
     * @see ViewDigitalIntervalStorage::getOverlappingRangeImpl()
     * @see LazyDigitalIntervalStorage::getOverlappingRangeImpl()
     */
    [[nodiscard]] std::pair<size_t, size_t> getOverlappingRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const;

    [[nodiscard]] std::pair<size_t, size_t> getContainedRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const;

    [[nodiscard]] static DigitalIntervalStorageType getStorageTypeImpl() {
        return DigitalIntervalStorageType::Owning;
    }

    /**
     * @brief Get cache with pointers to contiguous data
     * 
     * OwningDigitalIntervalStorage stores data contiguously in SoA layout,
     * so it always returns a valid cache for fast-path iteration.
     */
    [[nodiscard]] DigitalIntervalStorageCache tryGetCacheImpl() const {
        return DigitalIntervalStorageCache{
                .intervals_ptr = _intervals.data(),
                .entity_ids_ptr = _entity_ids.data(),
                .cache_size = _intervals.size(),
                .is_contiguous = true// is_contiguous
        };
    }

    // ========== Direct Array Access ==========

    [[nodiscard]] std::vector<TimeFrameInterval> const & intervals() const { return _intervals; }
    [[nodiscard]] std::vector<EntityId> const & entityIds() const { return _entity_ids; }

    [[nodiscard]] std::span<TimeFrameInterval const> intervalsSpan() const { return _intervals; }
    [[nodiscard]] std::span<EntityId const> entityIdsSpan() const { return _entity_ids; }

    [[nodiscard]] LazyEntityIdIndex const & entityIndex() const noexcept { return _entity_index; }

    [[nodiscard]] bool isPrefixMaxEndReady() const noexcept {
        return _prefix_max_end.ready.load(std::memory_order_acquire);
    }

    /**
     * @brief Return the maximum `end` `TimeFrameIndex` across all stored intervals in $O(1)$
     *        (using `_intervals.back().end` when disjoint or `_prefix_max_end` when overlapping).
     */
    [[nodiscard]] std::optional<TimeFrameIndex> maxEnd() const;

private:
    struct LazyPrefixMaxEndCache {
        LazyPrefixMaxEndCache() noexcept = default;
        ~LazyPrefixMaxEndCache() = default;

        // CoW copy resets the lazy cache without reading `other.values`, keeping concurrent
        // `const` queries + CoW detach cloning lock-free and data-race-free.
        LazyPrefixMaxEndCache(LazyPrefixMaxEndCache const &) noexcept {}

        LazyPrefixMaxEndCache & operator=(LazyPrefixMaxEndCache const & other) noexcept {
            if (this != &other) {
                invalidate();
                values.clear();
            }
            return *this;
        }

        LazyPrefixMaxEndCache(LazyPrefixMaxEndCache && other) noexcept
            : ready(other.ready.load(std::memory_order_relaxed)),
              values(std::move(other.values)) {
            other.resetEmpty();
        }

        LazyPrefixMaxEndCache & operator=(LazyPrefixMaxEndCache && other) noexcept {
            if (this != &other) {
                ready.store(other.ready.load(std::memory_order_relaxed), std::memory_order_relaxed);
                values = std::move(other.values);
                other.resetEmpty();
            }
            return *this;
        }

        void invalidate() noexcept {
            ready.store(false, std::memory_order_relaxed);
        }

        void resetEmpty() noexcept {
            ready.store(false, std::memory_order_relaxed);
            values.clear();
        }

        [[nodiscard]] std::span<TimeFrameIndex const> ensureBuilt(
                std::span<TimeFrameInterval const> intervals) const;

        mutable std::atomic<bool> ready{false};
        mutable std::mutex build_mutex{};
        mutable std::vector<TimeFrameIndex> values{};
    };

    void _sortIntervals();

    void _sortIntervalsWithEntityIds();

    void _recomputeKnownPairwiseDisjoint() noexcept;

    std::vector<TimeFrameInterval> _intervals;
    std::vector<EntityId> _entity_ids;
    LazyEntityIdIndex _entity_index;
    LazyPrefixMaxEndCache _prefix_max_end;
    bool _assume_disjoint_intervals{true};
    bool _known_pairwise_disjoint{true};
};


#endif// OWNING_DIGITAL_INTERVAL_STORAGE_HPP
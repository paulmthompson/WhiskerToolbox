/**
 * @file RaggedStorage.hpp
 * @brief SoA owning, view, and lazy storage backends for RaggedTimeSeries.
 */

#ifndef RAGGED_STORAGE_HPP
#define RAGGED_STORAGE_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/LazyEntityIdIndex.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

template<typename TData>
class OwningRaggedStorage;
template<typename TData>
class ViewRaggedStorage;

/**
 * @brief Storage type enumeration for runtime type identification
 */
enum class RaggedStorageType {
    Owning,///< Owns the data in SoA layout
    View,  ///< References another storage via indices
    Lazy   ///< Lazy-evaluated transform (future support)
};

/**
 * @brief Sorted flat time-range entry mapping a TimeFrameIndex to its [start, end) slice.
 */
using RaggedTimeRangeEntry = std::pair<TimeFrameIndex, std::pair<size_t, size_t>>;

// =============================================================================
// Cache Optimization Structure
// =============================================================================

/**
 * @brief Cache structure for fast-path access to contiguous storage
 * 
 * When storage is contiguous (OwningRaggedStorage), iterators can use
 * cached pointers for zero-overhead access. For non-contiguous storage
 * (ViewRaggedStorage, LazyRaggedStorage), the cache is invalid and
 * iterators fall back to virtual dispatch.
 * 
 * This optimization mirrors the pattern used in AnalogTimeSeries where
 * contiguous storage gets pointer caching for fast iteration.
 * 
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 */
template<typename TData>
struct RaggedStorageCache {
    TimeFrameIndex const * times_ptr = nullptr;
    TData const * data_ptr = nullptr;
    EntityId const * entity_ids_ptr = nullptr;
    size_t cache_size = 0;
    bool is_contiguous = false;///< True if storage is contiguous (owning)

    /**
     * @brief Check if the cache is valid for fast-path access
     * 
     * A valid cache indicates that the underlying storage is contiguous
     * and pointer arithmetic can be used for iteration. Note that an
     * empty owning storage still has a valid cache (is_contiguous=true),
     * it just has cache_size=0.
     * 
     * @return true if storage is contiguous (can use direct pointer access)
     * @return false if storage is non-contiguous (must use virtual dispatch)
     */
    [[nodiscard]] constexpr bool isValid() const noexcept {
        return is_contiguous;
    }

    // Convenience accessors for cached data (only valid if isValid() && idx < cache_size)

    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const noexcept {
        return times_ptr[idx];
    }

    [[nodiscard]] TData const & getData(size_t idx) const noexcept {
        return data_ptr[idx];
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const noexcept {
        return entity_ids_ptr[idx];
    }
};

// =============================================================================
// CRTP Base Class
// =============================================================================

/**
 * @brief CRTP base class for ragged storage implementations
 * 
 * Uses Curiously Recurring Template Pattern to eliminate virtual function overhead
 * while maintaining a polymorphic interface. Derived classes implement the actual
 * storage strategy (owning SoA or view/filter).
 * 
 * The SoA (Structure of Arrays) layout stores parallel vectors:
 * - TimeFrameIndex times[]
 * - TData data[]
 * - EntityId entity_ids[]
 * 
 * This provides:
 * - O(1) EntityId lookup via hash map
 * - Cache-friendly sequential iteration
 * - Efficient view creation without data copying
 * 
 * @tparam Derived The concrete storage implementation type
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 */
template<typename Derived, typename TData>
class RaggedStorageBase {
public:
    // ========== Size & Bounds ==========

    /**
     * @brief Get total number of entries across all times
     */
    [[nodiscard]] size_t size() const {
        return static_cast<Derived const *>(this)->sizeImpl();
    }

    /**
     * @brief Check if storage is empty
     */
    [[nodiscard]] bool empty() const {
        return size() == 0;
    }

    // ========== Element Access ==========

    /**
     * @brief Get the TimeFrameIndex at a flat index
     * @param idx Flat index in [0, size())
     */
    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const {
        return static_cast<Derived const *>(this)->getTimeImpl(idx);
    }

    /**
     * @brief Get const reference to data at a flat index
     * @param idx Flat index in [0, size())
     */
    [[nodiscard]] TData const & getData(size_t idx) const {
        return static_cast<Derived const *>(this)->getDataImpl(idx);
    }

    /**
     * @brief Get the EntityId at a flat index
     * @param idx Flat index in [0, size())
     */
    [[nodiscard]] EntityId getEntityId(size_t idx) const {
        return static_cast<Derived const *>(this)->getEntityIdImpl(idx);
    }

    // ========== EntityId Lookup ==========

    /**
     * @brief Find flat index by EntityId
     * @param id The EntityId to find
     * @return Flat index if found, std::nullopt otherwise
     * @note O(1) for OwningRaggedStorage, O(1) for ViewRaggedStorage
     */
    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const {
        return static_cast<Derived const *>(this)->findByEntityIdImpl(id);
    }

    // ========== Time-based Access ==========

    /**
     * @brief Get range of flat indices for a specific time
     * @param time The TimeFrameIndex to query
     * @return Pair of (start_idx, end_idx) where end is exclusive, or (0,0) if not found
     */
    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return static_cast<Derived const *>(this)->getTimeRangeImpl(time);
    }

    /**
     * @brief Get number of distinct times with data
     */
    [[nodiscard]] size_t getTimeCount() const {
        return static_cast<Derived const *>(this)->getTimeCountImpl();
    }

    /**
     * @brief Get the 1-based monotonic generation stamp for @p time (`0` when @p time has no entries).
     */
    [[nodiscard]] std::uint32_t versionAtTime(TimeFrameIndex time) const {
        return static_cast<Derived const *>(this)->versionAtTimeImpl(time);
    }

    // ========== Storage Type ==========

    /**
     * @brief Get the storage type identifier
     */
    [[nodiscard]] RaggedStorageType getStorageType() const {
        return static_cast<Derived const *>(this)->getStorageTypeImpl();
    }

    /**
     * @brief Check if this is a view (doesn't own data)
     */
    [[nodiscard]] bool isView() const {
        return getStorageType() == RaggedStorageType::View;
    }

    // ========== Cache Optimization ==========

    /**
     * @brief Try to get cached pointers for fast-path access
     * 
     * Returns a cache structure with direct pointers to contiguous data.
     * If the storage is non-contiguous (e.g., ViewRaggedStorage), returns
     * an invalid cache and callers must use the virtual dispatch path.
     * 
     * @return RaggedStorageCache<TData> with valid pointers if contiguous, invalid otherwise
     */
    [[nodiscard]] RaggedStorageCache<TData> tryGetCache() const {
        return static_cast<Derived const *>(this)->tryGetCacheImpl();
    }

protected:
    ~RaggedStorageBase() = default;

private:
    RaggedStorageBase() = default;
    friend Derived;
};

// =============================================================================
// Owning Storage (SoA Layout)
// =============================================================================

/**
 * @brief Owning ragged storage using Structure of Arrays layout
 * 
 * Stores data in parallel vectors for cache-friendly access:
 * - _times[i] - TimeFrameIndex for entry i
 * - _data[i] - TData for entry i
 * - _entity_ids[i] - EntityId for entry i
 * 
 * Maintains acceleration structures:
 * - _entity_index: Three-tier O(1) EntityId lookup (Tier 0 unbound, Tier 1 contiguous base, Tier 2 lazy flat hash)
 * - _time_ranges: O(log T) flat sorted time-range lookup
 * 
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 */
template<typename TData>
class OwningRaggedStorage : public RaggedStorageBase<OwningRaggedStorage<TData>, TData> {
public:
    OwningRaggedStorage() = default;

    // ========== Modification ==========

    /**
     * @brief Append a new entry
     *
     * Tail append at a new time is O(1). Revisiting an existing time inserts at
     * the end of that time's contiguous block (O(n) shift when interleaved).
     *
     * @param time The TimeFrameIndex for this entry
     * @param data The data to store (will be moved)
     * @param entity_id The EntityId for this entry
     */
    void append(TimeFrameIndex time, TData && data, EntityId entity_id) {
        _insertEntry(time, std::move(data), entity_id);
    }

    /**
     * @brief Append a new entry (copy version)
     */
    void append(TimeFrameIndex time, TData const & data, EntityId entity_id) {
        TData copy = data;
        _insertEntry(time, std::move(copy), entity_id);
    }

    /**
     * @brief Reserve capacity for expected number of entries
     */
    void reserve(size_t capacity) {
        _times.reserve(capacity);
        _data.reserve(capacity);
        _entity_ids.reserve(capacity);
        _time_ranges.reserve(capacity);
        _time_range_versions.reserve(capacity);
    }

    /**
     * @brief Clear all data (advances `_frame_generation` when non-empty so subsequent re-insertions never collide with prior cached frame stamps).
     */
    void clear() {
        if (!_times.empty()) {
            (void) _nextFrameGeneration();
        }
        _times.clear();
        _data.clear();
        _entity_ids.clear();
        _entity_index.resetEmpty();
        _time_ranges.clear();
        _time_range_versions.clear();
    }

    /**
     * @brief Remove entry by EntityId
     * @param entity_id The EntityId to remove
     * @return true if found and removed, false otherwise
     * 
     * @note O(n) due to vector erasure; updates LazyEntityIdIndex in O(1) and _time_ranges incrementally in O(T).
     */
    bool removeByEntityId(EntityId entity_id) {
        assert(_time_ranges.size() == _time_range_versions.size());
        auto const idx_opt = _entity_index.find(entity_id, _entity_ids);
        if (!idx_opt.has_value()) {
            return false;
        }

        size_t const idx = *idx_opt;
        assert(idx < _times.size() && _entity_ids[idx] == entity_id);
        TimeFrameIndex const time = _times[idx];

        auto const range_it = _lowerBoundTimeRange(time);
        assert(range_it != _time_ranges.end() && range_it->first == time);
        _assertValidRange(time, range_it->second);
        assert(idx >= range_it->second.first && idx < range_it->second.second);
        auto const range_offset = range_it - _time_ranges.begin();

        auto const erase_pos = static_cast<std::ptrdiff_t>(idx);
        _times.erase(_times.begin() + erase_pos);
        _data.erase(_data.begin() + erase_pos);
        _entity_ids.erase(_entity_ids.begin() + erase_pos);

        _entity_index.onEraseAt(idx, _entity_ids);

        std::uint32_t const next_gen = _nextFrameGeneration();
        if (range_it->second.second - range_it->second.first == 1U) {
            _time_ranges.erase(range_it);
            _time_range_versions.erase(_time_range_versions.begin() + range_offset);
        } else {
            --range_it->second.second;
            _time_range_versions[static_cast<std::size_t>(range_offset)] = next_gen;
        }
        for (auto & [entry_time, range]: _time_ranges) {
            (void) entry_time;
            if (range.first > idx) {
                --range.first;
                --range.second;
            }
        }
        assert(_time_ranges.size() == _time_range_versions.size());

        return true;
    }

    /**
     * @brief Remove multiple entries by EntityId in a single O(n + k) pass
     * @param entity_ids Set of EntityIds to remove
     * @return Number of entries actually removed
     *
     * @note O(n + k) compared to O(n * k) for repeated removeByEntityId calls.
     * @perf_role RaggedTimeSeries::bulk_remove
     * @perf_time N
     * @perf_alloc linear_transfers
     */
    size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) {
        assert(_time_ranges.size() == _time_range_versions.size());
        if (entity_ids.empty()) {
            return 0;
        }

        size_t const n = _times.size();
        size_t write = 0;
        for (size_t read = 0; read < n; ++read) {
            if (entity_ids.count(_entity_ids[read]) == 0) {
                if (write != read) {
                    _times[write] = _times[read];
                    _data[write] = std::move(_data[read]);
                    _entity_ids[write] = _entity_ids[read];
                }
                ++write;
            }
        }

        size_t const removed = n - write;
        if (removed == 0) {
            return 0;
        }

        auto const erase_from = static_cast<std::ptrdiff_t>(write);
        _times.erase(_times.begin() + erase_from, _times.end());
        _data.erase(_data.begin() + erase_from, _data.end());
        _entity_ids.erase(_entity_ids.begin() + erase_from, _entity_ids.end());
        _updateTimeRangesAndVersionsAfterCompaction(_nextFrameGeneration());
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        return removed;
    }

    /**
     * @brief Remove all entries at a specific time
     * @param time The TimeFrameIndex to remove all entries for
     * @return Number of entries removed
     * 
     * @note Erases the contiguous frame slice once and updates _time_ranges in O(T) and LazyEntityIdIndex in O(1).
     */
    size_t removeAtTime(TimeFrameIndex time) {
        assert(_time_ranges.size() == _time_range_versions.size());
        auto const it = _lowerBoundTimeRange(time);
        if (it == _time_ranges.end() || it->first != time) {
            return 0;
        }

        _assertValidRange(time, it->second);
        auto const [start, end] = it->second;
        size_t const count = end - start;
        auto const range_offset = it - _time_ranges.begin();

        // Erase the range from all vectors
        _times.erase(_times.begin() + static_cast<std::ptrdiff_t>(start),
                     _times.begin() + static_cast<std::ptrdiff_t>(end));
        _data.erase(_data.begin() + static_cast<std::ptrdiff_t>(start),
                    _data.begin() + static_cast<std::ptrdiff_t>(end));
        _entity_ids.erase(_entity_ids.begin() + static_cast<std::ptrdiff_t>(start),
                          _entity_ids.begin() + static_cast<std::ptrdiff_t>(end));

        (void) _nextFrameGeneration();
        _time_ranges.erase(it);
        _time_range_versions.erase(_time_range_versions.begin() + range_offset);
        for (auto & [entry_time, range]: _time_ranges) {
            (void) entry_time;
            if (range.first >= end) {
                range.first -= count;
                range.second -= count;
            }
        }
        _entity_index.onEraseRange(start, count, _entity_ids);
        assert(_time_ranges.size() == _time_range_versions.size());

        return count;
    }

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const { return _times.size(); }

    [[nodiscard]] TimeFrameIndex getTimeImpl(size_t idx) const { return _times[idx]; }

    [[nodiscard]] TData const & getDataImpl(size_t idx) const { return _data[idx]; }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const { return _entity_ids[idx]; }

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const {
        auto const idx = _entity_index.find(id, _entity_ids);
        assert(!idx.has_value() || (*idx < _times.size() && _entity_ids[*idx] == id));
        return idx;
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex time) const {
        auto const it = _lowerBoundTimeRange(time);
        if (it == _time_ranges.end() || it->first != time) {
            return {0, 0};
        }
        _assertValidRange(time, it->second);
        return it->second;
    }

    [[nodiscard]] size_t getTimeCountImpl() const { return _time_ranges.size(); }

    [[nodiscard]] std::uint32_t versionAtTimeImpl(TimeFrameIndex time) const noexcept {
        assert(_time_ranges.size() == _time_range_versions.size());
        auto const it = _lowerBoundTimeRange(time);
        if (it == _time_ranges.end() || it->first != time) {
            return 0U;
        }
        auto const offset = static_cast<std::size_t>(it - _time_ranges.begin());
        assert(_time_range_versions[offset] > 0U);
        return _time_range_versions[offset];
    }

    /**
     * @brief Advance the per-frame generation stamp for @p time when an element at @p time is mutated in place.
     * @return `true` if @p time exists and was stamped; `false` if @p time has no entries.
     */
    bool bumpVersionAtTime(TimeFrameIndex time) noexcept {
        assert(_time_ranges.size() == _time_range_versions.size());
        auto const it = _lowerBoundTimeRange(time);
        if (it == _time_ranges.end() || it->first != time) {
            return false;
        }
        auto const offset = static_cast<std::size_t>(it - _time_ranges.begin());
        _time_range_versions[offset] = _nextFrameGeneration();
        return true;
    }

    /**
     * @brief Advance the per-frame generation stamp across all non-empty frames (e.g., global geometry scale or bulk ID reassignment).
     */
    void bumpAllTimeVersions() noexcept {
        assert(_time_ranges.size() == _time_range_versions.size());
        if (_time_range_versions.empty()) {
            return;
        }
        std::ranges::fill(_time_range_versions, _nextFrameGeneration());
    }

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const { return RaggedStorageType::Owning; }

    /**
     * @brief Get cache with pointers to contiguous data
     * 
     * OwningRaggedStorage stores data contiguously in SoA layout,
     * so it always returns a valid cache for fast-path iteration.
     */
    [[nodiscard]] RaggedStorageCache<TData> tryGetCacheImpl() const {
        return RaggedStorageCache<TData>{
                _times.data(),
                _data.data(),
                _entity_ids.data(),
                _times.size(),
                true// is_contiguous - owning storage is always contiguous
        };
    }

    // ========== Direct Array Access (for views and iteration) ==========

    [[nodiscard]] std::vector<TimeFrameIndex> const & times() const { return _times; }
    [[nodiscard]] std::vector<TData> const & data() const { return _data; }
    [[nodiscard]] std::vector<EntityId> const & entityIds() const { return _entity_ids; }

    [[nodiscard]] std::span<TimeFrameIndex const> timesSpan() const { return _times; }
    [[nodiscard]] std::span<TData const> dataSpan() const { return _data; }
    [[nodiscard]] std::span<EntityId const> entityIdsSpan() const { return _entity_ids; }

    /**
     * @brief Get mutable reference to data (use with caution)
     * 
     * Modifications through this reference do not update acceleration structures.
     * Only use for in-place modifications that don't change EntityId or time.
     */
    [[nodiscard]] TData & getMutableData(size_t idx) { return _data[idx]; }

    /**
     * @brief Replace all EntityIds in place and rebuild only the EntityId lookup index.
     *
     * Leaves _times, _data, and _time_ranges completely untouched (zero payload copies,
     * zero _time_ranges rebuild). Relies on the OwningRaggedStorage invariant that each
     * distinct TimeFrameIndex occupies a single contiguous block in _times.
     *
     * @tparam IdGenerator Callable taking (size_t index, TimeFrameIndex time, int local_index) -> EntityId
     * @param gen Generator invoked once per entry in storage order
     */
    template<typename IdGenerator>
    void rebuildEntityIdsInPlace(IdGenerator && gen) {
        assert(_times.size() == _entity_ids.size());

        int local_index = 0;
        for (size_t i = 0; i < _times.size(); ++i) {
            TimeFrameIndex const time = _times[i];
            if (i > 0 && time == _times[i - 1]) {
                ++local_index;
            } else {
                local_index = 0;
            }
            _entity_ids[i] = gen(i, time, local_index);
        }
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        bumpAllTimeVersions();
    }

    /**
     * @brief Populate `_entity_ids` in a single batch callback and refresh `LazyEntityIdIndex` metadata once.
     *
     * @tparam BatchPopulator Callable taking `(std::span<TimeFrameIndex const> times, std::span<EntityId> out_ids)`
     */
    template<typename BatchPopulator>
    void rebuildEntityIdsBatch(BatchPopulator && populate_batch) {
        assert(_times.size() == _entity_ids.size());
        populate_batch(std::span<TimeFrameIndex const>{_times}, std::span<EntityId>{_entity_ids});
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        bumpAllTimeVersions();
    }

    /**
     * @brief Conditionally populate `_entity_ids` in place; only refreshes `LazyEntityIdIndex` metadata when @p populate_batch returns true.
     */
    template<typename ConditionalBatchPopulator>
    [[nodiscard]] bool tryRebuildEntityIdsBatch(ConditionalBatchPopulator && populate_batch) {
        assert(_times.size() == _entity_ids.size());
        if (!populate_batch(std::span<TimeFrameIndex const>{_times},
                            std::span<EntityId>{_entity_ids})) {
            return false;
        }
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        bumpAllTimeVersions();
        return true;
    }

    void setEntityIdsInPlace(std::span<EntityId const> new_ids) {
        assert(new_ids.size() == _entity_ids.size());
        std::ranges::copy(new_ids, _entity_ids.begin());
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        bumpAllTimeVersions();
    }

    /**
     * @brief Reset all EntityIds to EntityId(0) in place without copying data or rebuilding _time_ranges.
     */
    void clearEntityIdsInPlace() {
        std::ranges::fill(_entity_ids, EntityId(0));
        _entity_index.resetEmpty();
        bumpAllTimeVersions();
    }

    // ========== EntityId Index Diagnostics ==========

    [[nodiscard]] EntityIdIndexTier entityIndexTier() const noexcept {
        return _entity_index.tier();
    }

    [[nodiscard]] std::optional<EntityId> contiguousBaseEntityId() const noexcept {
        return _entity_index.contiguousBaseId();
    }

    [[nodiscard]] bool isEntityIndexFlatTableReady() const noexcept {
        return _entity_index.isFlatTableReady();
    }

    /**
     * @brief Get the sorted flat time ranges span for iteration
     */
    [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const {
        return _time_ranges;
    }

private:
    void _assertValidRange([[maybe_unused]] TimeFrameIndex time,
                           [[maybe_unused]] std::pair<size_t, size_t> range) const {
        assert(range.first < range.second);
        assert(range.second <= _times.size());
        assert(_times[range.first] == time);
        assert(_times[range.second - 1] == time);
    }

    [[nodiscard]] auto _lowerBoundTimeRange(TimeFrameIndex time) const {
        return std::lower_bound(
                _time_ranges.begin(),
                _time_ranges.end(),
                time,
                [](RaggedTimeRangeEntry const & entry, TimeFrameIndex t) { return entry.first < t; });
    }

    [[nodiscard]] auto _lowerBoundTimeRange(TimeFrameIndex time) {
        return std::lower_bound(
                _time_ranges.begin(),
                _time_ranges.end(),
                time,
                [](RaggedTimeRangeEntry const & entry, TimeFrameIndex t) { return entry.first < t; });
    }

    [[nodiscard]] std::uint32_t _nextFrameGeneration() noexcept {
        ++_frame_generation;
        if (_frame_generation == 0U) {
            _frame_generation = 1U;
        }
        return _frame_generation;
    }

    /**
     * @brief Insert one entry, preserving one contiguous block per time.
     */
    void _insertEntry(TimeFrameIndex time, TData && data, EntityId entity_id) {
        assert(_time_ranges.size() == _time_range_versions.size());
        // Fast path 1: strictly monotonic new timestamp (O(1) amortized, zero binary search)
        if (_time_ranges.empty() || time > _time_ranges.back().first) {
            size_t const insert_idx = _times.size();
            _times.push_back(time);
            _data.push_back(std::move(data));
            _entity_ids.push_back(entity_id);
            _entity_index.onAppendBack(entity_id, _entity_ids.size());
            _time_ranges.emplace_back(time, std::pair<size_t, size_t>{insert_idx, insert_idx + 1});
            _time_range_versions.push_back(_nextFrameGeneration());
            assert(_times[insert_idx] == time);
            assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
            assert(_time_ranges.size() == _time_range_versions.size());
            return;
        }

        // Fast path 2: same timestamp as the last entry when its block ends at _times.size()
        if (time == _time_ranges.back().first && _time_ranges.back().second.second == _times.size()) {
            size_t const insert_idx = _times.size();
            _times.push_back(time);
            _data.push_back(std::move(data));
            _entity_ids.push_back(entity_id);
            _entity_index.onAppendBack(entity_id, _entity_ids.size());
            _time_ranges.back().second.second = insert_idx + 1;
            _time_range_versions.back() = _nextFrameGeneration();
            assert(_times[insert_idx] == time);
            assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
            assert(_time_ranges.size() == _time_range_versions.size());
            return;
        }

        // General path: out-of-order new timestamp or revisiting an earlier timestamp
        auto const it = _lowerBoundTimeRange(time);
        auto const range_pos = it - _time_ranges.begin();
        if (it == _time_ranges.end() || it->first != time) {
            size_t const insert_idx = _times.size();
            _times.push_back(time);
            _data.push_back(std::move(data));
            _entity_ids.push_back(entity_id);
            _entity_index.onAppendBack(entity_id, _entity_ids.size());
            _time_ranges.emplace(it, time, std::pair<size_t, size_t>{insert_idx, insert_idx + 1});
            _time_range_versions.insert(_time_range_versions.begin() + range_pos,
                                        _nextFrameGeneration());
            assert(_times[insert_idx] == time);
        } else {
            _assertValidRange(time, it->second);
            size_t const insert_idx = it->second.second;
            if (insert_idx == _times.size()) {
                _times.push_back(time);
                _data.push_back(std::move(data));
                _entity_ids.push_back(entity_id);
                _entity_index.onAppendBack(entity_id, _entity_ids.size());
                it->second.second = insert_idx + 1;
                _time_range_versions[static_cast<std::size_t>(range_pos)] = _nextFrameGeneration();
                assert(_times[insert_idx] == time);
            } else {
                auto const times_it = _times.begin() + static_cast<std::ptrdiff_t>(insert_idx);
                _times.insert(times_it, time);
                auto const data_it = _data.begin() + static_cast<std::ptrdiff_t>(insert_idx);
                _data.insert(data_it, std::move(data));
                auto const entity_it = _entity_ids.begin() + static_cast<std::ptrdiff_t>(insert_idx);
                _entity_ids.insert(entity_it, entity_id);

                _entity_index.onInsertAt(insert_idx, entity_id, _entity_ids.size());
                _time_range_versions[static_cast<std::size_t>(range_pos)] = _nextFrameGeneration();

                for (auto & [unused_time, range]: _time_ranges) {
                    (void) unused_time;
                    if (range.first >= insert_idx) {
                        ++range.first;
                    }
                    if (range.second >= insert_idx) {
                        ++range.second;
                    }
                }
                assert(insert_idx > 0 && _times[insert_idx - 1] == time);
                assert(_times[insert_idx] == time);
            }
        }
        assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
        assert(_time_ranges.size() == _time_range_versions.size());
    }

    /**
     * @brief Zero-allocation post-compaction update of `_time_ranges` and `_time_range_versions`.
     *
     * Preserves existing generation stamps on untouched surviving frames, assigns @p mutated_gen
     * to frames that lost a subset of their elements, and removes emptied frames.
     */
    void _updateTimeRangesAndVersionsAfterCompaction(std::uint32_t mutated_gen) noexcept {
        assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
        assert(_time_ranges.size() == _time_range_versions.size());

        if (_times.empty()) {
            _time_ranges.clear();
            _time_range_versions.clear();
            return;
        }

        // Step A: stash each frame's pre-compaction element count in `range.first` and mark `range.second = 0` ("unvisited")
        for (auto & [entry_time, range]: _time_ranges) {
            (void) entry_time;
            range = {range.second - range.first, 0U};
        }

        // Step B: walk contiguous surviving frame blocks in `_times`
        std::size_t cursor = 0U;
        std::size_t i = 0U;
        while (i < _times.size()) {
            TimeFrameIndex const time = _times[i];
            std::size_t const new_start = i;
            ++i;
            while (i < _times.size() && _times[i] == time) {
                ++i;
            }
            std::size_t const new_end = i;
            std::size_t const new_count = new_end - new_start;

            while (cursor < _time_ranges.size() && _time_ranges[cursor].first < time) {
                ++cursor;
            }
            std::size_t k = cursor;
            if (k >= _time_ranges.size() || _time_ranges[k].first != time) {
                auto const it = _lowerBoundTimeRange(time);
                assert(it != _time_ranges.end() && it->first == time);
                k = static_cast<std::size_t>(it - _time_ranges.begin());
            } else {
                ++cursor;
            }

            std::size_t const old_count = _time_ranges[k].second.first;
            if (new_count != old_count) {
                _time_range_versions[k] = mutated_gen;
            }
            _time_ranges[k].second = {new_start, new_end};
        }

        // Step C: compact away frames whose `range.second` remained 0 (emptied frames)
        std::size_t write = 0U;
        for (std::size_t read = 0U; read < _time_ranges.size(); ++read) {
            if (_time_ranges[read].second.second > 0U) {
                if (write != read) {
                    _time_ranges[write] = _time_ranges[read];
                    _time_range_versions[write] = _time_range_versions[read];
                }
                ++write;
            }
        }
        auto const erase_from = static_cast<std::ptrdiff_t>(write);
        _time_ranges.erase(_time_ranges.begin() + erase_from, _time_ranges.end());
        _time_range_versions.erase(_time_range_versions.begin() + erase_from,
                                   _time_range_versions.end());
        assert(_time_ranges.size() == _time_range_versions.size());
    }

    std::vector<TimeFrameIndex> _times;
    std::vector<TData> _data;
    std::vector<EntityId> _entity_ids;
    LazyEntityIdIndex _entity_index;
    std::vector<RaggedTimeRangeEntry> _time_ranges;
    std::vector<std::uint32_t> _time_range_versions;
    std::uint32_t _frame_generation{0U};
};

// =============================================================================
// Lazy Storage (View-based Computation on Demand)
// =============================================================================

/**
 * @brief Lazy ragged storage that computes values on-demand from a view
 * 
 * Stores a computation pipeline as a random-access view that transforms data
 * on-demand. Enables efficient composition of transforms without materializing
 * intermediate results. Works with any random-access range that yields tuples
 * of (TimeFrameIndex, EntityId, TData).
 * 
 * Performance characteristics:
 * - Zero memory overhead for intermediate results
 * - Each access computes the value (no caching)
 * - Not contiguous in memory (cache always invalid)
 * - Ideal for sequential iteration (e.g., saving transformed results)
 * - Call materialize() before random access-heavy operations
 * 
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 * @tparam ViewType Type of the random-access range view
 * 
 * @example Transform pipeline applied lazily:
 * @code
 * auto transformed_view = mask_data.flattened_data()
 *     | std::views::transform([](auto tuple) {
 *         auto [time, eid, mask] = tuple;
 *         return std::make_tuple(time, eid, dilate(mask.get()));
 *     });
 * auto lazy_masks = MaskData::createFromView(transformed_view);
 * @endcode
 */
template<typename TData, typename ViewType>
class LazyRaggedStorage : public RaggedStorageBase<LazyRaggedStorage<TData, ViewType>, TData> {
public:
    /**
     * @brief Construct lazy storage from a random-access view
     * 
     * The view must yield elements that can be accessed as tuples of
     * (TimeFrameIndex, EntityId, TData) or (TimeFrameIndex, EntityId, TData const&).
     * 
     * @param view Random-access range view (must support operator[] and size())
     * @param num_elements Number of elements in the view
     * 
     * @throws static_assert if view is not random-access
     */
    explicit LazyRaggedStorage(ViewType view, size_t num_elements)
        : _view(std::move(view)),
          _num_elements(num_elements) {
        static_assert(std::ranges::random_access_range<ViewType>,
                      "LazyRaggedStorage requires random access range");
        _buildLocalIndices();
    }

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const { return _num_elements; }

    [[nodiscard]] TimeFrameIndex getTimeImpl(size_t idx) const {
        auto element = _view[idx];
        return std::get<0>(element);
    }

    [[nodiscard]] TData const & getDataImpl(size_t idx) const {
        auto element = _view[idx];
        // Handle both std::cref<TData> and TData directly
        if constexpr (requires { std::get<2>(element).get(); }) {
            // std::reference_wrapper case
            _cached_data = std::get<2>(element).get();
        } else {
            // Direct TData case
            _cached_data = std::get<2>(element);
        }
        return _cached_data;
    }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const {
        auto element = _view[idx];
        return std::get<1>(element);
    }

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const {
        if (id == EntityId(0)) {
            return std::nullopt;
        }
        auto it = _entity_to_index.find(id);
        return it != _entity_to_index.end() ? std::optional{it->second} : std::nullopt;
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex time) const {
        auto it = _time_ranges.find(time);
        return it != _time_ranges.end() ? it->second : std::pair<size_t, size_t>{0, 0};
    }

    [[nodiscard]] size_t getTimeCountImpl() const { return _time_ranges.size(); }

    [[nodiscard]] std::uint32_t versionAtTimeImpl(TimeFrameIndex time) const {
        return _time_ranges.contains(time) ? 1U : 0U;
    }

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const { return RaggedStorageType::Lazy; }

    /**
     * @brief Lazy storage is never contiguous in memory
     * 
     * Returns an invalid cache, forcing callers to use virtual dispatch.
     * This is correct since lazy storage computes values on-demand.
     */
    [[nodiscard]] RaggedStorageCache<TData> tryGetCacheImpl() const {
        return RaggedStorageCache<TData>{};// Invalid cache
    }

    /**
     * @brief Get reference to underlying view (for advanced use)
     */
    [[nodiscard]] ViewType const & getView() const {
        return _view;
    }

private:
    /**
     * @brief Build local EntityId and time range indices on construction
     * 
     * We need to iterate through the view once to build acceleration structures.
     * This allows O(1) EntityId lookup and O(log n) time range lookup.
     */
    void _buildLocalIndices() {
        _entity_to_index.clear();
        _time_ranges.clear();

        bool entity_map_reserved = false;
        for (size_t i = 0; i < _num_elements; ++i) {
            auto element = _view[i];
            TimeFrameIndex const time = std::get<0>(element);
            EntityId const eid = std::get<1>(element);

            if (eid != EntityId(0)) {
                if (!entity_map_reserved) {
                    _entity_to_index.reserve(_num_elements);
                    entity_map_reserved = true;
                }
                _entity_to_index[eid] = i;
            }

            auto it = _time_ranges.find(time);
            if (it == _time_ranges.end()) {
                _time_ranges[time] = {i, i + 1};
            } else {
                // Extend the end (assumes elements are time-ordered)
                it->second.second = i + 1;
            }
        }
    }

    ViewType _view;
    size_t _num_elements;

    // Acceleration structures built on construction
    std::unordered_map<EntityId, size_t> _entity_to_index;
    std::map<TimeFrameIndex, std::pair<size_t, size_t>> _time_ranges;

    // Mutable cache for getDataImpl (required for returning const ref)
    mutable TData _cached_data;
};

// =============================================================================
// View Storage (References Source via Indices)
// =============================================================================

/**
 * @brief View-based ragged storage that references another storage
 * 
 * Holds a shared_ptr to a source OwningRaggedStorage and a vector of indices
 * into that source. This enables:
 * - Zero-copy filtered views (e.g., by EntityId set, time range)
 * - 83% memory savings vs full copy (just indices + local EntityId map)
 * - Automatic invalidation when source is destroyed
 * 
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 */
template<typename TData>
class ViewRaggedStorage : public RaggedStorageBase<ViewRaggedStorage<TData>, TData> {
public:
    /**
     * @brief Construct a view referencing source storage
     * 
     * @param source Shared pointer to source storage (must remain valid)
     */
    explicit ViewRaggedStorage(std::shared_ptr<OwningRaggedStorage<TData> const> source)
        : _source(std::move(source)) {}

    /**
     * @brief Set the indices this view includes
     * 
     * The indices refer to positions in the source storage.
     * Call this after construction to define what the view shows.
     * 
     * @param indices Vector of source indices (will be moved)
     */
    void setIndices(std::vector<size_t> indices) {
        _indices = std::move(indices);
        _rebuildLocalEntityIndex();
    }

    /**
     * @brief Create view of all entries (useful as starting point for chained operations)
     */
    void setAllIndices() {
        _indices.resize(_source->size());
        for (size_t i = 0; i < _source->size(); ++i) {
            _indices[i] = i;
        }
        _rebuildLocalEntityIndex();
    }

    /**
     * @brief Filter by EntityId set
     * 
     * Creates indices for all entries whose EntityId is in the set.
     * 
     * @param entity_ids Set of EntityIds to include
     */
    template<typename EntityIdContainer>
    void filterByEntityIds(EntityIdContainer const & entity_ids) {
        _indices.clear();
        _indices.reserve(entity_ids.size());// Approximate

        for (EntityId const & eid: entity_ids) {
            if (auto idx = _source->findByEntityId(eid)) {
                _indices.push_back(*idx);
            }
        }

        // Sort for cache-friendly access
        std::ranges::sort(_indices);
        _rebuildLocalEntityIndex();
    }

    /**
     * @brief Filter by time range [start, end] inclusive
     * 
     * @param start Start TimeFrameIndex (inclusive)
     * @param end End TimeFrameIndex (inclusive)
     */
    void filterByTimeRange(TimeFrameIndex start, TimeFrameIndex end) {
        _indices.clear();

        // Use time_ranges from source for efficiency
        for (auto const & [time, range]: _source->timeRanges()) {
            if (time >= start && time <= end) {
                for (size_t i = range.first; i < range.second; ++i) {
                    _indices.push_back(i);
                }
            }
        }

        _rebuildLocalEntityIndex();
    }

    /**
     * @brief Get the source storage
     */
    [[nodiscard]] std::shared_ptr<OwningRaggedStorage<TData> const> source() const {
        return _source;
    }

    /**
     * @brief Get the indices vector
     */
    [[nodiscard]] std::vector<size_t> const & indices() const {
        return _indices;
    }

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const { return _indices.size(); }

    [[nodiscard]] TimeFrameIndex getTimeImpl(size_t idx) const {
        return _source->getTime(_indices[idx]);
    }

    [[nodiscard]] TData const & getDataImpl(size_t idx) const {
        return _source->getData(_indices[idx]);
    }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const {
        return _source->getEntityId(_indices[idx]);
    }

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const {
        if (id == EntityId(0)) {
            return std::nullopt;
        }
        auto it = _local_entity_to_index.find(id);
        return it != _local_entity_to_index.end() ? std::optional{it->second} : std::nullopt;
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex time) const {
        auto it = _local_time_ranges.find(time);
        return it != _local_time_ranges.end() ? it->second : std::pair<size_t, size_t>{0, 0};
    }

    [[nodiscard]] size_t getTimeCountImpl() const { return _local_time_ranges.size(); }

    [[nodiscard]] std::uint32_t versionAtTimeImpl(TimeFrameIndex time) const {
        if (!_local_time_ranges.contains(time)) {
            return 0U;
        }
        return _source ? _source->versionAtTime(time) : 1U;
    }

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const { return RaggedStorageType::View; }

    /**
     * @brief Return cache if view is contiguous, otherwise invalid cache
     * 
     * ViewRaggedStorage can provide a valid cache when the indices form
     * a contiguous range (e.g., all elements, or a consecutive subset).
     * This enables zero-overhead iteration for common view patterns.
     * 
     * Contiguous cases:
     * - All indices: _indices == [0, 1, 2, ..., n-1]
     * - Consecutive range: _indices == [k, k+1, ..., m]
     * 
     * Non-contiguous cases (must use virtual dispatch):
     * - Filtered by entity IDs (sparse)
     * - Non-consecutive time ranges
     */
    [[nodiscard]] RaggedStorageCache<TData> tryGetCacheImpl() const {
        // Empty view is trivially contiguous
        if (_indices.empty()) {
            return RaggedStorageCache<TData>{nullptr, nullptr, nullptr, 0, true};
        }

        // Check if indices form a contiguous range [start, start+1, ..., start+n-1]
        size_t const start_idx = _indices[0];
        bool is_contiguous = true;

        for (size_t i = 1; i < _indices.size(); ++i) {
            if (_indices[i] != start_idx + i) {
                is_contiguous = false;
                break;
            }
        }

        if (is_contiguous) {
            // Return cache pointing to the contiguous range in source
            auto const & src_times = _source->times();
            auto const & src_data = _source->data();
            auto const & src_entity_ids = _source->entityIds();

            return RaggedStorageCache<TData>{
                    src_times.data() + start_idx,
                    src_data.data() + start_idx,
                    src_entity_ids.data() + start_idx,
                    _indices.size(),
                    true// is_contiguous
            };
        }

        // Non-contiguous - return invalid cache
        return RaggedStorageCache<TData>{};
    }

private:
    void _rebuildLocalEntityIndex() {
        _local_entity_to_index.clear();
        _local_time_ranges.clear();

        bool entity_map_reserved = false;
        for (size_t i = 0; i < _indices.size(); ++i) {
            size_t const src_idx = _indices[i];
            EntityId const eid = _source->getEntityId(src_idx);
            if (eid != EntityId(0)) {
                if (!entity_map_reserved) {
                    _local_entity_to_index.reserve(_indices.size());
                    entity_map_reserved = true;
                }
                _local_entity_to_index[eid] = i;
            }

            TimeFrameIndex const time = _source->getTime(src_idx);
            auto it = _local_time_ranges.find(time);
            if (it == _local_time_ranges.end()) {
                _local_time_ranges[time] = {i, i + 1};
            } else {
                it->second.second = i + 1;
            }
        }
    }

    std::shared_ptr<OwningRaggedStorage<TData> const> _source;
    std::vector<size_t> _indices;
    std::unordered_map<EntityId, size_t> _local_entity_to_index;
    std::map<TimeFrameIndex, std::pair<size_t, size_t>> _local_time_ranges;
};

// =============================================================================
// Storage Variant (Type-Erased Wrapper)
// =============================================================================

/**
 * @brief Type-erased storage wrapper using std::variant
 * 
 * Provides a unified interface for both owning and view storage.
 * Uses std::visit for dispatch, which the compiler can optimize well
 * when all types are known at compile time.
 * 
 * Performance characteristics (vs virtual dispatch):
 * - 2× faster for lightweight data (Point2D)
 * - ~1.05× faster for heavy data (Mask2D)
 * - 1.47× faster for EntityId lookups
 * 
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 */
template<typename TData>
class RaggedStorageVariant {
public:
    using OwningType = OwningRaggedStorage<TData>;
    using ViewType = ViewRaggedStorage<TData>;
    using VariantType = std::variant<OwningType, ViewType>;

    /**
     * @brief Default construct with empty owning storage
     */
    RaggedStorageVariant()
        : _storage(OwningType{}) {}

    /**
     * @brief Construct from owning storage (move)
     */
    explicit RaggedStorageVariant(OwningType storage)
        : _storage(std::move(storage)) {}

    /**
     * @brief Construct from view storage (move)
     */
    explicit RaggedStorageVariant(ViewType storage)
        : _storage(std::move(storage)) {}

    // ========== Unified Interface ==========

    [[nodiscard]] size_t size() const {
        return std::visit([](auto const & s) { return s.size(); }, _storage);
    }

    [[nodiscard]] bool empty() const {
        return std::visit([](auto const & s) { return s.empty(); }, _storage);
    }

    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const {
        return std::visit([idx](auto const & s) { return s.getTime(idx); }, _storage);
    }

    [[nodiscard]] TData const & getData(size_t idx) const {
        return std::visit([idx](auto const & s) -> TData const & {
            return s.getData(idx);
        },
                          _storage);
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const {
        return std::visit([idx](auto const & s) { return s.getEntityId(idx); }, _storage);
    }

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const {
        return std::visit([id](auto const & s) { return s.findByEntityId(id); }, _storage);
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return std::visit([time](auto const & s) { return s.getTimeRange(time); }, _storage);
    }

    [[nodiscard]] size_t getTimeCount() const {
        return std::visit([](auto const & s) { return s.getTimeCount(); }, _storage);
    }

    [[nodiscard]] std::uint32_t versionAtTime(TimeFrameIndex time) const {
        return std::visit([time](auto const & s) { return s.versionAtTime(time); }, _storage);
    }

    [[nodiscard]] RaggedStorageType getStorageType() const {
        return std::visit([](auto const & s) { return s.getStorageType(); }, _storage);
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == RaggedStorageType::View;
    }

    // ========== Type-Specific Access ==========

    /**
     * @brief Check if storage is owning type
     */
    [[nodiscard]] bool isOwning() const {
        return std::holds_alternative<OwningType>(_storage);
    }

    /**
     * @brief Get owning storage if present
     * @return Pointer to owning storage, or nullptr if view
     */
    [[nodiscard]] OwningType * getOwning() {
        return std::get_if<OwningType>(&_storage);
    }

    [[nodiscard]] OwningType const * getOwning() const {
        return std::get_if<OwningType>(&_storage);
    }

    /**
     * @brief Get view storage if present
     * @return Pointer to view storage, or nullptr if owning
     */
    [[nodiscard]] ViewType * getView() {
        return std::get_if<ViewType>(&_storage);
    }

    [[nodiscard]] ViewType const * getView() const {
        return std::get_if<ViewType>(&_storage);
    }

    /**
     * @brief Access the underlying variant for advanced use
     */
    [[nodiscard]] VariantType & variant() { return _storage; }
    [[nodiscard]] VariantType const & variant() const { return _storage; }

    /**
     * @brief Apply a visitor to the storage
     */
    template<typename Visitor>
    decltype(auto) visit(Visitor && visitor) {
        return std::visit(std::forward<Visitor>(visitor), _storage);
    }

    template<typename Visitor>
    decltype(auto) visit(Visitor && visitor) const {
        return std::visit(std::forward<Visitor>(visitor), _storage);
    }

private:
    VariantType _storage;
};

// =============================================================================
// Type-Erased Storage Wrapper (Virtual Dispatch)
// =============================================================================

/**
 * @brief Type-erased storage wrapper using virtual dispatch
 * 
 * This wrapper provides a uniform interface for any storage backend while
 * hiding the concrete storage type. Unlike RaggedStorageVariant (which uses
 * std::variant and requires a closed set of types), this wrapper can hold
 * any storage type including future lazy transform storage that has unbounded
 * template parameters.
 * 
 * The trade-off is virtual dispatch overhead per access. However, the
 * tryGetCache() optimization allows iterators to bypass virtual dispatch
 * when storage is contiguous (OwningRaggedStorage), achieving zero-overhead
 * iteration for the common case.
 * 
 * Design rationale (from AnalogTimeSeries::DataStorageWrapper):
 * - Lazy transforms like `LazyViewStorage<ViewType>` cannot be stored in
 *   std::variant because ViewType is unbounded
 * - Type erasure allows open extension without modifying the wrapper
 * - Cache optimization mitigates virtual dispatch overhead for hot paths
 * 
 * @tparam TData The data type stored (e.g., Mask2D, Line2D, Point2D<float>)
 */
template<typename TData>
class RaggedStorageWrapper {
public:
    /**
     * @brief Construct wrapper from any storage implementation
     * 
     * The storage is moved into a heap-allocated wrapper that provides
     * virtual dispatch to the actual storage methods.
     * 
     * @tparam StorageImpl Concrete storage type (must satisfy storage interface)
     * @param storage Storage implementation (will be moved)
     */
    template<typename StorageImpl>
    explicit RaggedStorageWrapper(StorageImpl storage)
        : _impl(std::make_unique<StorageModel<StorageImpl>>(std::move(storage))) {}

    // Default constructor creates empty owning storage
    RaggedStorageWrapper()
        : _impl(std::make_unique<StorageModel<OwningRaggedStorage<TData>>>(
                  OwningRaggedStorage<TData>{})) {}

    // Move-only semantics (unique_ptr member)
    RaggedStorageWrapper(RaggedStorageWrapper &&) noexcept = default;
    RaggedStorageWrapper & operator=(RaggedStorageWrapper &&) noexcept = default;
    RaggedStorageWrapper(RaggedStorageWrapper const &) = delete;
    RaggedStorageWrapper & operator=(RaggedStorageWrapper const &) = delete;

    // ========== Unified Interface (Virtual Dispatch) ==========

    [[nodiscard]] size_t size() const {
        return _impl->size();
    }

    [[nodiscard]] bool empty() const {
        return _impl->size() == 0;
    }

    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const {
        return _impl->getTime(idx);
    }

    [[nodiscard]] TData const & getData(size_t idx) const {
        return _impl->getData(idx);
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const {
        return _impl->getEntityId(idx);
    }

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const {
        return _impl->findByEntityId(id);
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return _impl->getTimeRange(time);
    }

    [[nodiscard]] size_t getTimeCount() const {
        return _impl->getTimeCount();
    }

    [[nodiscard]] std::uint32_t versionAtTime(TimeFrameIndex time) const {
        return _impl->versionAtTime(time);
    }

    [[nodiscard]] RaggedStorageType getStorageType() const {
        return _impl->getStorageType();
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == RaggedStorageType::View;
    }

    // ========== Cache Optimization ==========

    /**
     * @brief Try to get cached pointers for fast-path iteration
     * 
     * If the underlying storage is contiguous, returns a valid cache
     * with direct pointers for zero-overhead iteration. Otherwise,
     * returns an invalid cache and callers must use virtual dispatch.
     * 
     * @return RaggedStorageCache<TData> Valid if contiguous, invalid otherwise
     */
    [[nodiscard]] RaggedStorageCache<TData> tryGetCache() const {
        return _impl->tryGetCache();
    }

    // ========== Mutation Operations ==========

    /**
     * @brief Append a new entry (move version)
     * 
     * Only valid for owning storage. Throws if storage is a view.
     * 
     * @param time The TimeFrameIndex for this entry
     * @param data The data to store (will be moved)
     * @param entity_id The EntityId for this entry
     * @throws std::runtime_error if storage is not owning
     */
    void append(TimeFrameIndex time, TData && data, EntityId entity_id) {
        _impl->append(time, std::move(data), entity_id);
    }

    /**
     * @brief Append a new entry (copy version)
     * 
     * Only valid for owning storage. Throws if storage is a view.
     */
    void append(TimeFrameIndex time, TData const & data, EntityId entity_id) {
        _impl->append(time, data, entity_id);
    }

    /**
     * @brief Reserve capacity for expected number of entries
     * 
     * Only valid for owning storage.
     */
    void reserve(size_t capacity) {
        _impl->reserve(capacity);
    }

    /**
     * @brief Clear all data
     * 
     * Only valid for owning storage.
     */
    void clear() {
        _impl->clear();
    }

    /**
     * @brief Remove entry by EntityId
     * 
     * Only valid for owning storage.
     * 
     * @param entity_id The EntityId to remove
     * @return true if found and removed, false otherwise
     */
    bool removeByEntityId(EntityId entity_id) {
        return _impl->removeByEntityId(entity_id);
    }

    /**
     * @brief Remove multiple entries by EntityId in a single O(n + k) pass
     *
     * Only valid for owning storage.
     *
     * @param entity_ids Set of EntityIds to remove
     * @return Number of entries actually removed
     */
    size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) {
        return _impl->removeByEntityIds(entity_ids);
    }

    /**
     * @brief Remove all entries at a specific time
     * 
     * Only valid for owning storage.
     * 
     * @param time The TimeFrameIndex to remove all entries for
     * @return Number of entries removed
     */
    size_t removeAtTime(TimeFrameIndex time) {
        return _impl->removeAtTime(time);
    }

    /**
     * @brief Get mutable reference to data (use with caution)
     * 
     * Modifications through this reference do not trigger cache invalidation.
     * Only valid for owning storage.
     * 
     * @param idx Flat index in [0, size())
     * @return Mutable reference to data
     */
    [[nodiscard]] TData & getMutableData(size_t idx) {
        return _impl->getMutableData(idx);
    }

    bool bumpVersionAtTime(TimeFrameIndex time) {
        return _impl->bumpVersionAtTime(time);
    }

    void bumpAllTimeVersions() {
        _impl->bumpAllTimeVersions();
    }

    /**
     * @brief Get the sorted flat time ranges span for iteration (owning storage only)
     *
     * @return Span of sorted (TimeFrameIndex, [start, end)) entries, or empty span for non-owning storage
     */
    [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const {
        return _impl->timeRanges();
    }

    // ========== Type Access ==========

    /**
     * @brief Try to get underlying storage as specific type
     * 
     * Returns nullptr if the underlying storage is not the requested type.
     * Use sparingly - prefer the virtual interface for most operations.
     * 
     * @tparam StorageType Expected concrete storage type
     * @return Pointer to underlying storage, or nullptr
     */
    template<typename StorageType>
    [[nodiscard]] StorageType * tryGet() {
        auto * model = dynamic_cast<StorageModel<StorageType> *>(_impl.get());
        return model ? &model->_storage : nullptr;
    }

    template<typename StorageType>
    [[nodiscard]] StorageType const * tryGet() const {
        auto const * model = dynamic_cast<StorageModel<StorageType> const *>(_impl.get());
        return model ? &model->_storage : nullptr;
    }

private:
    /**
     * @brief Abstract interface for storage operations (type-erased)
     */
    struct StorageConcept {
        virtual ~StorageConcept() = default;

        // Size & bounds
        [[nodiscard]] virtual size_t size() const = 0;

        // Element access (const)
        [[nodiscard]] virtual TimeFrameIndex getTime(size_t idx) const = 0;
        [[nodiscard]] virtual TData const & getData(size_t idx) const = 0;
        [[nodiscard]] virtual EntityId getEntityId(size_t idx) const = 0;

        // Lookups
        [[nodiscard]] virtual std::optional<size_t> findByEntityId(EntityId id) const = 0;
        [[nodiscard]] virtual std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const = 0;
        [[nodiscard]] virtual size_t getTimeCount() const = 0;
        [[nodiscard]] virtual std::uint32_t versionAtTime(TimeFrameIndex time) const = 0;

        // Type identification
        [[nodiscard]] virtual RaggedStorageType getStorageType() const = 0;

        // Cache optimization
        [[nodiscard]] virtual RaggedStorageCache<TData> tryGetCache() const = 0;

        // Mutation operations (may throw for read-only storage types)
        virtual void append(TimeFrameIndex time, TData && data, EntityId entity_id) = 0;
        virtual void append(TimeFrameIndex time, TData const & data, EntityId entity_id) = 0;
        virtual void reserve(size_t capacity) = 0;
        virtual void clear() = 0;
        virtual bool removeByEntityId(EntityId entity_id) = 0;
        virtual size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) = 0;
        virtual size_t removeAtTime(TimeFrameIndex time) = 0;
        [[nodiscard]] virtual TData & getMutableData(size_t idx) = 0;
        virtual bool bumpVersionAtTime(TimeFrameIndex time) = 0;
        virtual void bumpAllTimeVersions() = 0;
        [[nodiscard]] virtual std::span<RaggedTimeRangeEntry const> timeRanges() const = 0;
    };

    /**
     * @brief Concrete storage model wrapping a specific implementation
     * 
     * @tparam StorageImpl Concrete storage type (OwningRaggedStorage, ViewRaggedStorage, etc.)
     */
    template<typename StorageImpl>
    struct StorageModel : StorageConcept {
        StorageImpl _storage;

        explicit StorageModel(StorageImpl storage)
            : _storage(std::move(storage)) {}

        [[nodiscard]] size_t size() const override {
            return _storage.size();
        }

        [[nodiscard]] TimeFrameIndex getTime(size_t idx) const override {
            return _storage.getTime(idx);
        }

        [[nodiscard]] TData const & getData(size_t idx) const override {
            return _storage.getData(idx);
        }

        [[nodiscard]] EntityId getEntityId(size_t idx) const override {
            return _storage.getEntityId(idx);
        }

        [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const override {
            return _storage.findByEntityId(id);
        }

        [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const override {
            return _storage.getTimeRange(time);
        }

        [[nodiscard]] size_t getTimeCount() const override {
            return _storage.getTimeCount();
        }

        [[nodiscard]] std::uint32_t versionAtTime(TimeFrameIndex time) const override {
            return _storage.versionAtTime(time);
        }

        [[nodiscard]] RaggedStorageType getStorageType() const override {
            return _storage.getStorageType();
        }

        [[nodiscard]] RaggedStorageCache<TData> tryGetCache() const override {
            // Use if-constexpr to call tryGetCache if it exists,
            // otherwise return invalid cache
            if constexpr (requires { _storage.tryGetCache(); }) {
                return _storage.tryGetCache();
            } else {
                return RaggedStorageCache<TData>{};
            }
        }

        // Mutation operations - only supported for OwningRaggedStorage
        void append(TimeFrameIndex time, TData && data, EntityId entity_id) override {
            if constexpr (requires { _storage.append(time, std::move(data), entity_id); }) {
                _storage.append(time, std::move(data), entity_id);
            } else {
                throw std::runtime_error("append() not supported for view/lazy storage");
            }
        }

        void append(TimeFrameIndex time, TData const & data, EntityId entity_id) override {
            if constexpr (requires { _storage.append(time, data, entity_id); }) {
                _storage.append(time, data, entity_id);
            } else {
                throw std::runtime_error("append() not supported for view/lazy storage");
            }
        }

        void reserve(size_t capacity) override {
            if constexpr (requires { _storage.reserve(capacity); }) {
                _storage.reserve(capacity);
            }
            // No-op for storage types that don't support reserve
        }

        void clear() override {
            if constexpr (requires { _storage.clear(); }) {
                _storage.clear();
            } else {
                throw std::runtime_error("clear() not supported for view/lazy storage");
            }
        }

        bool removeByEntityId(EntityId entity_id) override {
            if constexpr (requires { _storage.removeByEntityId(entity_id); }) {
                return _storage.removeByEntityId(entity_id);
            } else {
                throw std::runtime_error("removeByEntityId() not supported for view/lazy storage");
            }
        }

        size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) override {
            if constexpr (requires { _storage.removeByEntityIds(entity_ids); }) {
                return _storage.removeByEntityIds(entity_ids);
            } else {
                throw std::runtime_error("removeByEntityIds() not supported for view/lazy storage");
            }
        }

        size_t removeAtTime(TimeFrameIndex time) override {
            if constexpr (requires { _storage.removeAtTime(time); }) {
                return _storage.removeAtTime(time);
            } else {
                throw std::runtime_error("removeAtTime() not supported for view/lazy storage");
            }
        }

        [[nodiscard]] TData & getMutableData(size_t idx) override {
            if constexpr (requires { _storage.getMutableData(idx); }) {
                return _storage.getMutableData(idx);
            } else {
                throw std::runtime_error("getMutableData() not supported for view/lazy storage");
            }
        }

        bool bumpVersionAtTime(TimeFrameIndex time) override {
            if constexpr (requires { _storage.bumpVersionAtTime(time); }) {
                return _storage.bumpVersionAtTime(time);
            } else {
                throw std::runtime_error("bumpVersionAtTime() not supported for view/lazy storage");
            }
        }

        void bumpAllTimeVersions() override {
            if constexpr (requires { _storage.bumpAllTimeVersions(); }) {
                _storage.bumpAllTimeVersions();
            } else {
                throw std::runtime_error("bumpAllTimeVersions() not supported for view/lazy storage");
            }
        }

        [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const override {
            if constexpr (requires { _storage.timeRanges(); }) {
                return _storage.timeRanges();
            } else {
                return {};
            }
        }
    };

    std::unique_ptr<StorageConcept> _impl;
};

#endif// RAGGED_STORAGE_HPP

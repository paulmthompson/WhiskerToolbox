/**
 * @file OwningRaggedStorage.hpp
 * @brief Structure-of-Arrays (SoA) owning storage backend for RaggedTimeSeries with LazyEntityIdIndex.
 *
 * Stores parallel `_times`, `_data`, and `_entity_ids` arrays grouped into contiguous per-frame
 * blocks indexed by a sorted `(TimeFrameIndex, [start, end))` directory (`_time_ranges`) and a
 * value-semantic `LazyEntityIdIndex`. Same-frame appends stay contiguous while out-of-order frame
 * appends avoid shifting existing payload vectors until compaction or materialization.
 *
 * @note Pure value-semantic storage container: holds no `EntityRegistry` handle, `TimeFrame` clock
 *       pointer, Copy-on-Write wrapper state, or observer callbacks.
 */

#ifndef OWNING_RAGGED_STORAGE_HPP
#define OWNING_RAGGED_STORAGE_HPP

#include "RaggedTimeSeries/storage/RaggedStorageBase.hpp"

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/LazyEntityIdIndex.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

/**
 * @brief Owning ragged storage using Structure of Arrays layout
 *
 * Stores data in parallel vectors for cache-friendly access:
 * - `_times[i]` - `TimeFrameIndex` for entry `i`
 * - `_data[i]` - `TData` for entry `i`
 * - `_entity_ids[i]` - `EntityId` for entry `i`
 *
 * Maintains acceleration structures:
 * - `_entity_index`: Three-tier O(1) `EntityId` lookup (Tier 0 unbound, Tier 1 contiguous base, Tier 2 lazy flat hash)
 * - `_time_ranges`: O(log T) flat sorted time-range lookup
 *
 * @tparam TData The data type stored (e.g., `Mask2D`, `Line2D`, `Point2D<float>`)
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
    }

    /**
     * @brief Clear all data
     */
    void clear() {
        _times.clear();
        _data.clear();
        _entity_ids.clear();
        _entity_index.resetEmpty();
        _time_ranges.clear();
        _blocks_chronological = true;
    }

    /**
     * @brief Remove entry by EntityId
     *
     * @note O(n) due to vector erasure; updates `LazyEntityIdIndex` in O(1) and `_time_ranges` incrementally in O(T).
     */
    bool removeByEntityId(EntityId entity_id) {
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

        auto const erase_pos = static_cast<std::ptrdiff_t>(idx);
        _times.erase(_times.begin() + erase_pos);
        _data.erase(_data.begin() + erase_pos);
        _entity_ids.erase(_entity_ids.begin() + erase_pos);

        _entity_index.onEraseAt(idx, _entity_ids);

        if (range_it->second.second - range_it->second.first == 1U) {
            _time_ranges.erase(range_it);
        } else {
            --range_it->second.second;
        }
        for (auto & [entry_time, range]: _time_ranges) {
            (void) entry_time;
            if (range.first > idx) {
                --range.first;
                --range.second;
            }
        }
        if (_time_ranges.size() <= 1U) {
            _blocks_chronological = true;
        }

        return true;
    }

    /**
     * @brief Remove multiple entries by EntityId in a single O(n + k) pass
     *
     * @perf_role RaggedTimeSeries::bulk_remove
     * @perf_time N
     * @perf_alloc linear_transfers
     */
    size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) {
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
        _rebuildTimeRangesOnly();
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        return removed;
    }

    /**
     * @brief Remove entries at strictly ascending flat storage indices in a single $O(N)$ pass.
     *
     * Skips the untouched prefix `[0, sorted_indices[0])` without copying and compacts the
     * remaining elements with zero hash-table lookups.
     *
     * @pre `sorted_indices` must be strictly ascending with every index `< size()`.
     */
    size_t removeBySortedIndices(std::span<size_t const> sorted_indices) {
        if (sorted_indices.empty() || _times.empty()) {
            return 0;
        }

        size_t const n = _times.size();
        size_t write = sorted_indices[0];
        assert(write < n && "OwningRaggedStorage::removeBySortedIndices: index out of bounds");
        size_t skip_pos = 1U;

        for (size_t read = write + 1U; read < n; ++read) {
            if (skip_pos < sorted_indices.size() && read == sorted_indices[skip_pos]) {
                assert(sorted_indices[skip_pos] > sorted_indices[skip_pos - 1U] &&
                       "OwningRaggedStorage::removeBySortedIndices: indices must be strictly ascending");
                ++skip_pos;
                continue;
            }
            _times[write] = _times[read];
            _data[write] = std::move(_data[read]);
            _entity_ids[write] = _entity_ids[read];
            ++write;
        }
        assert(skip_pos == sorted_indices.size() &&
               "OwningRaggedStorage::removeBySortedIndices: out-of-range or unsorted index");

        size_t const removed = n - write;
        auto const erase_from = static_cast<std::ptrdiff_t>(write);
        _times.erase(_times.begin() + erase_from, _times.end());
        _data.erase(_data.begin() + erase_from, _data.end());
        _entity_ids.erase(_entity_ids.begin() + erase_from, _entity_ids.end());
        _rebuildTimeRangesOnly();
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
        return removed;
    }

    /**
     * @brief Remove all entries at a specific time
     *
     * @note Erases the contiguous frame slice once and updates `_time_ranges` in O(T) and `LazyEntityIdIndex` in O(1).
     */
    size_t removeAtTime(TimeFrameIndex time) {
        auto const it = _lowerBoundTimeRange(time);
        if (it == _time_ranges.end() || it->first != time) {
            return 0;
        }

        _assertValidRange(time, it->second);
        auto const [start, end] = it->second;
        size_t const count = end - start;

        _times.erase(_times.begin() + static_cast<std::ptrdiff_t>(start),
                     _times.begin() + static_cast<std::ptrdiff_t>(end));
        _data.erase(_data.begin() + static_cast<std::ptrdiff_t>(start),
                    _data.begin() + static_cast<std::ptrdiff_t>(end));
        _entity_ids.erase(_entity_ids.begin() + static_cast<std::ptrdiff_t>(start),
                          _entity_ids.begin() + static_cast<std::ptrdiff_t>(end));

        _time_ranges.erase(it);
        for (auto & [entry_time, range]: _time_ranges) {
            (void) entry_time;
            if (range.first >= end) {
                range.first -= count;
                range.second -= count;
            }
        }
        if (_time_ranges.size() <= 1U) {
            _blocks_chronological = true;
        }
        _entity_index.onEraseRange(start, count, _entity_ids);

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

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const { return RaggedStorageType::Owning; }

    [[nodiscard]] RaggedStorageCache<TData> tryGetCacheImpl() const {
        return RaggedStorageCache<TData>{
                _times.data(),
                _data.data(),
                _entity_ids.data(),
                _times.size(),
                true};
    }

    // ========== Direct Array Access (for views and iteration) ==========

    [[nodiscard]] std::vector<TimeFrameIndex> const & times() const { return _times; }
    [[nodiscard]] std::vector<TData> const & data() const { return _data; }
    [[nodiscard]] std::vector<EntityId> const & entityIds() const { return _entity_ids; }

    [[nodiscard]] std::span<TimeFrameIndex const> timesSpan() const { return _times; }
    [[nodiscard]] std::span<TData const> dataSpan() const { return _data; }
    [[nodiscard]] std::span<EntityId const> entityIdsSpan() const { return _entity_ids; }

    [[nodiscard]] TData & getMutableData(size_t idx) { return _data[idx]; }

    /**
     * @brief Replace all EntityIds in place and rebuild only the EntityId lookup index.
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
    }

    /**
     * @brief Populate `_entity_ids` in a single batch callback and refresh `LazyEntityIdIndex` metadata once.
     */
    template<typename BatchPopulator>
    void rebuildEntityIdsBatch(BatchPopulator && populate_batch) {
        assert(_times.size() == _entity_ids.size());
        populate_batch(std::span<TimeFrameIndex const>{_times}, std::span<EntityId>{_entity_ids});
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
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
        return true;
    }

    void setEntityIdsInPlace(std::span<EntityId const> new_ids) {
        assert(new_ids.size() == _entity_ids.size());
        std::ranges::copy(new_ids, _entity_ids.begin());
        _entity_index.rebuildMetadataFromSpan(_entity_ids);
    }

    /**
     * @brief Reset all EntityIds to EntityId(0) in place without copying data or rebuilding `_time_ranges`.
     */
    void clearEntityIdsInPlace() {
        std::ranges::fill(_entity_ids, EntityId(0));
        _entity_index.resetEmpty();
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

    [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const {
        return _time_ranges;
    }

    [[nodiscard]] bool areTimeBlocksChronological() const noexcept {
        return _blocks_chronological;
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

    void _insertEntry(TimeFrameIndex time, TData && data, EntityId entity_id) {
        // Fast path 1: strictly monotonic new timestamp (O(1) amortized, zero binary search)
        if (_time_ranges.empty() || time > _time_ranges.back().first) {
            size_t const insert_idx = _times.size();
            _times.push_back(time);
            _data.push_back(std::move(data));
            _entity_ids.push_back(entity_id);
            _entity_index.onAppendBack(entity_id, _entity_ids.size());
            _time_ranges.emplace_back(time, std::pair<size_t, size_t>{insert_idx, insert_idx + 1});
            assert(_times[insert_idx] == time);
            assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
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
            assert(_times[insert_idx] == time);
            assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
            return;
        }

        // General path: out-of-order new timestamp or revisiting an earlier timestamp
        auto const it = _lowerBoundTimeRange(time);
        if (it == _time_ranges.end() || it->first != time) {
            if (it != _time_ranges.end()) {
                _blocks_chronological = false;
            }
            size_t const insert_idx = _times.size();
            _times.push_back(time);
            _data.push_back(std::move(data));
            _entity_ids.push_back(entity_id);
            _entity_index.onAppendBack(entity_id, _entity_ids.size());
            _time_ranges.emplace(it, time, std::pair<size_t, size_t>{insert_idx, insert_idx + 1});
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
                assert(_times[insert_idx] == time);
            } else {
                auto const times_it = _times.begin() + static_cast<std::ptrdiff_t>(insert_idx);
                _times.insert(times_it, time);
                auto const data_it = _data.begin() + static_cast<std::ptrdiff_t>(insert_idx);
                _data.insert(data_it, std::move(data));
                auto const entity_it = _entity_ids.begin() + static_cast<std::ptrdiff_t>(insert_idx);
                _entity_ids.insert(entity_it, entity_id);

                _entity_index.onInsertAt(insert_idx, entity_id, _entity_ids.size());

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
    }

    void _rebuildTimeRangesOnly() {
        assert(_times.size() == _data.size() && _times.size() == _entity_ids.size());
        _time_ranges.clear();

        bool is_sorted = true;
        size_t i = 0;
        while (i < _times.size()) {
            TimeFrameIndex const time = _times[i];
            size_t const start = i;
            ++i;
            while (i < _times.size() && _times[i] == time) {
                ++i;
            }
            if (!_time_ranges.empty() && time <= _time_ranges.back().first) {
                is_sorted = false;
            }
            _time_ranges.emplace_back(time, std::pair<size_t, size_t>{start, i});
        }

        if (!is_sorted) {
            std::sort(
                    _time_ranges.begin(),
                    _time_ranges.end(),
                    [](RaggedTimeRangeEntry const & a, RaggedTimeRangeEntry const & b) {
                        return a.first < b.first;
                    });
            assert(std::adjacent_find(
                           _time_ranges.begin(),
                           _time_ranges.end(),
                           [](RaggedTimeRangeEntry const & a, RaggedTimeRangeEntry const & b) {
                               return a.first == b.first;
                           }) == _time_ranges.end() &&
                   "Time blocks in OwningRaggedStorage must be contiguous");
        }
        _blocks_chronological = is_sorted;
    }

    std::vector<TimeFrameIndex> _times;
    std::vector<TData> _data;
    std::vector<EntityId> _entity_ids;
    LazyEntityIdIndex _entity_index;
    std::vector<RaggedTimeRangeEntry> _time_ranges;
    bool _blocks_chronological{true};
};

extern template class OwningRaggedStorage<Point2D<float>>;
extern template class OwningRaggedStorage<Line2D>;
extern template class OwningRaggedStorage<Mask2D>;

#endif// OWNING_RAGGED_STORAGE_HPP

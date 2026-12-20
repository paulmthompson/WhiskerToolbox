/**
 * @file OwningDigitalIntervalStorage.cpp
 * @brief SoA owning storage for DigitalIntervalSeries ordered canonically by (start, end).
 */

#include "OwningDigitalIntervalStorage.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace {

constexpr auto intervalLessByStartThenEnd =
        [](TimeFrameInterval const & a, TimeFrameInterval const & b) noexcept {
            if (a.start != b.start) {
                return a.start < b.start;
            }
            return a.end < b.end;
        };

}// namespace

OwningDigitalIntervalStorage::OwningDigitalIntervalStorage(std::vector<TimeFrameInterval> intervals)
    : _intervals(std::move(intervals)) {
    _sortIntervals();
    _entity_ids.resize(_intervals.size(), EntityId{0});
}

OwningDigitalIntervalStorage::OwningDigitalIntervalStorage(std::vector<TimeFrameInterval> intervals, std::vector<EntityId> entity_ids) {
    if (intervals.size() != entity_ids.size()) {
        throw std::invalid_argument("Intervals and entity_ids must have same size");
    }
    _intervals = std::move(intervals);
    _entity_ids = std::move(entity_ids);
    _sortIntervalsWithEntityIds();
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
}

bool OwningDigitalIntervalStorage::addInterval(TimeFrameInterval const & interval, EntityId entity_id) {
    // Find canonical (start, end) insertion position and reject exact duplicates in O(log n)
    auto const it = std::ranges::lower_bound(_intervals, interval, intervalLessByStartThenEnd);
    if (it != _intervals.end() && *it == interval) {
        return false;// Duplicate
    }

    auto const idx = static_cast<size_t>(std::distance(_intervals.begin(), it));
    _intervals.insert(it, interval);
    _entity_ids.insert(_entity_ids.begin() + static_cast<std::ptrdiff_t>(idx), entity_id);
    _entity_index.onInsertAt(idx, entity_id, _entity_ids.size());

    if (_known_pairwise_disjoint) {
        if (interval.start > interval.end ||
            (idx > 0U && _intervals[idx - 1U].end >= interval.start) ||
            ((idx + 1U) < _intervals.size() && interval.end >= _intervals[idx + 1U].start)) {
            _known_pairwise_disjoint = false;
        }
    }

    return true;
}

bool OwningDigitalIntervalStorage::removeInterval(TimeFrameInterval const & interval) {
    auto opt_idx = findByIntervalImpl(interval);
    if (!opt_idx) {
        return false;
    }

    removeAt(*opt_idx);
    return true;
}

bool OwningDigitalIntervalStorage::removeByEntityId(EntityId id) {
    auto const opt_idx = findByEntityIdImpl(id);
    if (!opt_idx.has_value()) {
        return false;
    }

    removeAt(*opt_idx);
    return true;
}

size_t OwningDigitalIntervalStorage::removeByEntityIds(std::unordered_set<EntityId> const & ids) {
    if (ids.empty() || _intervals.empty()) {
        return 0;
    }

    size_t const n = _intervals.size();
    size_t write = 0;
    for (size_t read = 0; read < n; ++read) {
        EntityId const eid = _entity_ids[read];
        if (!eid.isValid() || !ids.contains(eid)) {
            if (write != read) {
                _intervals[write] = _intervals[read];
                _entity_ids[write] = eid;
            }
            ++write;
        }
    }

    size_t const removed = n - write;
    if (removed == 0) {
        return 0;
    }

    auto const erase_from = static_cast<std::ptrdiff_t>(write);
    _intervals.erase(_intervals.begin() + erase_from, _intervals.end());
    _entity_ids.erase(_entity_ids.begin() + erase_from, _entity_ids.end());
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
    if (_intervals.size() <= 1U) {
        _recomputeKnownPairwiseDisjoint();
    }
    return removed;
}

size_t OwningDigitalIntervalStorage::removeBySortedIndices(std::span<size_t const> sorted_indices) {
    if (sorted_indices.empty() || _intervals.empty()) {
        return 0;
    }

    size_t const n = _intervals.size();
    size_t write = sorted_indices[0];
    assert(write < n && "OwningDigitalIntervalStorage::removeBySortedIndices: index out of bounds");
    size_t skip_pos = 1U;

    for (size_t read = write + 1U; read < n; ++read) {
        if (skip_pos < sorted_indices.size() && read == sorted_indices[skip_pos]) {
            assert(sorted_indices[skip_pos] > sorted_indices[skip_pos - 1U] &&
                   "OwningDigitalIntervalStorage::removeBySortedIndices: indices must be strictly ascending");
            ++skip_pos;
            continue;
        }
        _intervals[write] = _intervals[read];
        _entity_ids[write] = _entity_ids[read];
        ++write;
    }
    assert(skip_pos == sorted_indices.size() &&
           "OwningDigitalIntervalStorage::removeBySortedIndices: out-of-range or unsorted index");

    size_t const removed = n - write;
    auto const erase_from = static_cast<std::ptrdiff_t>(write);
    _intervals.erase(_intervals.begin() + erase_from, _intervals.end());
    _entity_ids.erase(_entity_ids.begin() + erase_from, _entity_ids.end());
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
    if (_intervals.size() <= 1U) {
        _recomputeKnownPairwiseDisjoint();
    }
    return removed;
}

void OwningDigitalIntervalStorage::clear() {
    _intervals.clear();
    _entity_ids.clear();
    _entity_index.resetEmpty();
    _known_pairwise_disjoint = true;
}

/**
     * @brief Reserve capacity for expected number of intervals
     */
void OwningDigitalIntervalStorage::reserve(size_t capacity) {
    _intervals.reserve(capacity);
    _entity_ids.reserve(capacity);
}

/**
     * @brief Set all entity IDs (must match interval count)
     */
void OwningDigitalIntervalStorage::setEntityIds(std::vector<EntityId> ids) {
    if (ids.size() != _intervals.size()) {
        throw std::invalid_argument("EntityId count must match interval count");
    }
    _entity_ids = std::move(ids);
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
}

void OwningDigitalIntervalStorage::setEntityId(size_t idx, EntityId id) {
    if (idx >= _entity_ids.size()) {
        throw std::out_of_range("Index out of range");
    }
    EntityId const old_id = _entity_ids[idx];
    _entity_ids[idx] = id;
    _entity_index.onOverwriteAt(idx, old_id, id, _entity_ids);
}

/**
     * @brief Set interval at a specific index (does not re-sort)
     */
void OwningDigitalIntervalStorage::setInterval(size_t idx, TimeFrameInterval interval) {
    if (idx >= _intervals.size()) {
        throw std::out_of_range("Index out of range");
    }
    _intervals[idx] = interval;
    if (_known_pairwise_disjoint) {
        if (interval.start > interval.end ||
            (idx > 0U && _intervals[idx - 1U].end >= interval.start) ||
            ((idx + 1U) < _intervals.size() && interval.end >= _intervals[idx + 1U].start)) {
            _known_pairwise_disjoint = false;
        }
    }
}

/**
     * @brief Remove interval at a specific index
     */
void OwningDigitalIntervalStorage::removeAt(size_t idx) {
    if (idx >= _intervals.size()) {
        throw std::out_of_range("Index out of range");
    }

    _intervals.erase(_intervals.begin() + static_cast<std::ptrdiff_t>(idx));
    _entity_ids.erase(_entity_ids.begin() + static_cast<std::ptrdiff_t>(idx));
    _entity_index.onEraseAt(idx, _entity_ids);
    if (_intervals.size() <= 1U) {
        _recomputeKnownPairwiseDisjoint();
    }
}

/**
     * @brief Sort intervals and entity IDs together
     */
void OwningDigitalIntervalStorage::sort() {
    _sortIntervalsWithEntityIds();
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
}

bool OwningDigitalIntervalStorage::containsInterval(TimeFrameInterval const & target) const {
    if (_intervals.empty()) {
        return false;
    }

    auto const it = std::ranges::upper_bound(
            _intervals, target.start, {}, [](TimeFrameInterval const & i) { return i.start; });
    if (it == _intervals.begin()) {
        return false;
    }

    if (_known_pairwise_disjoint) {
        return std::prev(it)->end >= target.end;
    }

    for (auto check = _intervals.begin(); check != it; ++check) {
        if (check->end >= target.end) {
            return true;
        }
    }
    return false;
}

std::pair<size_t, size_t> OwningDigitalIntervalStorage::getDisjointMergeCandidateRange(
        TimeFrameInterval const & target) const {
    if (_intervals.empty()) {
        return {0, 0};
    }
    if (!_known_pairwise_disjoint || target.start > target.end) {
        return {0, _intervals.size()};
    }

    TimeFrameIndex const dilated_start{
            target.start.getValue() > std::numeric_limits<int64_t>::min()
                    ? (target.start.getValue() - 1)
                    : target.start.getValue()};
    TimeFrameIndex const dilated_end{
            target.end.getValue() < std::numeric_limits<int64_t>::max()
                    ? (target.end.getValue() + 1)
                    : target.end.getValue()};

    auto const it_end = std::ranges::upper_bound(
            _intervals, dilated_end, {}, [](TimeFrameInterval const & i) { return i.start; });
    auto const it_start = std::ranges::lower_bound(
            _intervals.begin(), it_end, dilated_start, {}, [](TimeFrameInterval const & i) { return i.end; });

    return {static_cast<size_t>(std::distance(_intervals.begin(), it_start)),
            static_cast<size_t>(std::distance(_intervals.begin(), it_end))};
}

std::optional<size_t> OwningDigitalIntervalStorage::findByIntervalImpl(TimeFrameInterval const & interval) const {
    auto const it = std::ranges::lower_bound(_intervals, interval, intervalLessByStartThenEnd);
    if (it != _intervals.end() && *it == interval) {
        return static_cast<size_t>(std::distance(_intervals.begin(), it));
    }
    return std::nullopt;
}

std::optional<size_t> OwningDigitalIntervalStorage::findByEntityIdImpl(EntityId id) const {
    return _entity_index.find(id, _entity_ids);
}

bool OwningDigitalIntervalStorage::hasIntervalAtTimeImpl(TimeFrameIndex time) const {
    // Binary search to find intervals that might contain this time
    // An interval contains time if interval.start <= time <= interval.end

    // Find first interval where start > time (all previous could contain time)
    auto it = std::ranges::upper_bound(_intervals, time, {},
                                       [](TimeFrameInterval const & i) { return i.start; });

    // Check intervals from beginning up to it
    for (auto check = _intervals.begin(); check != it; ++check) {
        if (check->end >= time) {
            return true;
        }
    }
    return false;
}

std::pair<size_t, size_t> OwningDigitalIntervalStorage::getOverlappingRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const {
    if (_intervals.empty() || start > end) {
        return {0, 0};
    }

    if (!_assume_disjoint_intervals) {
        size_t start_idx = _intervals.size();
        size_t end_idx = 0;
        for (size_t i = 0; i < _intervals.size(); ++i) {
            TimeFrameInterval const & interval = _intervals[i];
            if (interval.start <= end && interval.end >= start) {
                start_idx = std::min(start_idx, i);
                end_idx = std::max(end_idx, i + 1);
            }
        }
        return start_idx <= end_idx ? std::pair{start_idx, end_idx} : std::pair<size_t, size_t>{0, 0};
    }

    // An interval overlaps [start, end] if interval.start <= end && interval.end >= start
    //
    // Key insight: Since intervals are disjoint (merged on insertion) and sorted by start,
    // they are ALSO sorted by end. This enables O(log n) binary search for both bounds.

    // 1. Find the STOP index (Upper Bound on Start Time)
    // We want the first interval that starts strictly AFTER our range ends.
    // Everything before this is a candidate.
    auto it_end = std::ranges::upper_bound(_intervals, end, {},
                                           [](TimeFrameInterval const & i) { return i.start; });

    // 2. Find the START index (Lower Bound on End Time)
    // We want the first interval that ends at or after our range starts.
    // Since disjoint intervals sorted by start are also sorted by end,
    // we can binary search this!
    auto it_start = std::ranges::lower_bound(_intervals.begin(), it_end, start, {},
                                             [](TimeFrameInterval const & i) { return i.end; });

    auto const start_idx = static_cast<size_t>(std::distance(_intervals.begin(), it_start));
    auto const end_idx = static_cast<size_t>(std::distance(_intervals.begin(), it_end));

    return {start_idx, end_idx};
}

std::pair<size_t, size_t> OwningDigitalIntervalStorage::getContainedRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const {
    if (_intervals.empty() || start > end) {
        return {0, 0};
    }

    // An interval is contained in [start, end] if interval.start >= start && interval.end <= end
    // Find first interval where start >= start
    auto it_start = std::ranges::lower_bound(_intervals, start, {},
                                             [](TimeFrameInterval const & i) { return i.start; });

    if (it_start == _intervals.end()) {
        return {0, 0};
    }

    auto const start_idx = static_cast<size_t>(std::distance(_intervals.begin(), it_start));
    size_t end_idx = start_idx;

    // Find last interval where end <= end
    for (size_t i = start_idx; i < _intervals.size() && _intervals[i].start <= end; ++i) {
        if (_intervals[i].end <= end) {
            end_idx = i + 1;
        }
    }

    return {start_idx, end_idx};
}

void OwningDigitalIntervalStorage::_sortIntervals() {
    std::ranges::sort(_intervals, intervalLessByStartThenEnd);
    auto const dup_range = std::ranges::unique(_intervals);
    _intervals.erase(dup_range.begin(), dup_range.end());
    _recomputeKnownPairwiseDisjoint();
}

void OwningDigitalIntervalStorage::_sortIntervalsWithEntityIds() {
    // Create index array and sort canonically by (start, end)
    std::vector<size_t> indices(_intervals.size());
    std::ranges::iota(indices, size_t{0});

    std::ranges::sort(indices, [this](size_t a, size_t b) {
        return intervalLessByStartThenEnd(_intervals[a], _intervals[b]);
    });

    // Apply permutation to both arrays, skipping exact (start, end) duplicates
    std::vector<TimeFrameInterval> sorted_intervals;
    sorted_intervals.reserve(_intervals.size());
    std::vector<EntityId> sorted_ids;
    sorted_ids.reserve(_entity_ids.size());

    for (size_t const indice: indices) {
        if (!sorted_intervals.empty() && sorted_intervals.back() == _intervals[indice]) {
            continue;
        }
        sorted_intervals.push_back(_intervals[indice]);
        sorted_ids.push_back(_entity_ids[indice]);
    }

    _intervals = std::move(sorted_intervals);
    _entity_ids = std::move(sorted_ids);
    _recomputeKnownPairwiseDisjoint();
}

void OwningDigitalIntervalStorage::_recomputeKnownPairwiseDisjoint() noexcept {
    _known_pairwise_disjoint = true;
    for (size_t i = 0; i < _intervals.size(); ++i) {
        if (_intervals[i].start > _intervals[i].end ||
            (i > 0U && _intervals[i - 1U].end >= _intervals[i].start)) {
            _known_pairwise_disjoint = false;
            return;
        }
    }
}
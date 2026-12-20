/**
 * @file ViewDigitalIntervalStorage.cpp
 * @brief Implementation of view-based digital interval storage backend.
 */

#include "ViewDigitalIntervalStorage.hpp"

#include "OwningDigitalIntervalStorage.hpp"

#include <algorithm>
#include <cassert>
#include <numeric>

ViewDigitalIntervalStorage::ViewDigitalIntervalStorage(std::shared_ptr<OwningDigitalIntervalStorage const> source)
    : _source(std::move(source)) {}

void ViewDigitalIntervalStorage::setIndices(std::vector<size_t> indices) {
    _is_contiguous_range = false;
    _range_start = 0;
    _range_end = 0;
    _indices = std::move(indices);
    _indices_materialized = true;
    _local_indices_dirty = true;
}

void ViewDigitalIntervalStorage::setContiguousRange(size_t start_index, size_t end_index) {
    assert(start_index <= end_index && end_index <= _source->size() &&
           "ViewDigitalIntervalStorage::setContiguousRange: invalid range");
    _is_contiguous_range = true;
    _range_start = start_index;
    _range_end = end_index;
    _indices.clear();
    _indices_materialized = false;
    _local_indices_dirty = true;
}

void ViewDigitalIntervalStorage::setAllIndices() {
    setContiguousRange(0, _source->size());
}

void ViewDigitalIntervalStorage::filterByOverlappingRange(TimeFrameIndex start, TimeFrameIndex end) {
    if (start > end) {
        setContiguousRange(0, 0);
        return;
    }

    if (_source->assumeDisjointIntervals() && _source->isKnownPairwiseDisjoint()) {
        auto const [src_start, src_end] = _source->getOverlappingRange(start, end);
        if (src_start >= src_end) {
            setContiguousRange(0, 0);
            return;
        }
        setContiguousRange(src_start, src_end);
    } else {
        filterByOverlappingRangeLinear(start, end);
    }
}

void ViewDigitalIntervalStorage::filterByOverlappingRangeLinear(TimeFrameIndex start, TimeFrameIndex end) {
    if (start > end) {
        setContiguousRange(0, 0);
        return;
    }

    auto const [src_start, src_end] = _source->getOverlappingRange(start, end);
    if (src_start >= src_end) {
        setContiguousRange(0, 0);
        return;
    }

    // Every i < src_end already satisfies interval.start <= end; check for any interior
    // non-overlapping hole (`interval.end < start`) so hole-free windows stay O(1) contiguous!
    bool has_hole = false;
    for (size_t i = src_start + 1U; (i + 1U) < src_end; ++i) {
        if (_source->getInterval(i).end < start) {
            has_hole = true;
            break;
        }
    }
    if (!has_hole) {
        setContiguousRange(src_start, src_end);
        return;
    }

    _is_contiguous_range = false;
    _range_start = 0;
    _range_end = 0;
    _indices.clear();
    _indices.reserve(src_end - src_start);
    for (size_t i = src_start; i < src_end; ++i) {
        if (_source->getInterval(i).end >= start) {
            _indices.push_back(i);
        }
    }

    _indices_materialized = true;
    _local_indices_dirty = true;
}

void ViewDigitalIntervalStorage::filterByContainedRange(TimeFrameIndex start, TimeFrameIndex end) {
    if (start > end) {
        setContiguousRange(0, 0);
        return;
    }
    auto const [src_start, src_end] = _source->getContainedRange(start, end);
    if (src_start >= src_end) {
        setContiguousRange(0, 0);
        return;
    }
    setContiguousRange(src_start, src_end);
}

void ViewDigitalIntervalStorage::filterByEntityIds(std::unordered_set<EntityId> const & ids) {
    _is_contiguous_range = false;
    _range_start = 0;
    _range_end = 0;
    _indices.clear();

    for (size_t i = 0; i < _source->size(); ++i) {
        if (ids.contains(_source->getEntityId(i))) {
            _indices.push_back(i);
        }
    }

    _indices_materialized = true;
    _local_indices_dirty = true;
}

std::shared_ptr<OwningDigitalIntervalStorage const> ViewDigitalIntervalStorage::source() const {
    return _source;
}

std::vector<size_t> const & ViewDigitalIntervalStorage::indices() const {
    if (_is_contiguous_range && !_indices_materialized) {
        _indices.resize(_range_end - _range_start);
        std::ranges::iota(_indices, _range_start);
        _indices_materialized = true;
    }
    return _indices;
}

TimeFrameInterval const & ViewDigitalIntervalStorage::getIntervalImpl(size_t idx) const {
    assert(!_is_contiguous_range || (_range_start <= _range_end && _range_end <= _source->size()));
    return _source->getInterval(_is_contiguous_range ? (_range_start + idx) : _indices[idx]);
}

EntityId ViewDigitalIntervalStorage::getEntityIdImpl(size_t idx) const {
    assert(!_is_contiguous_range || (_range_start <= _range_end && _range_end <= _source->size()));
    return _source->getEntityId(_is_contiguous_range ? (_range_start + idx) : _indices[idx]);
}

std::optional<size_t> ViewDigitalIntervalStorage::findByIntervalImpl(TimeFrameInterval const & interval) const {
    if (_is_contiguous_range) {
        for (size_t i = _range_start; i < _range_end; ++i) {
            TimeFrameInterval const & src_interval = _source->getInterval(i);
            if (src_interval.start == interval.start && src_interval.end == interval.end) {
                return i - _range_start;
            }
        }
        return std::nullopt;
    }

    // Linear search through view indices
    for (size_t i = 0; i < _indices.size(); ++i) {
        TimeFrameInterval const & src_interval = _source->getInterval(_indices[i]);
        if (src_interval.start == interval.start && src_interval.end == interval.end) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<size_t> ViewDigitalIntervalStorage::findByEntityIdImpl(EntityId id) const {
    if (_is_contiguous_range) {
        auto const src_idx = _source->findByEntityId(id);
        if (src_idx.has_value() && *src_idx >= _range_start && *src_idx < _range_end) {
            return *src_idx - _range_start;
        }
        return std::nullopt;
    }

    _ensureLocalIndices();
    auto it = _local_entity_id_to_index.find(id);
    return it != _local_entity_id_to_index.end() ? std::optional{it->second} : std::nullopt;
}

bool ViewDigitalIntervalStorage::hasIntervalAtTimeImpl(TimeFrameIndex time) const {
    if (_is_contiguous_range) {
        if (_range_start == _range_end) {
            return false;
        }
        if (_source->assumeDisjointIntervals() && _source->isKnownPairwiseDisjoint()) {
            auto const [s, e] = getOverlappingRangeImpl(time, time);
            return s < e;
        }
        auto const [src_start, src_end] = _source->getOverlappingRange(time, time);
        size_t const lo = std::max(src_start, _range_start);
        size_t const hi = std::min(src_end, _range_end);
        for (size_t i = lo; i < hi; ++i) {
            if (_source->getInterval(i).end >= time) {
                return true;
            }
        }
        return false;
    }

    return std::ranges::any_of(_indices, [this, time](size_t idx) {
        TimeFrameInterval const & interval = _source->getInterval(idx);
        return interval.start <= time && time <= interval.end;
    });
}

std::pair<size_t, size_t> ViewDigitalIntervalStorage::getOverlappingRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const {
    if (sizeImpl() == 0 || start > end) {
        return {0, 0};
    }

    if (_is_contiguous_range) {
        if (_source->assumeDisjointIntervals() && _source->isKnownPairwiseDisjoint()) {
            auto const [src_start, src_end] = _source->getOverlappingRange(start, end);
            size_t const clamped_start = std::clamp(src_start, _range_start, _range_end);
            size_t const clamped_end = std::clamp(src_end, _range_start, _range_end);
            if (clamped_start >= clamped_end) {
                return {0, 0};
            }
            return {clamped_start - _range_start, clamped_end - _range_start};
        }

        auto const [src_start, src_end] = _source->getOverlappingRange(start, end);
        size_t lo = std::max(src_start, _range_start);
        size_t hi = std::min(src_end, _range_end);
        while (lo < hi && _source->getInterval(lo).end < start) {
            ++lo;
        }
        while (hi > lo && _source->getInterval(hi - 1U).end < start) {
            --hi;
        }
        if (lo >= hi) {
            return {0, 0};
        }
        return {lo - _range_start, hi - _range_start};
    }

    if (!_source->assumeDisjointIntervals() || !_source->isKnownPairwiseDisjoint()) {
        size_t start_idx = _indices.size();
        size_t end_idx = 0;
        for (size_t i = 0; i < _indices.size(); ++i) {
            TimeFrameInterval const & interval = _source->getInterval(_indices[i]);
            if (interval.start <= end && interval.end >= start) {
                start_idx = std::min(start_idx, i);
                end_idx = std::max(end_idx, i + 1);
            }
        }
        return start_idx <= end_idx ? std::pair{start_idx, end_idx} : std::pair<size_t, size_t>{0, 0};
    }

    // Views maintain sorted order from source, so we can use binary search.
    // Key insight: Since source intervals are disjoint and sorted by start,
    // and we preserve that order in our indices, we can binary search by
    // looking up the interval at each index.

    // Find first index where source interval ends at or after start
    auto it_start = std::ranges::lower_bound(_indices, start, {},
                                             [this](size_t idx) { return _source->getInterval(idx).end; });

    // Find first index where source interval starts strictly after end
    auto it_end = std::ranges::upper_bound(_indices, end, {},
                                           [this](size_t idx) { return _source->getInterval(idx).start; });

    auto const start_idx = static_cast<size_t>(std::distance(_indices.begin(), it_start));
    auto const end_idx = static_cast<size_t>(std::distance(_indices.begin(), it_end));

    return {start_idx, end_idx};
}

std::pair<size_t, size_t> ViewDigitalIntervalStorage::getContainedRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const {
    if (sizeImpl() == 0 || start > end) {
        return {0, 0};
    }

    if (_is_contiguous_range) {
        size_t const len = _range_end - _range_start;
        size_t start_idx = len;
        size_t end_idx = 0;
        for (size_t i = _range_start; i < _range_end; ++i) {
            TimeFrameInterval const & interval = _source->getInterval(i);
            if (interval.start >= start && interval.end <= end) {
                size_t const local_i = i - _range_start;
                start_idx = std::min(start_idx, local_i);
                end_idx = std::max(end_idx, local_i + 1);
            }
        }
        return start_idx <= end_idx ? std::pair{start_idx, end_idx} : std::pair<size_t, size_t>{0, 0};
    }

    // Linear scan for view
    size_t start_idx = _indices.size();
    size_t end_idx = 0;

    for (size_t i = 0; i < _indices.size(); ++i) {
        TimeFrameInterval const & interval = _source->getInterval(_indices[i]);
        if (interval.start >= start && interval.end <= end) {
            start_idx = std::min(start_idx, i);
            end_idx = std::max(end_idx, i + 1);
        }
    }

    return start_idx <= end_idx ? std::pair{start_idx, end_idx} : std::pair<size_t, size_t>{0, 0};
}

DigitalIntervalStorageCache ViewDigitalIntervalStorage::tryGetCacheImpl() const {
    if (_is_contiguous_range) {
        assert(_range_start <= _range_end && _range_end <= _source->size());
        if (_range_start == _range_end) {
            return DigitalIntervalStorageCache{.intervals_ptr = nullptr, .entity_ids_ptr = nullptr, .cache_size = 0, .is_contiguous = true};
        }
        return DigitalIntervalStorageCache{
                .intervals_ptr = _source->intervals().data() + _range_start,
                .entity_ids_ptr = _source->entityIds().data() + _range_start,
                .cache_size = _range_end - _range_start,
                .is_contiguous = true};
    }

    if (_indices.empty()) {
        return DigitalIntervalStorageCache{.intervals_ptr = nullptr, .entity_ids_ptr = nullptr, .cache_size = 0, .is_contiguous = true};
    }

    // Check if indices form a contiguous range
    size_t const start_idx = _indices[0];
    bool is_contiguous = true;

    for (size_t i = 1; i < _indices.size(); ++i) {
        if (_indices[i] != start_idx + i) {
            is_contiguous = false;
            break;
        }
    }

    if (is_contiguous) {
        return DigitalIntervalStorageCache{
                .intervals_ptr = _source->intervals().data() + start_idx,
                .entity_ids_ptr = _source->entityIds().data() + start_idx,
                .cache_size = _indices.size(),
                .is_contiguous = true};
    }

    return DigitalIntervalStorageCache{};// Invalid
}

void ViewDigitalIntervalStorage::_ensureLocalIndices() const {
    if (!_local_indices_dirty) {
        return;
    }
    _local_entity_id_to_index.clear();
    _local_entity_id_to_index.reserve(_indices.size());
    for (size_t i = 0; i < _indices.size(); ++i) {
        EntityId const id = _source->getEntityId(_indices[i]);
        _local_entity_id_to_index[id] = i;
    }
    _local_indices_dirty = false;
}
/**
 * @file ViewDigitalEventStorage.cpp
 * @brief Implementation of view-based digital event storage backend.
 */

#include "ViewDigitalEventStorage.hpp"

#include "OwningDigitalEventStorage.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <numeric>

ViewDigitalEventStorage::ViewDigitalEventStorage(std::shared_ptr<OwningDigitalEventStorage const> source)
    : _source(std::move(source)) {}

void ViewDigitalEventStorage::setIndices(std::vector<size_t> indices) {
    _is_contiguous_range = false;
    _range_start = 0;
    _range_end = 0;
    _indices = std::move(indices);
    _indices_materialized = true;
    _local_indices_dirty = true;
}

void ViewDigitalEventStorage::setContiguousRange(size_t start_index, size_t end_index) {
    assert(start_index <= end_index && end_index <= _source->size() &&
           "ViewDigitalEventStorage::setContiguousRange: invalid range");
    _is_contiguous_range = true;
    _range_start = start_index;
    _range_end = end_index;
    _indices.clear();
    _indices_materialized = false;
    _local_indices_dirty = true;
}

void ViewDigitalEventStorage::setAllIndices() {
    setContiguousRange(0, _source->size());
}

void ViewDigitalEventStorage::filterByTimeRange(TimeFrameIndex start, TimeFrameIndex end) {
    if (start > end) {
        setContiguousRange(0, 0);
        return;
    }
    auto const [src_start, src_end] = _source->getTimeRange(start, end);
    if (src_start >= src_end) {
        setContiguousRange(0, 0);
        return;
    }
    setContiguousRange(src_start, src_end);
}

void ViewDigitalEventStorage::filterByEntityIds(std::unordered_set<EntityId> const & ids) {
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

std::shared_ptr<OwningDigitalEventStorage const> ViewDigitalEventStorage::source() const {
    return _source;
}

std::vector<size_t> const & ViewDigitalEventStorage::indices() const {
    if (_is_contiguous_range && !_indices_materialized) {
        _indices.resize(_range_end - _range_start);
        std::ranges::iota(_indices, _range_start);
        _indices_materialized = true;
    }
    return _indices;
}

TimeFrameIndex ViewDigitalEventStorage::getEventImpl(size_t idx) const {
    assert(!_is_contiguous_range || (_range_start <= _range_end && _range_end <= _source->size()));
    return _source->getEvent(_is_contiguous_range ? (_range_start + idx) : _indices[idx]);
}

EntityId ViewDigitalEventStorage::getEntityIdImpl(size_t idx) const {
    assert(!_is_contiguous_range || (_range_start <= _range_end && _range_end <= _source->size()));
    return _source->getEntityId(_is_contiguous_range ? (_range_start + idx) : _indices[idx]);
}

std::optional<size_t> ViewDigitalEventStorage::findByTimeImpl(TimeFrameIndex time) const {
    if (_is_contiguous_range) {
        auto const & events = _source->events();
        auto const first = events.begin() + static_cast<std::ptrdiff_t>(_range_start);
        auto const last = events.begin() + static_cast<std::ptrdiff_t>(_range_end);
        auto const it = std::lower_bound(first, last, time);
        if (it != last && *it == time) {
            return static_cast<size_t>(std::distance(first, it));
        }
        return std::nullopt;
    }

    auto it = std::ranges::lower_bound(_indices, time, {}, [this](size_t idx) { return _source->getEvent(idx); });

    if (it != _indices.end() && _source->getEvent(*it) == time) {
        return static_cast<size_t>(std::distance(_indices.begin(), it));
    }
    return std::nullopt;
}

std::optional<size_t> ViewDigitalEventStorage::findByEntityIdImpl(EntityId id) const {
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

std::pair<size_t, size_t> ViewDigitalEventStorage::getTimeRangeImpl(TimeFrameIndex start,
                                                                    TimeFrameIndex end) const {
    if (_is_contiguous_range) {
        if (_range_start == _range_end || start > end) {
            return {0, 0};
        }
        auto const [src_start, src_end] = _source->getTimeRange(start, end);
        size_t const clamped_start = std::clamp(src_start, _range_start, _range_end);
        size_t const clamped_end = std::clamp(src_end, _range_start, _range_end);
        if (clamped_start >= clamped_end) {
            return {0, 0};
        }
        return {clamped_start - _range_start, clamped_end - _range_start};
    }

    auto it_start = std::ranges::lower_bound(_indices, start, {}, [this](size_t idx) {
        return _source->getEvent(idx);
    });
    auto it_end = std::ranges::upper_bound(_indices, end, {}, [this](size_t idx) {
        return _source->getEvent(idx);
    });

    return {static_cast<size_t>(std::distance(_indices.begin(), it_start)),
            static_cast<size_t>(std::distance(_indices.begin(), it_end))};
}

DigitalEventStorageCache ViewDigitalEventStorage::tryGetCacheImpl() const {
    if (_is_contiguous_range) {
        assert(_range_start <= _range_end && _range_end <= _source->size());
        if (_range_start == _range_end) {
            return DigitalEventStorageCache{
                    .time_domain = DigitalEventTimeDomain::TimeFrameIndex,
                    .events_ptr = nullptr,
                    .relative_events_ptr = nullptr,
                    .entity_ids_ptr = nullptr,
                    .cache_size = 0,
                    .is_contiguous = true};
        }
        return DigitalEventStorageCache{
                .time_domain = DigitalEventTimeDomain::TimeFrameIndex,
                .events_ptr = _source->events().data() + _range_start,
                .relative_events_ptr = nullptr,
                .entity_ids_ptr = _source->entityIds().data() + _range_start,
                .cache_size = _range_end - _range_start,
                .is_contiguous = true};
    }

    if (_indices.empty()) {
        return DigitalEventStorageCache{
                .time_domain = DigitalEventTimeDomain::TimeFrameIndex,
                .events_ptr = nullptr,
                .relative_events_ptr = nullptr,
                .entity_ids_ptr = nullptr,
                .cache_size = 0,
                .is_contiguous = true};
    }

    // Slow path: verify contiguity for arbitrary index sets
    size_t const start_idx = _indices[0];
    bool is_contiguous = true;

    for (size_t i = 1; i < _indices.size(); ++i) {
        if (_indices[i] != start_idx + i) {
            is_contiguous = false;
            break;
        }
    }

    if (is_contiguous) {
        return DigitalEventStorageCache{
                .time_domain = DigitalEventTimeDomain::TimeFrameIndex,
                .events_ptr = _source->events().data() + start_idx,
                .relative_events_ptr = nullptr,
                .entity_ids_ptr = _source->entityIds().data() + start_idx,
                .cache_size = _indices.size(),
                .is_contiguous = true};
    }

    return DigitalEventStorageCache{};
}

void ViewDigitalEventStorage::_ensureLocalIndices() const {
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

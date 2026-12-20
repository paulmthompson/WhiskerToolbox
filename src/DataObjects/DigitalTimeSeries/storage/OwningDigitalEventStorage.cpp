/**
 * @file OwningDigitalEventStorage.cpp
 * @brief Implementation of owning digital event storage backend.
 */

#include "OwningDigitalEventStorage.hpp"

#include <algorithm>
#include <cassert>
#include <numeric>
#include <stdexcept>

OwningDigitalEventStorage::OwningDigitalEventStorage(std::vector<TimeFrameIndex> events)
    : _events(std::move(events)) {
    _sortEvents();
    _entity_ids.resize(_events.size(), EntityId{0});
}

OwningDigitalEventStorage::OwningDigitalEventStorage(std::vector<TimeFrameIndex> events,
                                                     std::vector<EntityId> entity_ids)
    : _events(std::move(events)),
      _entity_ids(std::move(entity_ids)) {
    if (_events.size() != _entity_ids.size()) {
        throw std::invalid_argument("Events and entity_ids must have same size");
    }
    _sortEventsWithEntityIds();
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
}

bool OwningDigitalEventStorage::addEvent(TimeFrameIndex time, EntityId entity_id) {
    auto it = std::ranges::lower_bound(_events, time);
    if (it != _events.end() && *it == time) {
        return false;
    }

    auto const idx = static_cast<size_t>(std::distance(_events.begin(), it));
    _events.insert(it, time);
    _entity_ids.insert(_entity_ids.begin() + static_cast<std::ptrdiff_t>(idx), entity_id);
    _entity_index.onInsertAt(idx, entity_id, _entity_ids.size());

    return true;
}

bool OwningDigitalEventStorage::removeEvent(TimeFrameIndex time) {
    auto it = std::ranges::lower_bound(_events, time);
    if (it == _events.end() || *it != time) {
        return false;
    }

    auto const idx = static_cast<size_t>(std::distance(_events.begin(), it));

    _events.erase(it);
    _entity_ids.erase(_entity_ids.begin() + static_cast<std::ptrdiff_t>(idx));
    _entity_index.onEraseAt(idx, _entity_ids);

    return true;
}

bool OwningDigitalEventStorage::removeByEntityId(EntityId id) {
    auto const opt_idx = findByEntityIdImpl(id);
    if (!opt_idx.has_value()) {
        return false;
    }

    size_t const idx = *opt_idx;
    _events.erase(_events.begin() + static_cast<std::ptrdiff_t>(idx));
    _entity_ids.erase(_entity_ids.begin() + static_cast<std::ptrdiff_t>(idx));
    _entity_index.onEraseAt(idx, _entity_ids);

    return true;
}

size_t OwningDigitalEventStorage::removeByEntityIds(std::unordered_set<EntityId> const & ids) {
    if (ids.empty() || _events.empty()) {
        return 0;
    }

    size_t const n = _events.size();
    size_t write = 0;
    for (size_t read = 0; read < n; ++read) {
        EntityId const eid = _entity_ids[read];
        if (!eid.isValid() || !ids.contains(eid)) {
            if (write != read) {
                _events[write] = _events[read];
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
    _events.erase(_events.begin() + erase_from, _events.end());
    _entity_ids.erase(_entity_ids.begin() + erase_from, _entity_ids.end());
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
    return removed;
}

size_t OwningDigitalEventStorage::removeBySortedIndices(std::span<size_t const> sorted_indices) {
    if (sorted_indices.empty() || _events.empty()) {
        return 0;
    }

    size_t const n = _events.size();
    size_t write = sorted_indices[0];
    assert(write < n && "OwningDigitalEventStorage::removeBySortedIndices: index out of bounds");
    size_t skip_pos = 1U;

    for (size_t read = write + 1U; read < n; ++read) {
        if (skip_pos < sorted_indices.size() && read == sorted_indices[skip_pos]) {
            assert(sorted_indices[skip_pos] > sorted_indices[skip_pos - 1U] &&
                   "OwningDigitalEventStorage::removeBySortedIndices: indices must be strictly ascending");
            ++skip_pos;
            continue;
        }
        _events[write] = _events[read];
        _entity_ids[write] = _entity_ids[read];
        ++write;
    }
    assert(skip_pos == sorted_indices.size() &&
           "OwningDigitalEventStorage::removeBySortedIndices: out-of-range or unsorted index");

    size_t const removed = n - write;
    auto const erase_from = static_cast<std::ptrdiff_t>(write);
    _events.erase(_events.begin() + erase_from, _events.end());
    _entity_ids.erase(_entity_ids.begin() + erase_from, _entity_ids.end());
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
    return removed;
}

void OwningDigitalEventStorage::clear() {
    _events.clear();
    _entity_ids.clear();
    _entity_index.resetEmpty();
}

void OwningDigitalEventStorage::reserve(size_t capacity) {
    _events.reserve(capacity);
    _entity_ids.reserve(capacity);
}

void OwningDigitalEventStorage::setEntityIds(std::vector<EntityId> ids) {
    if (ids.size() != _events.size()) {
        throw std::invalid_argument("EntityId count must match event count");
    }
    _entity_ids = std::move(ids);
    _entity_index.rebuildMetadataFromSpan(_entity_ids);
}

std::optional<size_t> OwningDigitalEventStorage::findByTimeImpl(TimeFrameIndex time) const {
    auto it = std::ranges::lower_bound(_events, time);
    if (it != _events.end() && *it == time) {
        return static_cast<size_t>(std::distance(_events.begin(), it));
    }
    return std::nullopt;
}

std::optional<size_t> OwningDigitalEventStorage::findByEntityIdImpl(EntityId id) const {
    return _entity_index.find(id, _entity_ids);
}

std::pair<size_t, size_t> OwningDigitalEventStorage::getTimeRangeImpl(TimeFrameIndex start,
                                                                      TimeFrameIndex end) const {
    auto it_start = std::ranges::lower_bound(_events, start);
    auto it_end = std::ranges::upper_bound(_events, end);

    return {static_cast<size_t>(std::distance(_events.begin(), it_start)),
            static_cast<size_t>(std::distance(_events.begin(), it_end))};
}

void OwningDigitalEventStorage::_sortEvents() {
    std::ranges::sort(_events);
    auto [first, last] = std::ranges::unique(_events);
    _events.erase(first, last);
}

void OwningDigitalEventStorage::_sortEventsWithEntityIds() {
    std::vector<size_t> indices(_events.size());
    std::ranges::iota(indices, 0);

    std::ranges::sort(indices, [this](size_t a, size_t b) { return _events[a] < _events[b]; });

    std::vector<TimeFrameIndex> sorted_events;
    sorted_events.reserve(_events.size());
    std::vector<EntityId> sorted_ids;
    sorted_ids.reserve(_entity_ids.size());

    for (size_t idx: indices) {
        // Skip duplicates (same time as last inserted event)
        if (!sorted_events.empty() && sorted_events.back() == _events[idx]) {
            continue;
        }
        sorted_events.push_back(_events[idx]);
        sorted_ids.push_back(_entity_ids[idx]);
    }

    _events = std::move(sorted_events);
    _entity_ids = std::move(sorted_ids);
}

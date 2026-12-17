/**
 * @file Digital_Event_Series.cpp
 * @brief Implementation of DigitalEventSeries with EntityRegistry liveness and ownership sync.
 */

#include "Digital_Event_Series.hpp"

#include "storage/OwningDigitalEventStorage.hpp"
#include "storage/RelativeOwningDigitalEventStorage.hpp"
#include "storage/ViewDigitalEventStorage.hpp"

#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>// std::sort
#include <cassert>

DigitalEventSeries::DigitalEventSeries()
    : _storage(),
      _cached_storage() {
    _cacheOptimizationPointers();
}

DigitalEventSeries::DigitalEventSeries(std::vector<TimeFrameIndex> event_vector) {
    // Use owning storage with the provided events
    _storage = DigitalEventStorageWrapper{
            OwningDigitalEventStorage{std::move(event_vector)}};
    _cacheOptimizationPointers();
}

void DigitalEventSeries::addEvent(TimeFrameIndex const event_time) {
    // Check read-only first so duplicates never trigger a spurious CoW detach
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const) {
        throw std::runtime_error("Cannot add events to view or lazy storage");
    }
    if (owning_const->findByTime(event_time).has_value()) {
        _assertCacheCoherent();
        return;
    }

    auto * owning = _storage.tryGetMutableOwning();

    // Generate EntityId if registry is set (DigitalEventSeries has unique timestamps -> local_index = 0)
    EntityId entity_id{0};
    if (_identity_registry) {
        entity_id = _identity_registry->ensureId(
                _identity_data_key,
                EntityKind::EventEntity,
                event_time,
                0);
    }

    bool const added = owning->addEvent(event_time, entity_id);

    if (added) {
        ++_version;
        _cacheOptimizationPointers();
        notifyObservers();
    }
    _assertCacheCoherent();
}

bool DigitalEventSeries::removeEvent(TimeFrameIndex const event_time) {
    // Check read-only first so missing events never trigger a spurious CoW detach
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const) {
        throw std::runtime_error("Cannot remove events from view or lazy storage");
    }
    auto const idx_opt = owning_const->findByTime(event_time);
    if (!idx_opt.has_value()) {
        _assertCacheCoherent();
        return false;
    }
    EntityId const removed_id = owning_const->getEntityId(*idx_opt);

    auto * owning = _storage.tryGetMutableOwning();
    bool const removed = owning->removeEvent(event_time);

    if (removed) {
        if (_identity_registry && removed_id != EntityId{0}) {
            _identity_registry->markDeleted(removed_id);
        }
        ++_version;
        _cacheOptimizationPointers();
        notifyObservers();
    }
    _assertCacheCoherent();

    return removed;
}

void DigitalEventSeries::addEvent(TimeFrameIndex const event_time, EntityId const entity_id, NotifyObservers const notify) {
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const) {
        throw std::runtime_error("Cannot add events to view or lazy storage");
    }
    if (owning_const->findByTime(event_time).has_value()) {
        _assertCacheCoherent();
        return;
    }

    auto * owning = _storage.tryGetMutableOwning();
    bool const added = owning->addEvent(event_time, entity_id);

    if (added) {
        ++_version;
        _cacheOptimizationPointers();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }
    _assertCacheCoherent();
}

void DigitalEventSeries::clear() {
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const) {
        throw std::runtime_error("Cannot clear view or lazy storage");
    }

    bool const had_events = !owning_const->empty();
    if (had_events) {
        if (_identity_registry) {
            for (size_t i = 0; i < owning_const->size(); ++i) {
                EntityId const eid = owning_const->getEntityId(i);
                if (eid != EntityId{0}) {
                    _identity_registry->markDeleted(eid);
                }
            }
        }
        // Uses DigitalEventStorageWrapper::clear(), which resets shared storage in O(1) without cloning
        _storage.clear();
        ++_version;
    }
    _cacheOptimizationPointers();
    notifyObservers();
}

std::size_t DigitalEventSeries::moveByEntityIds(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    auto const * src_owning_const = _storage.tryGetOwning();
    auto const * dst_owning_const = target._storage.tryGetOwning();
    if (!src_owning_const || !dst_owning_const) {
        throw std::runtime_error("Cannot move events to or from view or lazy storage");
    }
    if (&target == this || entity_ids.empty()) {
        _assertCacheCoherent();
        return 0;
    }

    // Collect events to move, skipping timestamps already occupied in target so colliding
    // events remain intact in source rather than becoming orphaned ghosts.
    struct EventEntry {
        TimeFrameIndex time;
        EntityId id;
    };
    std::vector<EventEntry> to_move;

    for (size_t i = 0; i < src_owning_const->size(); ++i) {
        EntityId const eid = src_owning_const->getEntityId(i);
        if (entity_ids.contains(eid)) {
            TimeFrameIndex const event_time = src_owning_const->getEvent(i);
            if (!dst_owning_const->findByTime(event_time).has_value()) {
                to_move.push_back({event_time, eid});
            }
        }
    }

    if (to_move.empty()) {
        _assertCacheCoherent();
        return 0;
    }

    // Add to target (preserving EntityIds; target detaches at most once for the whole batch)
    for (auto const & entry: to_move) {
        target.addEvent(entry.time, entry.id, NotifyObservers::No);
    }

    // Detach source once for the entire batch, then remove all moved EntityIds and rebind owners
    auto * owning = _storage.tryGetMutableOwning();
    std::string_view const new_owner_key =
            (_identity_registry && target._identity_registry == _identity_registry)
                    ? std::string_view{target._identity_data_key}
                    : std::string_view{};
    for (auto const & entry: to_move) {
        owning->removeByEntityId(entry.id);
        if (_identity_registry && entry.id != EntityId{0}) {
            _identity_registry->rebindOwnerAndIndex(entry.id, new_owner_key, entry.time, 0);
        }
    }
    ++_version;
    _cacheOptimizationPointers();

    if (notify == NotifyObservers::Yes) {
        target.notifyObservers();
        notifyObservers();
    }
    return to_move.size();
}

std::size_t DigitalEventSeries::copyByEntityIds(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    std::size_t count = 0;

    for (size_t i = 0; i < _storage.size(); ++i) {
        EntityId const eid = _storage.getEntityId(i);
        if (entity_ids.contains(eid)) {
            // Use addEvent (without EntityId) so target generates new EntityIds
            target.addEvent(_storage.getEvent(i));
            ++count;
        }
    }

    if (notify == NotifyObservers::Yes && count > 0) {
        target.notifyObservers();
    }
    return count;
}

std::size_t DigitalEventSeries::deleteByEntityIds(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    if (!_storage.tryGetOwning()) {
        throw std::runtime_error("Cannot delete events from view or lazy storage");
    }

    // Collect EntityIds to delete (avoid modifying while iterating)
    std::vector<EntityId> to_delete;
    for (size_t i = 0; i < _storage.size(); ++i) {
        EntityId const eid = _storage.getEntityId(i);
        if (entity_ids.contains(eid)) {
            to_delete.push_back(eid);
        }
    }

    if (to_delete.empty()) {
        _assertCacheCoherent();
        return 0;
    }

    // Detach once for the entire batch, then remove all matched EntityIds in place
    auto * owning = _storage.tryGetMutableOwning();
    for (auto const & eid: to_delete) {
        owning->removeByEntityId(eid);
        if (_identity_registry) {
            _identity_registry->markDeleted(eid);
        }
    }
    ++_version;
    _cacheOptimizationPointers();

    if (notify == NotifyObservers::Yes) {
        notifyObservers();
    }
    return to_delete.size();
}

void DigitalEventSeries::_cacheOptimizationPointers() {
    _cached_storage = _storage.tryGetCache();
    _assertCacheCoherent();
}

void DigitalEventSeries::_assertCacheCoherent() const {
#ifndef NDEBUG
    auto const fresh = _storage.tryGetCache();
    assert(_cached_storage.is_contiguous == fresh.is_contiguous &&
           "DigitalEventSeries: cached contiguity diverged from _storage");
    assert(_cached_storage.cache_size == fresh.cache_size &&
           "DigitalEventSeries: cached size diverged from _storage");
    assert(_cached_storage.events_ptr == fresh.events_ptr &&
           "DigitalEventSeries: cached events_ptr diverged (missing _cacheOptimizationPointers?)");
    assert(_cached_storage.relative_events_ptr == fresh.relative_events_ptr &&
           "DigitalEventSeries: cached relative_events_ptr diverged");
    assert(_cached_storage.entity_ids_ptr == fresh.entity_ids_ptr &&
           "DigitalEventSeries: cached entity_ids_ptr diverged");
#endif
}

void DigitalEventSeries::rebuildAllEntityIds() {
    if (storesRelativeTimes()) {
        return;
    }

    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const || owning_const->empty()) {
        return;
    }

    auto * owning = _storage.tryGetMutableOwning();

    if (!_identity_registry) {
        // Clear all entity IDs to zero
        std::vector<EntityId> zero_ids(owning->size(), EntityId{0});
        owning->setEntityIds(std::move(zero_ids));
        ++_version;
        _cacheOptimizationPointers();
        return;
    }

    std::vector<EntityId> new_ids;
    new_ids.reserve(owning->size());

    for (size_t i = 0; i < owning->size(); ++i) {
        EntityId const id = _identity_registry->ensureId(
                _identity_data_key,
                EntityKind::EventEntity,
                owning->getEvent(i),
                0);
        new_ids.push_back(id);
    }

    owning->setEntityIds(std::move(new_ids));
    ++_version;
    _cacheOptimizationPointers();
}

// ========== Relative Factory Method ==========

std::shared_ptr<DigitalEventSeries> DigitalEventSeries::createFromRelativeClockTicks(
        std::vector<ClockTicks> events,
        std::vector<EntityId> entity_ids) {
    auto result = std::make_shared<DigitalEventSeries>();
    if (entity_ids.empty()) {
        result->_storage = DigitalEventStorageWrapper{
                RelativeOwningDigitalEventStorage{std::move(events)}};
    } else {
        result->_storage = DigitalEventStorageWrapper{
                RelativeOwningDigitalEventStorage{std::move(events), std::move(entity_ids)}};
    }
    result->_cacheOptimizationPointers();
    return result;
}

// ========== View Factory Methods ==========

std::shared_ptr<DigitalEventSeries> DigitalEventSeries::createView(
        std::shared_ptr<DigitalEventSeries const> const & source,
        TimeFrameIndex start,
        TimeFrameIndex end) {
    // View-of-a-view: intersect with parent view's active subset while staying flat (depth 1)
    if (auto const * parent_view = source->_storage.tryGet<ViewDigitalEventStorage>()) {
        auto shared_storage = parent_view->source();
        auto view_storage = ViewDigitalEventStorage{shared_storage};

        if (parent_view->isContiguousRange()) {
            if (start > end) {
                view_storage.setContiguousRange(0, 0);
            } else {
                auto const [src_start, src_end] = shared_storage->getTimeRange(start, end);
                size_t const clamped_start = std::clamp(src_start, parent_view->rangeStart(), parent_view->rangeEnd());
                size_t const clamped_end = std::clamp(src_end, parent_view->rangeStart(), parent_view->rangeEnd());
                if (clamped_start >= clamped_end) {
                    view_storage.setContiguousRange(0, 0);
                } else {
                    view_storage.setContiguousRange(clamped_start, clamped_end);
                }
            }
        } else {
            std::vector<size_t> filtered_indices;
            if (start <= end) {
                auto const [local_start, local_end] = parent_view->getTimeRange(start, end);
                auto const & parent_indices = parent_view->indices();
                filtered_indices.reserve(local_end - local_start);
                for (size_t i = local_start; i < local_end; ++i) {
                    filtered_indices.push_back(parent_indices[i]);
                }
            }
            view_storage.setIndices(std::move(filtered_indices));
        }

        auto result = std::make_shared<DigitalEventSeries>();
        result->_storage = DigitalEventStorageWrapper{std::move(view_storage)};
        result->_time_frame = source->_time_frame;
        result->_cacheOptimizationPointers();
        return result;
    }

    // Get shared owning storage from source (zero-copy)
    auto shared_storage = source->_storage.getSharedOwningStorage();
    if (!shared_storage) {
        // Source is lazy storage - materialize first
        auto materialized = source->materialize();
        return createView(materialized, start, end);
    }

    // Create view storage referencing the shared source (no copy!)
    auto view_storage = ViewDigitalEventStorage{std::move(shared_storage)};
    view_storage.filterByTimeRange(start, end);

    auto result = std::make_shared<DigitalEventSeries>();
    result->_storage = DigitalEventStorageWrapper{std::move(view_storage)};
    result->_time_frame = source->_time_frame;
    result->_cacheOptimizationPointers();

    return result;
}

std::shared_ptr<DigitalEventSeries> DigitalEventSeries::createView(
        std::shared_ptr<DigitalEventSeries const> const & source,
        std::unordered_set<EntityId> const & entity_ids) {
    // View-of-a-view: intersect with parent view's active subset while staying flat (depth 1)
    if (auto const * parent_view = source->_storage.tryGet<ViewDigitalEventStorage>()) {
        auto shared_storage = parent_view->source();
        std::vector<size_t> filtered_indices;

        if (parent_view->isContiguousRange()) {
            for (size_t i = parent_view->rangeStart(); i < parent_view->rangeEnd(); ++i) {
                if (entity_ids.contains(shared_storage->getEntityId(i))) {
                    filtered_indices.push_back(i);
                }
            }
        } else {
            for (size_t const src_idx: parent_view->indices()) {
                if (entity_ids.contains(shared_storage->getEntityId(src_idx))) {
                    filtered_indices.push_back(src_idx);
                }
            }
        }

        auto view_storage = ViewDigitalEventStorage{std::move(shared_storage)};
        view_storage.setIndices(std::move(filtered_indices));

        auto result = std::make_shared<DigitalEventSeries>();
        result->_storage = DigitalEventStorageWrapper{std::move(view_storage)};
        result->_time_frame = source->_time_frame;
        result->_cacheOptimizationPointers();
        return result;
    }

    // Get shared owning storage from source (zero-copy)
    auto shared_storage = source->_storage.getSharedOwningStorage();
    if (!shared_storage) {
        // Source is lazy storage - materialize first
        auto materialized = source->materialize();
        return createView(materialized, entity_ids);
    }

    // Create view storage referencing the shared source (no copy!)
    auto view_storage = ViewDigitalEventStorage{std::move(shared_storage)};
    view_storage.filterByEntityIds(entity_ids);

    auto result = std::make_shared<DigitalEventSeries>();
    result->_storage = DigitalEventStorageWrapper{std::move(view_storage)};
    result->_time_frame = source->_time_frame;
    result->_cacheOptimizationPointers();

    return result;
}

std::shared_ptr<DigitalEventSeries const> DigitalEventSeries::createFullView(
        std::shared_ptr<DigitalEventSeries const> const & source) {
    if (!source) {
        return nullptr;
    }
    if (source->isView()) {
        return source;
    }

    auto shared_storage = source->_storage.getSharedOwningStorage();
    if (!shared_storage) {
        // Lazy or relative storage: materialize into an independent snapshot
        return source->materialize();
    }

    auto view_storage = ViewDigitalEventStorage{std::move(shared_storage)};
    view_storage.setAllIndices();

    auto result = std::make_shared<DigitalEventSeries>();
    result->_storage = DigitalEventStorageWrapper{std::move(view_storage)};
    result->_time_frame = source->_time_frame;
    result->_cacheOptimizationPointers();
    return result;
}

std::shared_ptr<DigitalEventSeries> DigitalEventSeries::materialize() const {
    if (storesRelativeTimes()) {
        std::vector<ClockTicks> events;
        std::vector<EntityId> entity_ids;

        events.reserve(_storage.size());
        entity_ids.reserve(_storage.size());

        for (size_t i = 0; i < _storage.size(); ++i) {
            events.push_back(_storage.getRelativeEvent(i));
            entity_ids.push_back(_storage.getEntityId(i));
        }

        return createFromRelativeClockTicks(std::move(events), std::move(entity_ids));
    }

    std::vector<TimeFrameIndex> events;
    std::vector<EntityId> entity_ids;

    events.reserve(_storage.size());
    entity_ids.reserve(_storage.size());

    for (size_t i = 0; i < _storage.size(); ++i) {
        events.push_back(_storage.getEvent(i));
        entity_ids.push_back(_storage.getEntityId(i));
    }

    auto result = std::make_shared<DigitalEventSeries>();
    result->_storage = DigitalEventStorageWrapper{
            OwningDigitalEventStorage{std::move(events), std::move(entity_ids)}};
    result->_time_frame = _time_frame;
    result->_cacheOptimizationPointers();

    return result;
}

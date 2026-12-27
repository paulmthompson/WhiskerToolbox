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

DigitalEventSeries::DigitalEventSeries(std::vector<TimeFrameIndex> event_vector,
                                       std::vector<EntityId> entity_ids) {
    _storage = DigitalEventStorageWrapper{
            OwningDigitalEventStorage{std::move(event_vector), std::move(entity_ids)}};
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

    // Generate EntityId if bound to an EntityRegistry
    EntityId entity_id{0};
    if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
        entity_id = reg->mintElementId(_identity.container_id, EntityKind::EventEntity);
    }

    bool const added = owning->addEvent(event_time, entity_id);

    if (added) {
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
    }
    _assertCacheCoherent();
}

void DigitalEventSeries::addEvent(ClockTicks const time, ClockLookupMode const mode) {
    if (!_storage.tryGetOwning()) {
        throw std::runtime_error("Cannot add events to view, lazy, or relative storage");
    }
    auto const resolved = _resolveClockTicks(time, mode);
    if (!resolved.has_value()) {
        return;
    }
    addEvent(*resolved);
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
        if (removed_id != EntityId{0}) {
            if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
                reg->markDeleted(removed_id);
            }
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
    }
    _assertCacheCoherent();

    return removed;
}

bool DigitalEventSeries::removeEvent(ClockTicks const time, ClockLookupMode const mode) {
    if (!_storage.tryGetOwning()) {
        throw std::runtime_error("Cannot remove events from view, lazy, or relative storage");
    }
    auto const resolved = _resolveClockTicks(time, mode);
    if (!resolved.has_value()) {
        return false;
    }
    return removeEvent(*resolved);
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
        _identity.bumpVersion();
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
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            reg->markDeletedBatch(owning_const->entityIdsSpan(), NotifyObservers::No);
        }
        // Uses DigitalEventStorageWrapper::clear(), which resets shared storage in O(1) without cloning
        _storage.clear();
        _identity.bumpVersion();
    }
    _cacheOptimizationPointers();
    notifyObservers();
}

std::size_t DigitalEventSeries::moveByEntityIds(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    return _moveByEntityIdsImpl(target, entity_ids, notify, /*build_receipt=*/false, nullptr)
            .moved_count;
}

Neuralyzer::Entity::Lineage::TransferReceipt DigitalEventSeries::moveByEntityIdsWithReceipt(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        std::unordered_set<EntityId> * const out_moved_ids) {
    return _moveByEntityIdsImpl(
            target, entity_ids, notify, /*build_receipt=*/true, out_moved_ids);
}

std::size_t DigitalEventSeries::moveByEntityIdsAtTimes(
        DigitalEventSeries & target,
        std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
        NotifyObservers const notify) {
    return _moveByEntityIdsAtTimesImpl(
                   target, target_times_by_id, notify, /*build_receipt=*/false, nullptr)
            .moved_count;
}

Neuralyzer::Entity::Lineage::TransferReceipt DigitalEventSeries::moveByEntityIdsAtTimesWithReceipt(
        DigitalEventSeries & target,
        std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
        NotifyObservers const notify,
        std::unordered_set<EntityId> * const out_moved_ids) {
    return _moveByEntityIdsAtTimesImpl(
            target, target_times_by_id, notify, /*build_receipt=*/true, out_moved_ids);
}

Neuralyzer::Entity::Lineage::TransferReceipt DigitalEventSeries::_moveByEntityIdsImpl(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        bool const build_receipt,
        std::unordered_set<EntityId> * const out_moved_ids) {
    if (out_moved_ids != nullptr) {
        out_moved_ids->clear();
    }
    auto const * src_owning_const = _storage.tryGetOwning();
    auto const * dst_owning_const = target._storage.tryGetOwning();
    if (!src_owning_const || !dst_owning_const) {
        throw std::runtime_error("Cannot move events to or from view or lazy storage");
    }
    std::size_t const n_src_before = src_owning_const->size();
    std::size_t const n_dst_before = dst_owning_const->size();
    if (&target == this || entity_ids.empty() || n_src_before == 0U) {
        _assertCacheCoherent();
        return {};
    }

    struct EventMoveEntry {
        size_t src_idx;
        TimeFrameIndex dst_time;
        size_t dst_cut;
        EntityId id;
    };
    std::vector<EventMoveEntry> to_move;
    std::span<TimeFrameIndex const> const dst_events_before = dst_owning_const->eventsSpan();

    for (size_t i = 0; i < n_src_before; ++i) {
        EntityId const eid = src_owning_const->getEntityId(i);
        if (eid.isValid() && entity_ids.contains(eid)) {
            TimeFrameIndex const event_time = src_owning_const->getEvent(i);
            auto const lb = std::ranges::lower_bound(dst_events_before, event_time);
            if (lb == dst_events_before.end() || *lb != event_time) {
                to_move.push_back(EventMoveEntry{
                        .src_idx = i,
                        .dst_time = event_time,
                        .dst_cut = static_cast<size_t>(lb - dst_events_before.begin()),
                        .id = eid});
            }
        }
    }

    if (to_move.empty()) {
        _assertCacheCoherent();
        return {};
    }

    std::size_t const moved_count = to_move.size();
    std::vector<size_t> moved_src_indices;
    moved_src_indices.reserve(moved_count);
    std::vector<EntityId> moved_ids;
    moved_ids.reserve(moved_count);

    auto * dst_owning = target._storage.tryGetMutableOwning();
    assert(dst_owning != nullptr);
    for (EventMoveEntry const & entry: to_move) {
        bool const added = dst_owning->addEvent(entry.dst_time, entry.id);
        assert(added);
        (void) added;
        moved_src_indices.push_back(entry.src_idx);
        moved_ids.push_back(entry.id);
        if (out_moved_ids != nullptr) {
            out_moved_ids->insert(entry.id);
        }
    }
    target._identity.bumpVersion();
    target._cacheOptimizationPointers();

    for (std::size_t m = 0U; m < moved_count; ++m) {
        assert(target._storage.getEvent(to_move[m].dst_cut + m) == to_move[m].dst_time);
        assert(target._storage.getEntityId(to_move[m].dst_cut + m) == to_move[m].id);
    }

    auto * src_owning = _storage.tryGetMutableOwning();
    src_owning->removeBySortedIndices(moved_src_indices);

    LockedEntityRegistry const src_reg = acquireContainerRegistry(_identity);
    LockedEntityRegistry const dst_reg = acquireContainerRegistry(target._identity);
    if (dst_reg && target.containerId().isValid()) {
        if (src_reg && src_reg.get() != dst_reg.get()) {
            src_reg->rebindOwners(moved_ids, EntityId{0});
        }
        dst_reg->rebindOwners(moved_ids, target.containerId());
    } else if (src_reg) {
        src_reg->rebindOwners(moved_ids, EntityId{0});
    }
    _identity.bumpVersion();
    _cacheOptimizationPointers();

    if (notify == NotifyObservers::Yes) {
        target.notifyObservers();
        notifyObservers();
    }

    if (!build_receipt) {
        return Neuralyzer::Entity::Lineage::TransferReceipt{.moved_count = moved_count};
    }

    std::vector<std::size_t> dst_cuts;
    std::vector<std::size_t> src_idx_by_cut;
    dst_cuts.reserve(moved_count);
    src_idx_by_cut.reserve(moved_count);
    for (EventMoveEntry const & entry: to_move) {
        dst_cuts.push_back(entry.dst_cut);
        src_idx_by_cut.push_back(entry.src_idx);
    }
    return Neuralyzer::Entity::Lineage::TransferReceipt::fromSortedInsertCuts(
            n_src_before, moved_src_indices, n_dst_before, dst_cuts, src_idx_by_cut);
}

Neuralyzer::Entity::Lineage::TransferReceipt DigitalEventSeries::_moveByEntityIdsAtTimesImpl(
        DigitalEventSeries & target,
        std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
        NotifyObservers const notify,
        bool const build_receipt,
        std::unordered_set<EntityId> * const out_moved_ids) {
    if (out_moved_ids != nullptr) {
        out_moved_ids->clear();
    }
    auto const * src_owning_const = _storage.tryGetOwning();
    auto const * dst_owning_const = target._storage.tryGetOwning();
    if (!src_owning_const || !dst_owning_const) {
        throw std::runtime_error("Cannot move events to or from view or lazy storage");
    }
    std::size_t const n_src_before = src_owning_const->size();
    std::size_t const n_dst_before = dst_owning_const->size();
    if (&target == this || target_times_by_id.empty() || n_src_before == 0U) {
        _assertCacheCoherent();
        return {};
    }

    struct EventMoveEntry {
        size_t src_idx;
        TimeFrameIndex dst_time;
        size_t dst_cut;
        EntityId id;
    };
    std::vector<EventMoveEntry> to_move;
    std::unordered_set<TimeFrameIndex> claimed_dst_times;
    std::span<TimeFrameIndex const> const dst_events_before = dst_owning_const->eventsSpan();

    for (size_t i = 0; i < n_src_before; ++i) {
        EntityId const eid = src_owning_const->getEntityId(i);
        if (!eid.isValid()) {
            continue;
        }
        auto const map_it = target_times_by_id.find(eid);
        if (map_it != target_times_by_id.end()) {
            TimeFrameIndex const dst_time = map_it->second;
            auto const lb = std::ranges::lower_bound(dst_events_before, dst_time);
            if ((lb == dst_events_before.end() || *lb != dst_time) &&
                claimed_dst_times.insert(dst_time).second) {
                to_move.push_back(EventMoveEntry{
                        .src_idx = i,
                        .dst_time = dst_time,
                        .dst_cut = static_cast<size_t>(lb - dst_events_before.begin()),
                        .id = eid});
            }
        }
    }

    if (to_move.empty()) {
        _assertCacheCoherent();
        return {};
    }

    std::size_t const moved_count = to_move.size();
    std::vector<size_t> moved_src_indices;
    moved_src_indices.reserve(moved_count);
    std::vector<EntityId> moved_ids;
    moved_ids.reserve(moved_count);
    for (EventMoveEntry const & entry: to_move) {
        moved_src_indices.push_back(entry.src_idx);
        moved_ids.push_back(entry.id);
        if (out_moved_ids != nullptr) {
            out_moved_ids->insert(entry.id);
        }
    }

    std::ranges::sort(to_move, {}, &EventMoveEntry::dst_time);

    auto * dst_owning = target._storage.tryGetMutableOwning();
    assert(dst_owning != nullptr);
    for (EventMoveEntry const & entry: to_move) {
        bool const added = dst_owning->addEvent(entry.dst_time, entry.id);
        assert(added);
        (void) added;
    }
    target._identity.bumpVersion();
    target._cacheOptimizationPointers();

    for (std::size_t m = 0U; m < moved_count; ++m) {
        assert(target._storage.getEvent(to_move[m].dst_cut + m) == to_move[m].dst_time);
        assert(target._storage.getEntityId(to_move[m].dst_cut + m) == to_move[m].id);
    }

    auto * src_owning = _storage.tryGetMutableOwning();
    src_owning->removeBySortedIndices(moved_src_indices);

    LockedEntityRegistry const src_reg = acquireContainerRegistry(_identity);
    LockedEntityRegistry const dst_reg = acquireContainerRegistry(target._identity);
    if (dst_reg && target.containerId().isValid()) {
        if (src_reg && src_reg.get() != dst_reg.get()) {
            src_reg->rebindOwners(moved_ids, EntityId{0});
        }
        dst_reg->rebindOwners(moved_ids, target.containerId());
    } else if (src_reg) {
        src_reg->rebindOwners(moved_ids, EntityId{0});
    }
    _identity.bumpVersion();
    _cacheOptimizationPointers();

    if (notify == NotifyObservers::Yes) {
        target.notifyObservers();
        notifyObservers();
    }

    if (!build_receipt) {
        return Neuralyzer::Entity::Lineage::TransferReceipt{.moved_count = moved_count};
    }

    std::vector<std::size_t> dst_cuts;
    std::vector<std::size_t> src_idx_by_cut;
    dst_cuts.reserve(moved_count);
    src_idx_by_cut.reserve(moved_count);
    for (EventMoveEntry const & entry: to_move) {
        dst_cuts.push_back(entry.dst_cut);
        src_idx_by_cut.push_back(entry.src_idx);
    }
    return Neuralyzer::Entity::Lineage::TransferReceipt::fromSortedInsertCuts(
            n_src_before, moved_src_indices, n_dst_before, dst_cuts, src_idx_by_cut);
}

std::size_t DigitalEventSeries::copyByEntityIds(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    return _copyByEntityIdsImpl(
                   target, entity_ids, notify, nullptr, nullptr, /*build_receipt=*/false, nullptr)
            .first;
}

Neuralyzer::Entity::Lineage::CopyReceipt DigitalEventSeries::copyByEntityIdsWithReceipt(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        TimeFrame const * const src_time_frame,
        TimeFrame const * const dst_time_frame,
        std::unordered_set<EntityId> * const out_minted_dst_ids) const {
    return _copyByEntityIdsImpl(
                   target,
                   entity_ids,
                   notify,
                   src_time_frame,
                   dst_time_frame,
                   /*build_receipt=*/true,
                   out_minted_dst_ids)
            .second;
}

std::pair<std::size_t, Neuralyzer::Entity::Lineage::CopyReceipt>
DigitalEventSeries::_copyByEntityIdsImpl(
        DigitalEventSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        TimeFrame const * const src_time_frame,
        TimeFrame const * const dst_time_frame,
        bool const build_receipt,
        std::unordered_set<EntityId> * const out_minted_dst_ids) const {
    if (out_minted_dst_ids != nullptr) {
        out_minted_dst_ids->clear();
    }
    if (storesRelativeTimes()) {
        throw std::runtime_error("Cannot copy events from relative-time storage");
    }
    auto const * dst_owning_const = target._storage.tryGetOwning();
    if (!dst_owning_const) {
        throw std::runtime_error(
                "Cannot copy events into view, lazy, or relative-time storage");
    }
    std::size_t const n_src = _storage.size();
    std::size_t const n_dst_before = dst_owning_const->size();
    if (entity_ids.empty() || n_src == 0U) {
        return {0U, {}};
    }

    bool const convert_clock =
            (src_time_frame != nullptr && dst_time_frame != nullptr &&
             src_time_frame != dst_time_frame);

    struct StagedEventCopy {
        std::size_t src_idx;
        TimeFrameIndex dst_time;
        std::size_t dst_cut;
    };
    std::vector<StagedEventCopy> staged;
    std::unordered_set<TimeFrameIndex> claimed_dst_times;
    std::span<TimeFrameIndex const> const dst_events_before = dst_owning_const->eventsSpan();
    std::size_t matched_count = 0U;

    // Reads _storage directly across Owning, View, and Lazy backends with zero materialize() copies
    for (std::size_t s = 0U; s < n_src; ++s) {
        EntityId const eid = _storage.getEntityId(s);
        if (entity_ids.contains(eid)) {
            ++matched_count;
            TimeFrameIndex const raw_t = _storage.getEvent(s);
            TimeFrameIndex const dst_t =
                    convert_clock
                            ? convert_time_index(raw_t, src_time_frame, dst_time_frame)
                            : raw_t;
            auto const lb = std::ranges::lower_bound(dst_events_before, dst_t);
            if ((lb == dst_events_before.end() || *lb != dst_t) &&
                claimed_dst_times.insert(dst_t).second) {
                staged.push_back(StagedEventCopy{
                        .src_idx = s,
                        .dst_time = dst_t,
                        .dst_cut = static_cast<std::size_t>(lb - dst_events_before.begin())});
            }
        }
    }

    if (staged.empty()) {
        if (notify == NotifyObservers::Yes && matched_count > 0U) {
            target.notifyObservers();
        }
        return {matched_count, {}};
    }

    std::ranges::sort(staged, {}, &StagedEventCopy::dst_time);
    std::size_t const copied_count = staged.size();

    std::vector<EntityId> minted_ids(copied_count, EntityId{0});
    if (LockedEntityRegistry const dst_reg = acquireContainerRegistry(target._identity)) {
        dst_reg->mintElementIds(
                target._identity.container_id, EntityKind::EventEntity, minted_ids);
    }
    if (out_minted_dst_ids != nullptr) {
        for (EntityId const eid: minted_ids) {
            if (eid.isValid()) {
                out_minted_dst_ids->insert(eid);
            }
        }
    }

    auto * dst_owning = target._storage.tryGetMutableOwning();
    assert(dst_owning != nullptr);
    for (std::size_t m = 0U; m < copied_count; ++m) {
        bool const added = dst_owning->addEvent(staged[m].dst_time, minted_ids[m]);
        assert(added);
        (void) added;
    }
    target._identity.bumpVersion();
    target._cacheOptimizationPointers();

    for (std::size_t m = 0U; m < copied_count; ++m) {
        assert(target._storage.getEvent(staged[m].dst_cut + m) == staged[m].dst_time);
        assert(target._storage.getEntityId(staged[m].dst_cut + m) == minted_ids[m]);
    }

    if (notify == NotifyObservers::Yes) {
        target.notifyObservers();
    }

    if (!build_receipt) {
        return {matched_count,
                Neuralyzer::Entity::Lineage::CopyReceipt{.copied_count = copied_count}};
    }

    std::vector<std::size_t> dst_cuts;
    std::vector<std::size_t> src_idx_by_cut;
    dst_cuts.reserve(copied_count);
    src_idx_by_cut.reserve(copied_count);
    for (StagedEventCopy const & entry: staged) {
        dst_cuts.push_back(entry.dst_cut);
        src_idx_by_cut.push_back(entry.src_idx);
    }
    return {matched_count,
            Neuralyzer::Entity::Lineage::CopyReceipt::fromSortedInsertCuts(
                    n_dst_before, dst_cuts, src_idx_by_cut)};
}

std::optional<Neuralyzer::Entity::Lineage::PiecewiseRunMap>
DigitalEventSeries::addEventsWithReceipt(
        std::span<TimeFrameIndex const> const event_times,
        NotifyObservers const notify) {
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const) {
        throw std::runtime_error(
                "Cannot add events to view, lazy, or relative-time storage");
    }
    if (event_times.empty()) {
        return std::nullopt;
    }

    std::size_t const n_before = owning_const->size();
    std::span<TimeFrameIndex const> const existing = owning_const->eventsSpan();

    std::vector<TimeFrameIndex> sorted_new(event_times.begin(), event_times.end());
    std::ranges::sort(sorted_new);
    sorted_new.erase(std::ranges::unique(sorted_new).begin(), sorted_new.end());

    std::vector<TimeFrameIndex> filtered_times;
    std::vector<std::size_t> dst_cuts;
    for (TimeFrameIndex const t: sorted_new) {
        auto const lb = std::ranges::lower_bound(existing, t);
        if (lb == existing.end() || *lb != t) {
            filtered_times.push_back(t);
            dst_cuts.push_back(static_cast<std::size_t>(lb - existing.begin()));
        }
    }
    if (filtered_times.empty()) {
        return std::nullopt;
    }

    std::size_t const k = filtered_times.size();
    std::vector<EntityId> minted_ids(k, EntityId{0});
    if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
        reg->mintElementIds(_identity.container_id, EntityKind::EventEntity, minted_ids);
    }

    auto * owning = _storage.tryGetMutableOwning();
    assert(owning != nullptr);
    for (std::size_t m = 0U; m < k; ++m) {
        bool const added = owning->addEvent(filtered_times[m], minted_ids[m]);
        assert(added);
        (void) added;
    }
    _identity.bumpVersion();
    _cacheOptimizationPointers();

    for (std::size_t m = 0U; m < k; ++m) {
        assert(_storage.getEvent(dst_cuts[m] + m) == filtered_times[m]);
        assert(_storage.getEntityId(dst_cuts[m] + m) == minted_ids[m]);
    }

    if (notify == NotifyObservers::Yes) {
        notifyObservers();
    }
    return Neuralyzer::Entity::Lineage::CopyReceipt::retainedRunsFromSortedInsertCuts(
            n_before, dst_cuts);
}

std::size_t DigitalEventSeries::deleteByEntityIds(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    return _deleteByEntityIdsImpl(entity_ids, notify, /*build_receipt=*/false).removed_count;
}

Neuralyzer::Entity::Lineage::RemovalReceipt DigitalEventSeries::deleteByEntityIdsWithReceipt(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    return _deleteByEntityIdsImpl(entity_ids, notify, /*build_receipt=*/true);
}

Neuralyzer::Entity::Lineage::RemovalReceipt DigitalEventSeries::_deleteByEntityIdsImpl(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        bool const build_receipt) {
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const) {
        throw std::runtime_error("Cannot delete events from view or lazy storage");
    }
    std::size_t const n_before = owning_const->size();
    if (entity_ids.empty() || n_before == 0U) {
        _assertCacheCoherent();
        return {};
    }

    // Collect matching sorted indices and EntityIds read-only so zero-match calls never trigger CoW detach
    std::vector<size_t> indices_to_delete;
    std::vector<EntityId> to_delete;
    for (size_t i = 0; i < n_before; ++i) {
        EntityId const eid = owning_const->getEntityId(i);
        if (eid.isValid() && entity_ids.contains(eid)) {
            indices_to_delete.push_back(i);
            to_delete.push_back(eid);
        }
    }

    if (to_delete.empty()) {
        _assertCacheCoherent();
        return {};
    }

    // Detach once for the entire batch, then compact in a single O(n) pass
    auto * owning = _storage.tryGetMutableOwning();
    std::size_t const removed = owning->removeBySortedIndices(indices_to_delete);
    if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
        reg->markDeletedBatch(to_delete, NotifyObservers::No);
    }
    _identity.bumpVersion();
    _cacheOptimizationPointers();

    if (notify == NotifyObservers::Yes) {
        notifyObservers();
    }

    Neuralyzer::Entity::Lineage::RemovalReceipt receipt;
    receipt.removed_count = removed;
    if (build_receipt) {
        receipt.survivors =
                Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1::fromErasedIndices(
                        n_before, indices_to_delete);
    }
    return receipt;
}

std::optional<TimeFrameIndex> DigitalEventSeries::findTimeByEntityId(EntityId entity_id) const {
    if (!entity_id.isValid() || storesRelativeTimes()) {
        return std::nullopt;
    }
    if (auto const idx = _storage.findByEntityId(entity_id)) {
        return _storage.getEvent(*idx);
    }
    return std::nullopt;
}

std::optional<ClockTicks> DigitalEventSeries::getEventByEntityId(EntityId entity_id) const {
    if (!entity_id.isValid()) {
        return std::nullopt;
    }
    auto const idx = _storage.findByEntityId(entity_id);
    if (!idx.has_value()) {
        return std::nullopt;
    }
    if (storesRelativeTimes()) {
        return _storage.getRelativeEvent(*idx);
    }
    if (!_time_frame) {
        return std::nullopt;
    }
    return _time_frame->getTimeAtIndex(_storage.getEvent(*idx));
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

void DigitalEventSeries::setIdentityContext(std::string const & data_key, EntityRegistry * registry) {
    if (registry == nullptr) {
        _identity.unbindPreservingVersion();
        return;
    }
    EntityId const clock_id = _time_frame ? _time_frame->containerId() : EntityId{0};
    EntityId const cid = registry->registerContainer(
            data_key,
            DataTraits::dm_data_type,
            clock_id,
            NotifyObservers::No,
            _identity.edit_version);
    bindContainerIdentityToRawRegistry(_identity, registry, cid, false);
}

void DigitalEventSeries::bindContainerIdentity(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        std::uint32_t synced_version) noexcept {
    bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
}

FreshContainerBindResult DigitalEventSeries::tryBindFreshContainer(
        std::shared_ptr<EntityRegistry> const & registry,
        FreshContainerBindRequest const & request) {
    if (!registry) {
        return {};
    }

    EntityId const preview_cid =
            (_identity.owns_detached_preview_slot && _identity.container_id.isValid())
                    ? _identity.container_id
                    : EntityId{0};

    auto const * owning_const = storesRelativeTimes() ? nullptr : _storage.tryGetOwning();
    if (!owning_const || owning_const->empty()) {
        FreshContainerBindResult const res = registry->tryRegisterFreshContainer(
                request,
                DataTraits::dm_data_type,
                _identity.edit_version,
                preview_cid,
                false,
                EntityKind::EventEntity,
                {},
                NotifyObservers::No);
        if (res.status == FreshContainerBindStatus::RegisteredFresh) {
            bindContainerIdentityToRegistry(
                    _identity, registry, res.container_id, false, res.synced_version);
        }
        return res;
    }

    std::vector<EntityId> new_ids(owning_const->size(), EntityId{0});
    std::uint32_t const target_version = _identity.edit_version + 1U;
    FreshContainerBindResult const res = registry->tryRegisterFreshContainer(
            request,
            DataTraits::dm_data_type,
            target_version,
            preview_cid,
            true,
            EntityKind::EventEntity,
            new_ids,
            NotifyObservers::No);
    if (res.status == FreshContainerBindStatus::RegisteredFresh) {
        auto * owning = _storage.tryGetMutableOwning();
        owning->setEntityIds(std::move(new_ids));
        _cacheOptimizationPointers();
        bindContainerIdentityToRegistry(
                _identity, registry, res.container_id, false, res.synced_version);
    }
    return res;
}

void DigitalEventSeries::assignRevisionEntityIds(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        std::uint32_t synced_version,
        std::vector<EntityId> assigned_ids) {
    auto * owning = _storage.tryGetMutableOwning();
    if (owning != nullptr) {
        assert(assigned_ids.size() == owning->size());
        owning->setEntityIds(std::move(assigned_ids));
        _cacheOptimizationPointers();
    }
    bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
}

std::span<TimeFrameIndex const> DigitalEventSeries::owningEventsSpan() const noexcept {
    if (auto const * owning = _storage.tryGetOwning()) {
        return owning->eventsSpan();
    }
    return {};
}

std::span<EntityId const> DigitalEventSeries::owningEntityIdsSpan() const noexcept {
    if (auto const * owning = _storage.tryGetOwning()) {
        return owning->entityIdsSpan();
    }
    return {};
}

EntityId DigitalEventSeries::bindAndRebuildEntityIds(
        std::string_view data_key,
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId clock_entity_id) {
    if (!registry) {
        _identity.unbindPreservingVersion();
        return EntityId{0};
    }

    auto const * owning_const = storesRelativeTimes() ? nullptr : _storage.tryGetOwning();
    if (!owning_const || owning_const->empty()) {
        EntityId const cid = registry->registerContainer(
                data_key,
                DataTraits::dm_data_type,
                clock_entity_id,
                NotifyObservers::No,
                _identity.edit_version);
        bindContainerIdentityToRegistry(_identity, registry, cid, false);
        return cid;
    }

    auto * owning = _storage.tryGetMutableOwning();
    std::vector<EntityId> new_ids(owning->size(), EntityId{0});
    ++_identity.edit_version;
    EntityId const cid = registry->registerContainerWithElements(
            data_key,
            DataTraits::dm_data_type,
            clock_entity_id,
            _identity.edit_version,
            EntityKind::EventEntity,
            new_ids,
            NotifyObservers::No);
    owning->setEntityIds(std::move(new_ids));
    _cacheOptimizationPointers();
    bindContainerIdentityToRegistry(_identity, registry, cid, false);
    return cid;
}

EntityId DigitalEventSeries::bindDetachedPreview(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId clock_entity_id) {
    EntityId const clock_id = clock_entity_id.isValid()
                                      ? clock_entity_id
                                      : (_time_frame ? _time_frame->containerId() : EntityId{0});
    return registerDetachedPreviewContainer(_identity, registry, DataTraits::dm_data_type, clock_id);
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
    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);

    if (!reg) {
        // Clear all entity IDs to zero
        std::vector<EntityId> zero_ids(owning->size(), EntityId{0});
        owning->setEntityIds(std::move(zero_ids));
        ++_identity.edit_version;
        _cacheOptimizationPointers();
        return;
    }

    auto const existing_span = owning->entityIdsSpan();
    std::vector<EntityId> new_ids(existing_span.begin(), existing_span.end());
    reg->ensureContainerElementIds(
            _identity.container_id,
            EntityKind::EventEntity,
            new_ids);

    owning->setEntityIds(std::move(new_ids));
    _identity.bumpVersion();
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
    if (source->storesRelativeTimes()) {
        throw std::runtime_error(
                "DigitalEventSeries::createView(TimeFrameIndex, TimeFrameIndex) requires absolute-time series");
    }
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
        // Source is lazy storage - materialize first into owning storage without recursion
        auto const materialized = source->materialize();
        shared_storage = materialized->_storage.getSharedOwningStorage();
        assert(shared_storage != nullptr &&
               "DigitalEventSeries::createView: materialized absolute-time series must be owning");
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
        ClockTicksInterval const & interval) {
    if (!source) {
        return nullptr;
    }
    if (source->storesRelativeTimes()) {
        std::vector<ClockTicks> filtered_events;
        std::vector<EntityId> filtered_ids;
        if (interval.start <= interval.end) {
            auto const [lo, hi] = source->_storage.getRelativeTimeRange(interval.start, interval.end);
            filtered_events.reserve(hi - lo);
            filtered_ids.reserve(hi - lo);
            for (size_t i = lo; i < hi; ++i) {
                filtered_events.push_back(source->_storage.getRelativeEvent(i));
                filtered_ids.push_back(source->_storage.getEntityId(i));
            }
        }
        return createFromRelativeClockTicks(std::move(filtered_events), std::move(filtered_ids));
    }

    auto const resolved = source->_resolveClockTicksRange(interval);
    if (!resolved.has_value()) {
        return createView(source, TimeFrameIndex{1}, TimeFrameIndex{0});
    }
    return createView(source, resolved->start, resolved->end);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::shared_ptr<DigitalEventSeries> DigitalEventSeries::createView(
        std::shared_ptr<DigitalEventSeries const> const & source,
        ClockTicks start,
        ClockTicks end) {
    return createView(source, ClockTicksInterval{start, end});
}

std::shared_ptr<DigitalEventSeries> DigitalEventSeries::createView(
        std::shared_ptr<DigitalEventSeries const> const & source,
        std::unordered_set<EntityId> const & entity_ids) {
    if (source->storesRelativeTimes()) {
        std::vector<ClockTicks> filtered_events;
        std::vector<EntityId> filtered_ids;
        for (size_t i = 0; i < source->_storage.size(); ++i) {
            EntityId const eid = source->_storage.getEntityId(i);
            if (entity_ids.contains(eid)) {
                filtered_events.push_back(source->_storage.getRelativeEvent(i));
                filtered_ids.push_back(eid);
            }
        }
        return createFromRelativeClockTicks(std::move(filtered_events), std::move(filtered_ids));
    }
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
        // Source is lazy storage - materialize first into owning storage without recursion
        auto const materialized = source->materialize();
        shared_storage = materialized->_storage.getSharedOwningStorage();
        assert(shared_storage != nullptr &&
               "DigitalEventSeries::createView: materialized absolute-time series must be owning");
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

std::optional<TimeFrameIndex> DigitalEventSeries::_resolveClockTicks(
        ClockTicks const time,
        ClockLookupMode const mode) const {
    if (!_time_frame) {
        return TimeFrameIndex{time.getValue()};
    }
    return _time_frame->resolveIndexAtTime(time, mode);
}

std::optional<TimeFrameInterval> DigitalEventSeries::_resolveClockTicksRange(
        ClockTicksInterval const & interval) const {
    if (interval.start > interval.end) {
        return std::nullopt;
    }
    if (!_time_frame) {
        return TimeFrameInterval{
                TimeFrameIndex{interval.start.getValue()},
                TimeFrameIndex{interval.end.getValue()}};
    }
    int const frame_count = _time_frame->getTotalFrameCount();
    if (frame_count <= 0) {
        return std::nullopt;
    }

    auto const last_valid_idx = TimeFrameIndex{static_cast<std::int64_t>(frame_count - 1)};
    ClockTicks const first_tick = _time_frame->getTimeAtIndex(TimeFrameIndex{0});
    ClockTicks const last_tick = _time_frame->getTimeAtIndex(last_valid_idx);

    if (interval.end < first_tick || interval.start > last_tick) {
        return std::nullopt;
    }

    TimeFrameIndex const start_idx =
            _time_frame->getIndexAtTime(interval.start, /*preceding=*/false);

    TimeFrameIndex end_idx = last_valid_idx;
    if (interval.end < last_tick) {
        TimeFrameIndex candidate =
                _time_frame->getIndexAtTime(interval.end, /*preceding=*/false);
        if (_time_frame->getTimeAtIndex(candidate) == interval.end) {
            while (candidate < last_valid_idx &&
                   _time_frame->getTimeAtIndex(TimeFrameIndex{candidate.getValue() + 1}) ==
                           interval.end) {
                candidate = TimeFrameIndex{candidate.getValue() + 1};
            }
            end_idx = candidate;
        } else {
            if (candidate <= TimeFrameIndex{0}) {
                return std::nullopt;
            }
            end_idx = TimeFrameIndex{candidate.getValue() - 1};
        }
    }

    if (start_idx > end_idx) {
        return std::nullopt;
    }
    return TimeFrameInterval{start_idx, end_idx};
}

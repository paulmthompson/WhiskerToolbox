/**
 * @file Digital_Interval_Series.cpp
 * @brief Implementation of DigitalIntervalSeries with 0-based IntervalEntity ordinals and liveness sync.
 */

#include "Digital_Interval_Series.hpp"

#include "storage/OwningDigitalIntervalStorage.hpp"
#include "storage/ViewDigitalIntervalStorage.hpp"

#include "Entity/EntityRegistry.hpp"

#include <algorithm>
#include <cassert>
#include <iostream>
#include <limits>
#include <ranges>
#include <utility>
#include <vector>

namespace {

/**
 * @brief Return `[first, last)` index range of intervals in sorted @p owning whose start equals @p start_time.
 */
std::pair<std::size_t, std::size_t> sameStartIndexRange(
        OwningDigitalIntervalStorage const & owning,
        TimeFrameIndex start_time) {
    std::size_t const n = owning.size();
    std::size_t lo = 0;
    std::size_t hi = n;
    while (lo < hi) {
        std::size_t const mid = lo + (hi - lo) / 2U;
        if (owning.getInterval(mid).start < start_time) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    std::size_t end = lo;
    while (end < n && owning.getInterval(end).start == start_time) {
        ++end;
    }
    return {lo, end};
}

/**
 * @brief Shift any later same-start siblings upward and assign a 0-based IntervalEntity ID at @p idx.
 */
void assignIntervalEntityIdAt(
        OwningDigitalIntervalStorage & owning,
        std::size_t idx,
        TimeFrameIndex start_time,
        EntityRegistry * registry,
        EntityId owner_container_id) {
    if (!registry || !owner_container_id.isValid()) {
        return;
    }
    auto const [block_begin, block_end] = sameStartIndexRange(owning, start_time);
    for (std::size_t pos = block_end; pos > idx + 1U; --pos) {
        std::size_t const sib_idx = pos - 1U;
        EntityId const sib_id = owning.getEntityId(sib_idx);
        if (sib_id != EntityId{0}) {
            auto const sib_local_idx = static_cast<int>(sib_idx - block_begin);
            registry->rebindKey(sib_id, start_time, sib_local_idx);
        }
    }
    if (owning.getEntityId(idx) == EntityId{0}) {
        auto const local_idx = static_cast<int>(idx - block_begin);
        EntityId const entity_id =
                registry->ensureId(owner_container_id, EntityKind::IntervalEntity, start_time, local_idx);
        owning.setEntityId(idx, entity_id);
    }
}

/**
 * @brief Compact surviving 0-based local_index ordinals at @p start_time after interval removal.
 */
void compactIntervalOrdinalsAtStart(
        OwningDigitalIntervalStorage const & owning,
        TimeFrameIndex start_time,
        EntityRegistry * registry) {
    if (!registry) {
        return;
    }
    auto const [block_begin, block_end] = sameStartIndexRange(owning, start_time);
    for (std::size_t pos = block_begin; pos < block_end; ++pos) {
        EntityId const eid = owning.getEntityId(pos);
        if (eid != EntityId{0}) {
            auto const ord = static_cast<int>(pos - block_begin);
            registry->rebindKey(eid, start_time, ord);
        }
    }
}

}// namespace

// ========== Constructors ==========

DigitalIntervalSeries::DigitalIntervalSeries(std::vector<TimeFrameInterval> digital_vector)
    : _storage(OwningDigitalIntervalStorage{std::move(digital_vector)}) {
    _cacheOptimizationPointers();
    _syncStorageDisjointHint();
}

DigitalIntervalSeries::DigitalIntervalSeries(std::vector<std::pair<float, float>> const & digital_vector) {
    std::vector<TimeFrameInterval> intervals;
    intervals.reserve(digital_vector.size());
    for (auto const & interval: digital_vector) {
        intervals.emplace_back(TimeFrameInterval{TimeFrameIndex{static_cast<int64_t>(interval.first)},
                                                 TimeFrameIndex{static_cast<int64_t>(interval.second)}});
    }
    _storage = DigitalIntervalStorageWrapper{OwningDigitalIntervalStorage{std::move(intervals)}};
    _cacheOptimizationPointers();
    _syncStorageDisjointHint();
}

std::shared_ptr<DigitalIntervalSeries> DigitalIntervalSeries::createOverlapping(
        std::vector<TimeFrameInterval> intervals,
        std::shared_ptr<TimeFrame> time_frame) {
    auto result = std::make_shared<DigitalIntervalSeries>();
    result->_layout = IntervalLayout::Overlapping;
    result->_time_frame = std::move(time_frame);

    OwningDigitalIntervalStorage new_storage{std::move(intervals)};
    new_storage.setAssumeDisjointIntervals(false);
    result->_storage = DigitalIntervalStorageWrapper{std::move(new_storage)};
    result->_cacheOptimizationPointers();
    return result;
}

// ========== Getters ==========

OwningDigitalIntervalStorage * DigitalIntervalSeries::_ensureMutableOwning() {
    auto * owning = _storage.tryGetMutableOwning();
    if (!owning) {
        // Non-owning (view/lazy) storage: materialize into an independent detached owning copy
        // without touching the original source or sharing its sole-owner identity context.
        auto materialized = materialize();
        _identity.unbindPreservingVersion();
        _storage = std::move(materialized->_storage);
        owning = _storage.tryGetMutableOwning();
        if (owning) {
            _syncStorageDisjointHint();
        }
    }
    return owning;
}

void DigitalIntervalSeries::addEvent(TimeFrameInterval new_interval) {
    // No-op check via read-only owning storage so contained/duplicate intervals never detach
    if (auto const * owning_const = _storage.tryGetOwning()) {
        if (_layout == IntervalLayout::Overlapping) {
            if (owning_const->findByInterval(new_interval).has_value()) {
                _assertCacheCoherent();
                notifyObservers();
                return;
            }
        } else if (owning_const->containsInterval(new_interval)) {
            _assertCacheCoherent();
            notifyObservers();
            return;
        }
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        throw std::runtime_error("Failed to get mutable storage for addEvent");
    }

    auto const result_interval = _addEventInternal(new_interval);
    assert(_storage.tryGetOwning() == owning &&
           "DigitalIntervalSeries::addEvent: _addEventInternal must not re-detach owning storage");

    if (result_interval.has_value()) {
        _identity.bumpVersion();
    }

    _cacheOptimizationPointers();
    notifyObservers();
}

void DigitalIntervalSeries::addEvent(TimeFrameIndex start, TimeFrameIndex end) {

    if (start > end) {
        std::cout << "Start time is greater than end time" << std::endl;
        return;
    }

    addEvent(TimeFrameInterval{start, end});
}

std::optional<TimeFrameInterval> DigitalIntervalSeries::_addEventInternal(TimeFrameInterval new_interval) {
    // Check read-only first when already owning so contained/duplicate intervals never detach
    if (auto const * owning_const = _storage.tryGetOwning()) {
        if (_layout == IntervalLayout::Overlapping) {
            if (owning_const->findByInterval(new_interval).has_value()) {
                return std::nullopt;
            }
        } else if (owning_const->containsInterval(new_interval)) {
            return std::nullopt;
        }
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return std::nullopt;
    }

    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);

    if (_layout == IntervalLayout::Overlapping) {
        if (owning->addInterval(new_interval, EntityId{0})) {
            if (reg) {
                if (auto const idx = owning->findByInterval(new_interval)) {
                    assignIntervalEntityIdAt(
                            *owning, *idx, new_interval.start, reg.get(), _identity.container_id);
                }
            }
            return new_interval;
        }
        return std::nullopt;
    }

    // Collect ascending indices of overlapping/contiguous intervals to merge
    std::vector<size_t> indices_to_remove;
    EntityId inherited_id{0};
    int64_t min_start = std::numeric_limits<int64_t>::max();

    auto const [cand_begin, cand_end] = owning->getDisjointMergeCandidateRange(new_interval);
    for (size_t i = cand_begin; i < cand_end; ++i) {
        TimeFrameInterval const existing = owning->getInterval(i);
        if (indices_to_remove.empty() && is_contained(existing, new_interval)) {
            // The new interval is completely contained within an existing interval, so we do nothing.
            return std::nullopt;
        }
        if (is_overlapping(existing, new_interval) || is_contiguous(existing, new_interval)) {
            new_interval.start = std::min(new_interval.start, existing.start);
            new_interval.end = std::max(new_interval.end, existing.end);
            indices_to_remove.push_back(i);

            if (existing.start.getValue() < min_start) {
                min_start = existing.start.getValue();
                inherited_id = owning->getEntityId(i);
            } else if (existing.start.getValue() == min_start && inherited_id == EntityId{0}) {
                inherited_id = owning->getEntityId(i);
            }
        }
    }

    // Tombstone absorbed non-surviving EntityIds, then compact merged intervals in one O(n) pass
    if (!indices_to_remove.empty()) {
        for (size_t const idx: indices_to_remove) {
            EntityId const absorbed_id = owning->getEntityId(idx);
            if (reg && absorbed_id != EntityId{0} && absorbed_id != inherited_id) {
                reg->markDeleted(absorbed_id);
            }
        }
        owning->removeBySortedIndices(indices_to_remove);
    }

    if (reg) {
        if (inherited_id == EntityId{0}) {
            inherited_id = reg->ensureId(
                    _identity.container_id, EntityKind::IntervalEntity, new_interval.start, 0);
        } else {
            reg->rebindKey(inherited_id, TimeFrameIndex{new_interval.start}, 0);
            reg->bumpVersion(inherited_id);
        }
    }

    // Add the merged interval (addInterval inserts directly in canonical sorted order)
    owning->addInterval(new_interval, inherited_id);

    return new_interval;
}

void DigitalIntervalSeries::setEventAtTime(TimeFrameIndex time, bool const event) {
    assert(_layout == IntervalLayout::Disjoint && "setEventAtTime requires Disjoint layout");
    if (_setEventAtTimeInternal(time, event)) {
        _identity.bumpVersion();
    }
    _cacheOptimizationPointers();
    notifyObservers();
}

bool DigitalIntervalSeries::removeInterval(TimeFrameInterval const & interval) {
    // Check read-only first when owning so missing intervals never trigger a spurious CoW detach
    if (auto const * owning_const = _storage.tryGetOwning()) {
        auto const idx = owning_const->findByInterval(interval);
        if (!idx.has_value()) {
            _assertCacheCoherent();
            return false;
        }
        EntityId const removed_id = owning_const->getEntityId(*idx);
        auto * owning = _storage.tryGetMutableOwning();
        owning->removeAt(*idx);
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            if (removed_id != EntityId{0}) {
                reg->markDeleted(removed_id);
            }
            compactIntervalOrdinalsAtStart(*owning, interval.start, reg.get());
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
        return true;
    }

    // Non-owning storage: check before materializing into an independent detached copy
    if (!_storage.findByInterval(interval).has_value()) {
        _assertCacheCoherent();
        return false;
    }
    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return false;
    }
    if (auto const idx = owning->findByInterval(interval)) {
        owning->removeAt(*idx);
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
        return true;
    }
    _assertCacheCoherent();
    return false;
}

size_t DigitalIntervalSeries::removeIntervals(std::vector<TimeFrameInterval> const & intervals) {
    // Collect matching indices via read-only access first so empty matches never detach
    std::vector<size_t> indices_to_remove;
    for (auto const & interval: intervals) {
        if (auto const idx = _storage.findByInterval(interval)) {
            indices_to_remove.push_back(*idx);
        }
    }

    if (indices_to_remove.empty()) {
        _assertCacheCoherent();
        return 0;
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return 0;
    }

    // Sort ascending and deduplicate for single-pass O(n) compaction
    std::ranges::sort(indices_to_remove);
    auto const unique_end = std::ranges::unique(indices_to_remove).begin();
    indices_to_remove.erase(unique_end, indices_to_remove.end());

    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
    std::vector<EntityId> removed_ids;
    std::vector<TimeFrameIndex> affected_starts;
    if (reg) {
        removed_ids.reserve(indices_to_remove.size());
        affected_starts.reserve(indices_to_remove.size());
        for (size_t const idx: indices_to_remove) {
            EntityId const eid = owning->getEntityId(idx);
            if (eid != EntityId{0}) {
                removed_ids.push_back(eid);
            }
            affected_starts.push_back(owning->getInterval(idx).start);
        }
    }

    size_t const removed_count = owning->removeBySortedIndices(indices_to_remove);

    if (removed_count > 0) {
        if (reg) {
            reg->markDeletedBatch(removed_ids, NotifyObservers::No);
            std::ranges::sort(affected_starts);
            auto const starts_end = std::ranges::unique(affected_starts).begin();
            affected_starts.erase(starts_end, affected_starts.end());
            for (TimeFrameIndex const s: affected_starts) {
                compactIntervalOrdinalsAtStart(*owning, s, reg.get());
            }
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
    } else {
        _assertCacheCoherent();
    }

    return removed_count;
}

bool DigitalIntervalSeries::_setEventAtTimeInternal(TimeFrameIndex time, bool const event) {
    assert(_layout == IntervalLayout::Disjoint && "setEventAtTime requires Disjoint layout");
    if (!event) {
        return _removeEventAtTimeInternal(time);
    }
    return _addEventInternal(TimeFrameInterval{time, time}).has_value();
}

bool DigitalIntervalSeries::_removeEventAtTimeInternal(TimeFrameIndex const time) {
    // Check read-only first so removing a time outside any interval never detaches
    std::optional<size_t> match_idx;
    if (auto const * owning_const = _storage.tryGetOwning();
        owning_const != nullptr && owning_const->isKnownPairwiseDisjoint()) {
        auto const spans = owning_const->intervalsSpan();
        auto const it = std::ranges::upper_bound(
                spans, time, {}, [](TimeFrameInterval const & iv) { return iv.start; });
        if (it != spans.begin() && is_contained(*std::prev(it), time)) {
            match_idx = static_cast<size_t>(std::distance(spans.begin(), std::prev(it)));
        }
    } else {
        for (size_t i = 0; i < _storage.size(); ++i) {
            if (is_contained(_storage.getInterval(i), time)) {
                match_idx = i;
                break;
            }
        }
    }
    if (!match_idx.has_value()) {
        return false;
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return false;
    }

    size_t const i = *match_idx;
    TimeFrameInterval const existing = owning->getInterval(i);
    EntityId const existing_id = owning->getEntityId(i);
    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
    if (time == existing.start && time == existing.end) {
        if (reg && existing_id != EntityId{0}) {
            reg->markDeleted(existing_id);
        }
        owning->removeAt(i);
    } else if (time == existing.start) {
        TimeFrameIndex const new_start = time + TimeFrameIndex{1};
        owning->setInterval(i, TimeFrameInterval{new_start, existing.end});
        if (reg && existing_id != EntityId{0}) {
            reg->rebindKey(existing_id, new_start, 0);
            reg->bumpVersion(existing_id);
        }
    } else if (time == existing.end) {
        owning->setInterval(i, TimeFrameInterval{existing.start, time - TimeFrameIndex{1}});
        if (reg && existing_id != EntityId{0}) {
            reg->bumpVersion(existing_id);
        }
    } else {
        // Split the interval: tombstone parent EntityId and mint fresh child EntityIds
        auto const preceding_event = TimeFrameInterval{existing.start, time - TimeFrameIndex{1}};
        auto const following_event = TimeFrameInterval{time + TimeFrameIndex{1}, existing.end};
        if (reg && existing_id != EntityId{0}) {
            reg->markDeleted(existing_id);
        }
        owning->removeAt(i);

        EntityId left_id{0};
        EntityId right_id{0};
        if (reg) {
            left_id = reg->ensureId(
                    _identity.container_id, EntityKind::IntervalEntity, preceding_event.start, 0);
            right_id = reg->ensureId(
                    _identity.container_id, EntityKind::IntervalEntity, following_event.start, 0);
        }
        owning->addInterval(preceding_event, left_id);
        owning->addInterval(following_event, right_id);
    }
    return true;
}

void DigitalIntervalSeries::setIdentityContext(
        std::string const & data_key,
        EntityRegistry * registry) {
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

void DigitalIntervalSeries::bindContainerIdentity(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        std::uint32_t synced_version) noexcept {
    bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
}

FreshContainerBindResult DigitalIntervalSeries::tryBindFreshContainer(
        std::shared_ptr<EntityRegistry> const & registry,
        FreshContainerBindRequest const & request) {
    if (!registry) {
        return {};
    }

    EntityId const preview_cid =
            (_identity.owns_detached_preview_slot && _identity.container_id.isValid())
                    ? _identity.container_id
                    : EntityId{0};

    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const || owning_const->empty()) {
        FreshContainerBindResult const res = registry->tryRegisterFreshContainer(
                request,
                DataTraits::dm_data_type,
                _identity.edit_version,
                preview_cid,
                false,
                EntityKind::IntervalEntity,
                {},
                {},
                NotifyObservers::No);
        if (res.status == FreshContainerBindStatus::RegisteredFresh) {
            bindContainerIdentityToRegistry(
                    _identity, registry, res.container_id, false, res.synced_version);
        }
        return res;
    }

    std::vector<TimeFrameIndex> start_times;
    start_times.reserve(owning_const->size());
    for (TimeFrameInterval const & interval: owning_const->intervalsSpan()) {
        start_times.push_back(interval.start);
    }
    std::vector<EntityId> new_ids(owning_const->size(), EntityId{0});
    std::uint32_t const target_version = _identity.edit_version + 1U;
    FreshContainerBindResult const res = registry->tryRegisterFreshContainer(
            request,
            DataTraits::dm_data_type,
            target_version,
            preview_cid,
            true,
            EntityKind::IntervalEntity,
            start_times,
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

void DigitalIntervalSeries::assignRevisionEntityIds(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        std::uint32_t synced_version,
        std::vector<EntityId> assigned_ids) {
    auto * owning = _ensureMutableOwning();
    if (owning != nullptr) {
        assert(assigned_ids.size() == owning->size());
        owning->setEntityIds(std::move(assigned_ids));
        _cacheOptimizationPointers();
    }
    bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
}

EntityId DigitalIntervalSeries::bindAndRebuildEntityIds(
        std::string_view data_key,
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId clock_entity_id) {
    if (!registry) {
        _identity.unbindPreservingVersion();
        return EntityId{0};
    }

    auto const * owning_const = _storage.tryGetOwning();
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
    std::vector<TimeFrameIndex> start_times;
    start_times.reserve(owning->size());
    for (TimeFrameInterval const & interval: owning->intervalsSpan()) {
        start_times.push_back(interval.start);
    }
    std::vector<EntityId> new_ids(owning->size(), EntityId{0});
    ++_identity.edit_version;
    EntityId const cid = registry->registerContainerWithGroupedElements(
            data_key,
            DataTraits::dm_data_type,
            clock_entity_id,
            _identity.edit_version,
            EntityKind::IntervalEntity,
            start_times,
            new_ids,
            NotifyObservers::No);
    owning->setEntityIds(std::move(new_ids));
    _cacheOptimizationPointers();
    bindContainerIdentityToRegistry(_identity, registry, cid, false);
    return cid;
}

EntityId DigitalIntervalSeries::bindDetachedPreview(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId clock_entity_id) {
    EntityId const clock_id = clock_entity_id.isValid()
                                      ? clock_entity_id
                                      : (_time_frame ? _time_frame->containerId() : EntityId{0});
    return registerDetachedPreviewContainer(_identity, registry, DataTraits::dm_data_type, clock_id);
}

void DigitalIntervalSeries::rebuildAllEntityIds() {
    auto const * owning_const = _storage.tryGetOwning();
    if (!owning_const || owning_const->empty()) {
        return;// Can't rebuild IDs on non-owning storage or no-op on empty
    }

    auto * owning = _storage.tryGetMutableOwning();
    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
    if (!reg) {
        std::vector<EntityId> zero_ids(owning->size(), EntityId{0});
        owning->setEntityIds(std::move(zero_ids));
        ++_identity.edit_version;
        _cacheOptimizationPointers();
        return;
    }

    std::vector<TimeFrameIndex> start_times;
    start_times.reserve(owning->size());
    for (TimeFrameInterval const & interval: owning->intervalsSpan()) {
        start_times.push_back(interval.start);
    }
    std::vector<EntityId> new_ids(owning->size(), EntityId{0});
    reg->ensureIdsGroupedByTime(
            _identity.container_id,
            EntityKind::IntervalEntity,
            start_times,
            new_ids);
    owning->setEntityIds(std::move(new_ids));

    _identity.bumpVersion();
    _cacheOptimizationPointers();
}

// ========== Entity-Based Bulk Operations ==========

std::size_t DigitalIntervalSeries::copyByEntityIds(
        DigitalIntervalSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    std::size_t count = 0;

    for (size_t i = 0; i < _storage.size(); ++i) {
        EntityId const eid = _storage.getEntityId(i);
        if (entity_ids.contains(eid)) {
            // Use addEvent so the target handles merging and EntityId assignment
            target.addEvent(_storage.getInterval(i));
            ++count;
        }
    }

    if (notify == NotifyObservers::Yes && count > 0) {
        target.notifyObservers();
    }
    return count;
}

std::size_t DigitalIntervalSeries::deleteByEntityIds(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    if (entity_ids.empty()) {
        _assertCacheCoherent();
        return 0;
    }

    std::vector<size_t> indices_to_remove;
    for (size_t i = 0; i < _storage.size(); ++i) {
        EntityId const eid = _storage.getEntityId(i);
        if (eid != EntityId{0} && entity_ids.contains(eid)) {
            indices_to_remove.push_back(i);
        }
    }

    if (indices_to_remove.empty()) {
        _assertCacheCoherent();
        return 0;
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return 0;
    }

    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
    std::vector<EntityId> removed_ids;
    std::vector<TimeFrameIndex> affected_starts;
    if (reg) {
        removed_ids.reserve(indices_to_remove.size());
        affected_starts.reserve(indices_to_remove.size());
        for (size_t const idx: indices_to_remove) {
            EntityId const eid = owning->getEntityId(idx);
            if (eid != EntityId{0}) {
                removed_ids.push_back(eid);
            }
            affected_starts.push_back(owning->getInterval(idx).start);
        }
    }

    size_t const removed_count = owning->removeBySortedIndices(indices_to_remove);

    if (removed_count > 0) {
        if (reg) {
            reg->markDeletedBatch(removed_ids, NotifyObservers::No);
            std::ranges::sort(affected_starts);
            auto const starts_end = std::ranges::unique(affected_starts).begin();
            affected_starts.erase(starts_end, affected_starts.end());
            for (TimeFrameIndex const s: affected_starts) {
                compactIntervalOrdinalsAtStart(*owning, s, reg.get());
            }
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    } else {
        _assertCacheCoherent();
    }

    return removed_count;
}

// ========== Entity Lookup Methods ==========

std::optional<TimeFrameInterval> DigitalIntervalSeries::findStoredIntervalByEntityId(EntityId entity_id) const {
    if (!entity_id.isValid()) {
        return std::nullopt;
    }
    if (auto const idx = _storage.findByEntityId(entity_id)) {
        return _storage.getInterval(*idx);
    }
    return std::nullopt;
}

std::optional<TimeFrameIndex> DigitalIntervalSeries::findStartTimeByEntityId(EntityId entity_id) const {
    if (auto const interval = findStoredIntervalByEntityId(entity_id)) {
        return interval->start;
    }
    return std::nullopt;
}

std::optional<ClockTicksInterval> DigitalIntervalSeries::getIntervalByEntityId(EntityId entity_id) const {
    if (entity_id == EntityId{0} || !_time_frame) {
        return std::nullopt;
    }

    if (auto const idx = _storage.findByEntityId(entity_id)) {
        TimeFrameInterval const interval = _storage.getInterval(*idx);
        return toClockTicksInterval(interval, *_time_frame);
    }

    return std::nullopt;
}

std::vector<std::pair<EntityId, ClockTicksInterval>> DigitalIntervalSeries::getIntervalsByEntityIds(std::vector<EntityId> const & entity_ids) const {
    std::vector<std::pair<EntityId, ClockTicksInterval>> result;
    result.reserve(entity_ids.size());

    for (EntityId const entity_id: entity_ids) {
        auto interval = getIntervalByEntityId(entity_id);
        if (interval) {
            result.emplace_back(entity_id, *interval);
        }
    }

    return result;
}


std::pair<ClockTicks, ClockTicks> DigitalIntervalSeries::_getTimeRangeFromIndices(
        TimeFrameIndex start_index,
        TimeFrameIndex stop_index) const {

    if (_time_frame) {
        auto start_time_value = _time_frame->getTimeAtIndex(start_index);
        auto stop_time_value = _time_frame->getTimeAtIndex(stop_index);
        return {start_time_value, stop_time_value};
    } else {
        // We should never get here
        throw std::runtime_error("No time frame set for DigitalIntervalSeries");
    }
}

std::vector<ClockTicksInterval> DigitalIntervalSeries::_getClockTicksIntervalsClipped(
        TimeFrameIndex start_time,
        TimeFrameIndex stop_time) const {
    TimeFrame const * time_frame = _time_frame.get();
    assert(time_frame != nullptr && "_getClockTicksIntervalsClipped requires series time frame");

    std::vector<ClockTicksInterval> result;
    for (TimeFrameInterval const & interval: _getIntervalsAsVectorClipped(start_time, stop_time)) {
        result.push_back(toClockTicksInterval(interval, *time_frame));
    }
    return result;
}

int find_closest_preceding_event(DigitalIntervalSeries * digital_series, TimeFrameIndex time) {
    int closest_index = -1;
    for (size_t i = 0; i < digital_series->size(); ++i) {
        TimeFrameInterval const interval = digital_series->getStoredInterval(i);
        if (interval.start <= time) {
            closest_index = static_cast<int>(i);
            if (time <= interval.end) {
                return static_cast<int>(i);
            }
        } else {
            break;
        }
    }
    return closest_index;
}

// ========== Storage Integration ==========

void DigitalIntervalSeries::_cacheOptimizationPointers() {
    _cached_storage = _storage.tryGetCache();
    _assertCacheCoherent();
}

void DigitalIntervalSeries::_assertCacheCoherent() const {
#ifndef NDEBUG
    auto const fresh = _storage.tryGetCache();
    assert(_cached_storage.is_contiguous == fresh.is_contiguous &&
           "DigitalIntervalSeries: cached contiguity diverged from _storage");
    assert(_cached_storage.cache_size == fresh.cache_size &&
           "DigitalIntervalSeries: cached size diverged from _storage");
    assert(_cached_storage.intervals_ptr == fresh.intervals_ptr &&
           "DigitalIntervalSeries: cached intervals_ptr diverged (missing _cacheOptimizationPointers?)");
    assert(_cached_storage.entity_ids_ptr == fresh.entity_ids_ptr &&
           "DigitalIntervalSeries: cached entity_ids_ptr diverged");
#endif
}

void DigitalIntervalSeries::_syncStorageDisjointHint() {
    if (auto * owning = _storage.tryGetMutableOwning()) {
        owning->setAssumeDisjointIntervals(_layout == IntervalLayout::Disjoint);
    }
}

// ========== Factory Methods ==========

std::shared_ptr<DigitalIntervalSeries> DigitalIntervalSeries::createView(
        std::shared_ptr<DigitalIntervalSeries const> const & source,
        TimeFrameIndex start,
        TimeFrameIndex end) {
    // View-of-a-view: intersect with parent view's active subset while staying flat (depth 1)
    if (auto const * parent_view = source->_storage.tryGet<ViewDigitalIntervalStorage>()) {
        auto shared_owning = parent_view->source();
        ViewDigitalIntervalStorage view{shared_owning};

        if (parent_view->isContiguousRange() &&
            shared_owning->assumeDisjointIntervals() &&
            shared_owning->isKnownPairwiseDisjoint()) {
            if (start > end) {
                view.setContiguousRange(0, 0);
            } else {
                auto const [src_start, src_end] = shared_owning->getOverlappingRange(start, end);
                size_t const clamped_start = std::clamp(src_start, parent_view->rangeStart(), parent_view->rangeEnd());
                size_t const clamped_end = std::clamp(src_end, parent_view->rangeStart(), parent_view->rangeEnd());
                if (clamped_start >= clamped_end) {
                    view.setContiguousRange(0, 0);
                } else {
                    view.setContiguousRange(clamped_start, clamped_end);
                }
            }
        } else if (parent_view->isContiguousRange()) {
            if (start > end) {
                view.setContiguousRange(0, 0);
            } else {
                auto const [src_start, src_end] = shared_owning->getOverlappingRange(start, end);
                size_t lo = std::clamp(src_start, parent_view->rangeStart(), parent_view->rangeEnd());
                size_t hi = std::clamp(src_end, parent_view->rangeStart(), parent_view->rangeEnd());
                while (lo < hi && shared_owning->getInterval(lo).end < start) {
                    ++lo;
                }
                while (hi > lo && shared_owning->getInterval(hi - 1U).end < start) {
                    --hi;
                }
                if (lo >= hi) {
                    view.setContiguousRange(0, 0);
                } else {
                    bool has_hole = false;
                    for (size_t i = lo + 1U; (i + 1U) < hi; ++i) {
                        if (shared_owning->getInterval(i).end < start) {
                            has_hole = true;
                            break;
                        }
                    }
                    if (!has_hole) {
                        view.setContiguousRange(lo, hi);
                    } else {
                        std::vector<size_t> filtered_indices;
                        filtered_indices.reserve(hi - lo);
                        for (size_t i = lo; i < hi; ++i) {
                            if (shared_owning->getInterval(i).end >= start) {
                                filtered_indices.push_back(i);
                            }
                        }
                        view.setIndices(std::move(filtered_indices));
                    }
                }
            }
        } else {
            std::vector<size_t> filtered_indices;
            if (start <= end) {
                auto const & parent_indices = parent_view->indices();
                if (shared_owning->assumeDisjointIntervals() && shared_owning->isKnownPairwiseDisjoint()) {
                    auto const [local_start, local_end] = parent_view->getOverlappingRange(start, end);
                    filtered_indices.reserve(local_end - local_start);
                    for (size_t i = local_start; i < local_end; ++i) {
                        filtered_indices.push_back(parent_indices[i]);
                    }
                } else {
                    for (size_t const src_idx: parent_indices) {
                        TimeFrameInterval const & interval = shared_owning->getInterval(src_idx);
                        if (interval.start <= end && interval.end >= start) {
                            filtered_indices.push_back(src_idx);
                        }
                    }
                }
            }
            view.setIndices(std::move(filtered_indices));
        }

        auto result = std::make_shared<DigitalIntervalSeries>();
        result->_layout = source->layout();
        result->_storage = DigitalIntervalStorageWrapper{std::move(view)};
        result->_time_frame = source->_time_frame;
        result->_cacheOptimizationPointers();
        return result;
    }

    // Get shared owning storage from source (zero-copy via aliasing constructor)
    auto shared_owning = source->_storage.getSharedOwningStorage();
    if (!shared_owning) {
        // Source is lazy storage - materialize first, then recursively create view
        auto materialized = source->materialize();
        return createView(materialized, start, end);
    }

    // Create view from shared owning storage (no data copy)
    ViewDigitalIntervalStorage view{std::move(shared_owning)};
    view.filterByOverlappingRange(start, end);

    auto result = std::make_shared<DigitalIntervalSeries>();
    result->_layout = source->layout();
    result->_storage = DigitalIntervalStorageWrapper{std::move(view)};
    result->_time_frame = source->_time_frame;
    result->_cacheOptimizationPointers();
    return result;
}

std::shared_ptr<DigitalIntervalSeries> DigitalIntervalSeries::createView(
        std::shared_ptr<DigitalIntervalSeries const> const & source,
        std::unordered_set<EntityId> const & entity_ids) {
    auto result = std::make_shared<DigitalIntervalSeries>();
    result->_layout = source->layout();
    result->_time_frame = source->_time_frame;

    // View-of-a-view: intersect with parent view's active subset while staying flat (depth 1)
    if (auto const * parent_view = source->_storage.tryGet<ViewDigitalIntervalStorage>()) {
        auto shared_owning = parent_view->source();
        std::vector<size_t> filtered_indices;

        if (parent_view->isContiguousRange()) {
            for (size_t i = parent_view->rangeStart(); i < parent_view->rangeEnd(); ++i) {
                if (entity_ids.contains(shared_owning->getEntityId(i))) {
                    filtered_indices.push_back(i);
                }
            }
        } else {
            for (size_t const src_idx: parent_view->indices()) {
                if (entity_ids.contains(shared_owning->getEntityId(src_idx))) {
                    filtered_indices.push_back(src_idx);
                }
            }
        }

        ViewDigitalIntervalStorage view{std::move(shared_owning)};
        view.setIndices(std::move(filtered_indices));
        result->_storage = DigitalIntervalStorageWrapper{std::move(view)};
        result->_cacheOptimizationPointers();
        return result;
    }

    // Get shared owning storage from source (zero-copy via aliasing constructor)
    auto shared_owning = source->_storage.getSharedOwningStorage();
    if (!shared_owning) {
        // Source is lazy storage - materialize first, then get shared storage
        auto materialized = source->materialize();
        shared_owning = materialized->_storage.getSharedOwningStorage();
        if (!shared_owning) {
            throw std::runtime_error("Failed to get shared storage for view creation");
        }
    }

    // Create view from shared owning storage (no data copy)
    ViewDigitalIntervalStorage view{std::move(shared_owning)};
    view.filterByEntityIds(entity_ids);
    result->_storage = DigitalIntervalStorageWrapper{std::move(view)};

    result->_cacheOptimizationPointers();
    return result;
}

std::shared_ptr<DigitalIntervalSeries const> DigitalIntervalSeries::createFullView(
        std::shared_ptr<DigitalIntervalSeries const> const & source) {
    if (!source) {
        return nullptr;
    }
    if (source->isView()) {
        return source;
    }

    auto shared_owning = source->_storage.getSharedOwningStorage();
    if (!shared_owning) {
        // Lazy storage: materialize into an independent snapshot
        return source->materialize();
    }

    auto result = std::make_shared<DigitalIntervalSeries>();
    result->_layout = source->_layout;
    result->_time_frame = source->_time_frame;

    ViewDigitalIntervalStorage view{std::move(shared_owning)};
    view.setAllIndices();
    result->_storage = DigitalIntervalStorageWrapper{std::move(view)};
    result->_cacheOptimizationPointers();
    return result;
}

std::shared_ptr<DigitalIntervalSeries> DigitalIntervalSeries::materialize() const {
    auto result = std::make_shared<DigitalIntervalSeries>();
    result->_layout = _layout;
    result->_time_frame = _time_frame;

    // Copy all data to new owning storage
    OwningDigitalIntervalStorage new_storage;
    new_storage.reserve(_storage.size());

    for (size_t i = 0; i < _storage.size(); ++i) {
        new_storage.addInterval(_storage.getInterval(i), _storage.getEntityId(i));
    }

    result->_storage = DigitalIntervalStorageWrapper{std::move(new_storage)};
    result->_syncStorageDisjointHint();
    result->_cacheOptimizationPointers();
    return result;
}

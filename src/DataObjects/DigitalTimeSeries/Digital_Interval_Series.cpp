/**
 * @file Digital_Interval_Series.cpp
 * @brief Implementation of DigitalIntervalSeries with 0-based IntervalEntity ordinals and liveness sync.
 */

#include "Digital_Interval_Series.hpp"

#include "storage/OwningDigitalIntervalStorage.hpp"
#include "storage/ViewDigitalIntervalStorage.hpp"

#include "Entity/EntityRegistry.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <iostream>
#include <limits>
#include <ranges>
#include <utility>
#include <vector>

namespace {

[[nodiscard]] bool intervalsOverlapOrTouchDisjoint(
        TimeFrameInterval const & a,
        TimeFrameInterval const & b) noexcept {
    if (is_overlapping(a, b)) {
        return true;
    }
    int64_t const a_end = a.end.getValue();
    int64_t const b_start = b.start.getValue();
    if (a_end < std::numeric_limits<int64_t>::max() && a_end + 1 == b_start) {
        return true;
    }
    int64_t const b_end = b.end.getValue();
    int64_t const a_start = a.start.getValue();
    return b_end < std::numeric_limits<int64_t>::max() && b_end + 1 == a_start;
}

/**
 * @brief Canonicalize intervals for `IntervalLayout::Disjoint`: sort by `(start, end)`
 *        and coalesce any overlapping or contiguous (`prev.end + 1 == curr.start`) intervals
 *        so vector construction enforces the exact same invariant as incremental `addEvent()`.
 */
[[nodiscard]] std::vector<TimeFrameInterval> coalesceDisjointIntervals(
        std::vector<TimeFrameInterval> intervals) {
    if (intervals.size() <= 1U) {
        return intervals;
    }

    std::ranges::sort(intervals, [](TimeFrameInterval const & a, TimeFrameInterval const & b) noexcept {
        if (a.start != b.start) {
            return a.start < b.start;
        }
        return a.end < b.end;
    });

    std::vector<TimeFrameInterval> merged;
    merged.reserve(intervals.size());
    merged.push_back(intervals.front());

    for (size_t i = 1U; i < intervals.size(); ++i) {
        TimeFrameInterval & prev = merged.back();
        TimeFrameInterval const & curr = intervals[i];
        if (intervalsOverlapOrTouchDisjoint(prev, curr)) {
            if (curr.start < prev.start) {
                prev.start = curr.start;
            }
            if (curr.end > prev.end) {
                prev.end = curr.end;
            }
        } else {
            merged.push_back(curr);
        }
    }

    return merged;
}

}// namespace

// ========== Constructors ==========

DigitalIntervalSeries::DigitalIntervalSeries(std::vector<TimeFrameInterval> digital_vector)
    : _storage(OwningDigitalIntervalStorage{coalesceDisjointIntervals(std::move(digital_vector))}) {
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
    _storage = DigitalIntervalStorageWrapper{
            OwningDigitalIntervalStorage{coalesceDisjointIntervals(std::move(intervals))}};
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

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::addEvent(
        TimeFrameInterval new_interval) {
    // No-op check via read-only owning storage so contained/duplicate intervals never detach
    if (auto const * owning_const = _storage.tryGetOwning()) {
        if (_layout == IntervalLayout::Overlapping) {
            if (owning_const->findByInterval(new_interval).has_value()) {
                _assertCacheCoherent();
                notifyObservers();
                return {.n_before = owning_const->size(), .changed = false};
            }
        } else if (owning_const->containsInterval(new_interval)) {
            _assertCacheCoherent();
            notifyObservers();
            return {.n_before = owning_const->size(), .changed = false};
        }
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        throw std::runtime_error("Failed to get mutable storage for addEvent");
    }

    auto const receipt = _addEventInternal(new_interval);
    assert(_storage.tryGetOwning() == owning &&
           "DigitalIntervalSeries::addEvent: _addEventInternal must not re-detach owning storage");

    if (receipt.changed) {
        _identity.bumpVersion();
    }

    _cacheOptimizationPointers();
    notifyObservers();
    return receipt;
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::addEvent(
        TimeFrameIndex start,
        TimeFrameIndex end) {
    if (start > end) {
        std::cout << "Start time is greater than end time" << std::endl;
        return {.n_before = _storage.size(), .changed = false};
    }

    return addEvent(TimeFrameInterval{start, end});
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::addEvent(
        ClockTicksInterval const new_interval,
        ClockLookupMode const mode) {
    auto const resolved = _resolveClockTicksIntervalEndpoints(new_interval, mode);
    if (!resolved.has_value()) {
        return {.n_before = _storage.size(), .changed = false};
    }
    return addEvent(*resolved);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::addEvent(
        ClockTicks const start,
        ClockTicks const end,
        ClockLookupMode const mode) {
    return addEvent(ClockTicksInterval{start, end}, mode);
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::_addEventInternal(
        TimeFrameInterval new_interval) {
    // Check read-only first when already owning so contained/duplicate intervals never detach
    if (auto const * owning_const = _storage.tryGetOwning()) {
        if (_layout == IntervalLayout::Overlapping) {
            if (owning_const->findByInterval(new_interval).has_value()) {
                return {.n_before = owning_const->size(), .changed = false};
            }
        } else if (owning_const->containsInterval(new_interval)) {
            return {.n_before = owning_const->size(), .changed = false};
        }
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return {.n_before = _storage.size(), .changed = false};
    }

    std::size_t const n_before = owning->size();
    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);

    if (_layout == IntervalLayout::Overlapping) {
        if (owning->findByInterval(new_interval).has_value()) {
            return {.n_before = n_before, .changed = false};
        }
        EntityId const minted_id =
                reg ? reg->mintElementId(_identity.container_id, EntityKind::IntervalEntity)
                    : EntityId{0};
        std::size_t ins_idx = 0U;
        if (owning->addInterval(new_interval, minted_id, &ins_idx)) {
            return {.n_before = n_before,
                    .splice_pos = ins_idx,
                    .removed_in = 0U,
                    .inserted_out = 1U,
                    .changed = true};
        }
        return {.n_before = n_before, .changed = false};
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
            return {.n_before = n_before, .changed = false};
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

    std::size_t const removed_count = indices_to_remove.size();
    // Tombstone absorbed non-surviving EntityIds, then compact merged intervals in one O(n) pass
    if (!indices_to_remove.empty()) {
        assert(indices_to_remove.back() - indices_to_remove.front() + 1U == removed_count &&
               "Disjoint interval merge candidates must form a single contiguous index slice");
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
            inherited_id = reg->mintElementId(_identity.container_id, EntityKind::IntervalEntity);
        } else {
            reg->bumpVersion(inherited_id);
        }
    }

    // Add the merged interval (addInterval inserts directly in canonical sorted order)
    std::size_t ins_idx = 0U;
    bool const inserted = owning->addInterval(new_interval, inherited_id, &ins_idx);
    assert(inserted && (removed_count == 0U || ins_idx == indices_to_remove.front()));
    static_cast<void>(inserted);

    return {.n_before = n_before,
            .splice_pos = ins_idx,
            .removed_in = removed_count,
            .inserted_out = 1U,
            .changed = true};
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::setEventAtTime(
        TimeFrameIndex time,
        bool const event) {
    assert(_layout == IntervalLayout::Disjoint && "setEventAtTime requires Disjoint layout");
    auto const receipt = _setEventAtTimeInternal(time, event);
    if (receipt.changed) {
        _identity.bumpVersion();
    }
    _cacheOptimizationPointers();
    notifyObservers();
    return receipt;
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::setEventAtTime(
        ClockTicks const time,
        bool const event,
        ClockLookupMode const mode) {
    auto const resolved = _resolveClockTicks(time, mode);
    if (!resolved.has_value()) {
        return {.n_before = _storage.size(), .changed = false};
    }
    return setEventAtTime(*resolved, event);
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::removeInterval(
        TimeFrameInterval const & interval) {
    // Check read-only first when owning so missing intervals never trigger a spurious CoW detach
    if (auto const * owning_const = _storage.tryGetOwning()) {
        std::size_t const n_before = owning_const->size();
        auto const idx = owning_const->findByInterval(interval);
        if (!idx.has_value()) {
            _assertCacheCoherent();
            return {.n_before = n_before, .changed = false};
        }
        EntityId const removed_id = owning_const->getEntityId(*idx);
        auto * owning = _storage.tryGetMutableOwning();
        owning->removeAt(*idx);
        if (removed_id != EntityId{0}) {
            if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
                reg->markDeleted(removed_id);
            }
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
        return {.n_before = n_before,
                .splice_pos = *idx,
                .removed_in = 1U,
                .inserted_out = 0U,
                .changed = true};
    }

    // Non-owning storage: check before materializing into an independent detached copy
    if (!_storage.findByInterval(interval).has_value()) {
        _assertCacheCoherent();
        return {.n_before = _storage.size(), .changed = false};
    }
    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return {.n_before = _storage.size(), .changed = false};
    }
    std::size_t const n_before = owning->size();
    if (auto const idx = owning->findByInterval(interval)) {
        owning->removeAt(*idx);
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
        return {.n_before = n_before,
                .splice_pos = *idx,
                .removed_in = 1U,
                .inserted_out = 0U,
                .changed = true};
    }
    _assertCacheCoherent();
    return {.n_before = n_before, .changed = false};
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::removeInterval(
        ClockTicksInterval const & interval,
        ClockLookupMode const mode) {
    auto const resolved = _resolveClockTicksIntervalEndpoints(interval, mode);
    if (!resolved.has_value()) {
        return {.n_before = _storage.size(), .changed = false};
    }
    return removeInterval(*resolved);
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
    if (reg) {
        removed_ids.reserve(indices_to_remove.size());
        for (size_t const idx: indices_to_remove) {
            EntityId const eid = owning->getEntityId(idx);
            if (eid != EntityId{0}) {
                removed_ids.push_back(eid);
            }
        }
    }

    size_t const removed_count = owning->removeBySortedIndices(indices_to_remove);

    if (removed_count > 0) {
        if (reg && !removed_ids.empty()) {
            reg->markDeletedBatch(removed_ids, NotifyObservers::No);
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        notifyObservers();
    } else {
        _assertCacheCoherent();
    }

    return removed_count;
}

size_t DigitalIntervalSeries::removeIntervals(
        std::vector<ClockTicksInterval> const & intervals,
        ClockLookupMode const mode) {
    std::vector<TimeFrameInterval> resolved_intervals;
    resolved_intervals.reserve(intervals.size());
    for (auto const & interval: intervals) {
        if (auto const resolved = _resolveClockTicksIntervalEndpoints(interval, mode);
            resolved.has_value()) {
            resolved_intervals.push_back(*resolved);
        }
    }
    if (resolved_intervals.empty()) {
        return 0;
    }
    return removeIntervals(resolved_intervals);
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::_setEventAtTimeInternal(
        TimeFrameIndex time,
        bool const event) {
    assert(_layout == IntervalLayout::Disjoint && "setEventAtTime requires Disjoint layout");
    if (!event) {
        return _removeEventAtTimeInternal(time);
    }
    return _addEventInternal(TimeFrameInterval{time, time});
}

Neuralyzer::Entity::Lineage::SortedSpliceReceipt DigitalIntervalSeries::_removeEventAtTimeInternal(
        TimeFrameIndex const time) {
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
        return {.n_before = _storage.size(), .changed = false};
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return {.n_before = _storage.size(), .changed = false};
    }

    std::size_t const n_before = owning->size();
    size_t const i = *match_idx;
    TimeFrameInterval const existing = owning->getInterval(i);
    EntityId const existing_id = owning->getEntityId(i);
    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
    if (time == existing.start && time == existing.end) {
        if (reg && existing_id != EntityId{0}) {
            reg->markDeleted(existing_id);
        }
        owning->removeAt(i);
        return {.n_before = n_before,
                .splice_pos = i,
                .removed_in = 1U,
                .inserted_out = 0U,
                .changed = true};
    }
    if (time == existing.start) {
        TimeFrameIndex const new_start = time + TimeFrameIndex{1};
        owning->setInterval(i, TimeFrameInterval{new_start, existing.end});
        if (reg && existing_id != EntityId{0}) {
            reg->bumpVersion(existing_id);
        }
        return {.n_before = n_before,
                .splice_pos = i,
                .removed_in = 1U,
                .inserted_out = 1U,
                .changed = true};
    }
    if (time == existing.end) {
        owning->setInterval(i, TimeFrameInterval{existing.start, time - TimeFrameIndex{1}});
        if (reg && existing_id != EntityId{0}) {
            reg->bumpVersion(existing_id);
        }
        return {.n_before = n_before,
                .splice_pos = i,
                .removed_in = 1U,
                .inserted_out = 1U,
                .changed = true};
    }

    // Split the interval: tombstone parent EntityId and mint fresh child EntityIds
    auto const preceding_event = TimeFrameInterval{existing.start, time - TimeFrameIndex{1}};
    auto const following_event = TimeFrameInterval{time + TimeFrameIndex{1}, existing.end};
    if (reg && existing_id != EntityId{0}) {
        reg->markDeleted(existing_id);
    }
    owning->removeAt(i);

    std::array<EntityId, 2> split_ids{EntityId{0}, EntityId{0}};
    if (reg) {
        reg->mintElementIds(_identity.container_id, EntityKind::IntervalEntity, split_ids);
    }
    owning->addInterval(preceding_event, split_ids[0]);
    owning->addInterval(following_event, split_ids[1]);
    return {.n_before = n_before,
            .splice_pos = i,
            .removed_in = 1U,
            .inserted_out = 2U,
            .changed = true};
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
            EntityKind::IntervalEntity,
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

std::span<TimeFrameInterval const> DigitalIntervalSeries::owningIntervalsSpan() const noexcept {
    if (auto const * owning = _storage.tryGetOwning()) {
        return owning->intervalsSpan();
    }
    return {};
}

std::span<EntityId const> DigitalIntervalSeries::owningEntityIdsSpan() const noexcept {
    if (auto const * owning = _storage.tryGetOwning()) {
        return owning->entityIdsSpan();
    }
    return {};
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
    std::vector<EntityId> new_ids(owning->size(), EntityId{0});
    ++_identity.edit_version;
    EntityId const cid = registry->registerContainerWithElements(
            data_key,
            DataTraits::dm_data_type,
            clock_entity_id,
            _identity.edit_version,
            EntityKind::IntervalEntity,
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

    auto const existing_span = owning->entityIdsSpan();
    std::vector<EntityId> new_ids(existing_span.begin(), existing_span.end());
    reg->ensureContainerElementIds(
            _identity.container_id,
            EntityKind::IntervalEntity,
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
    return _copyByEntityIdsImpl(
                   target,
                   entity_ids,
                   notify,
                   nullptr,
                   nullptr,
                   /*build_receipt=*/false,
                   nullptr,
                   nullptr)
            .first;
}

Neuralyzer::Entity::Lineage::CopyReceipt DigitalIntervalSeries::copyByEntityIdsWithReceipt(
        DigitalIntervalSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        TimeFrame const * const src_time_frame,
        TimeFrame const * const dst_time_frame,
        std::unordered_set<EntityId> * const out_minted_or_expanded_dst_ids,
        std::vector<TimeFrameInterval> * const out_absorbed_dst_intervals) const {
    return _copyByEntityIdsImpl(
                   target,
                   entity_ids,
                   notify,
                   src_time_frame,
                   dst_time_frame,
                   /*build_receipt=*/true,
                   out_minted_or_expanded_dst_ids,
                   out_absorbed_dst_intervals)
            .second;
}

std::pair<std::size_t, Neuralyzer::Entity::Lineage::CopyReceipt>
DigitalIntervalSeries::_copyByEntityIdsImpl(
        DigitalIntervalSeries & target,
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        TimeFrame const * const src_time_frame,
        TimeFrame const * const dst_time_frame,
        bool const build_receipt,
        std::unordered_set<EntityId> * const out_minted_or_expanded_dst_ids,
        std::vector<TimeFrameInterval> * const out_absorbed_dst_intervals) const {
    if (out_minted_or_expanded_dst_ids != nullptr) {
        out_minted_or_expanded_dst_ids->clear();
    }
    if (out_absorbed_dst_intervals != nullptr) {
        out_absorbed_dst_intervals->clear();
    }

    std::size_t const n_src = _storage.size();
    if (entity_ids.empty() || n_src == 0U) {
        return {0U, {}};
    }

    bool const convert_clock =
            (src_time_frame != nullptr && dst_time_frame != nullptr &&
             src_time_frame != dst_time_frame);

    struct StagedIntervalCopy {
        TimeFrameInterval dst_iv;
        std::size_t src_idx;
    };
    std::vector<StagedIntervalCopy> staged;

    // Reads _storage directly across Owning, View, and Lazy backends with zero materialize() copies
    for (std::size_t s = 0U; s < n_src; ++s) {
        EntityId const eid = _storage.getEntityId(s);
        if (entity_ids.contains(eid)) {
            TimeFrameInterval dst_iv = _storage.getInterval(s);
            if (convert_clock) {
                dst_iv.start = convert_time_index(dst_iv.start, src_time_frame, dst_time_frame);
                dst_iv.end = convert_time_index(dst_iv.end, src_time_frame, dst_time_frame);
                if (dst_iv.end < dst_iv.start) {
                    std::swap(dst_iv.start, dst_iv.end);
                }
            }
            staged.push_back(StagedIntervalCopy{.dst_iv = dst_iv, .src_idx = s});
        }
    }

    std::size_t const matched_count = staged.size();
    if (matched_count == 0U) {
        return {0U, {}};
    }

    if (!build_receipt && out_minted_or_expanded_dst_ids == nullptr &&
        out_absorbed_dst_intervals == nullptr) {
        bool any_changed = false;
        for (StagedIntervalCopy const & item: staged) {
            if (auto const * dst_owning_const = target._storage.tryGetOwning()) {
                if (target._layout == IntervalLayout::Overlapping
                            ? dst_owning_const->findByInterval(item.dst_iv).has_value()
                            : dst_owning_const->containsInterval(item.dst_iv)) {
                    continue;
                }
            }
            if (target._addEventInternal(item.dst_iv).changed) {
                any_changed = true;
            }
        }
        if (any_changed) {
            target._identity.bumpVersion();
        }
        target._cacheOptimizationPointers();
        if (notify == NotifyObservers::Yes) {
            target.notifyObservers();
        }
        return {matched_count,
                Neuralyzer::Entity::Lineage::CopyReceipt{
                        .copied_count = any_changed ? matched_count : 0U}};
    }

    using Neuralyzer::Entity::Lineage::AffineBijection1To1;
    using Neuralyzer::Entity::Lineage::composeFlatIndexMappings;
    using Neuralyzer::Entity::Lineage::ContiguousIndexRun;
    using Neuralyzer::Entity::Lineage::CopyReceipt;
    using Neuralyzer::Entity::Lineage::MappingDescriptor;
    using Neuralyzer::Entity::Lineage::PiecewiseRunMap;

    std::size_t const n_dst_before = target._storage.size();
    MappingDescriptor dst_map =
            AffineBijection1To1{.element_count = n_dst_before, .src_offset = 0};
    std::vector<std::size_t> touched_curr_indices;
    std::vector<std::pair<std::size_t, std::size_t>> active_src_links;
    bool any_changed = false;
    std::size_t contributing_src_count = 0U;

    auto is_touched = [&touched_curr_indices](std::size_t const idx) noexcept {
        return std::ranges::find(touched_curr_indices, idx) != touched_curr_indices.end();
    };

    for (StagedIntervalCopy const & item: staged) {
        if (auto const * dst_owning_const = target._storage.tryGetOwning()) {
            if (target._layout == IntervalLayout::Overlapping) {
                if (auto const dup_idx = dst_owning_const->findByInterval(item.dst_iv);
                    dup_idx.has_value()) {
                    if (is_touched(*dup_idx)) {
                        active_src_links.emplace_back(*dup_idx, item.src_idx);
                        ++contributing_src_count;
                    }
                    continue;
                }
            } else {
                auto const [cand_begin, cand_end] =
                        dst_owning_const->getDisjointMergeCandidateRange(item.dst_iv);
                bool contained_in_existing = false;
                for (std::size_t i = cand_begin; i < cand_end; ++i) {
                    TimeFrameInterval const existing = dst_owning_const->getInterval(i);
                    if (is_contained(existing, item.dst_iv)) {
                        if (is_touched(i)) {
                            active_src_links.emplace_back(i, item.src_idx);
                            ++contributing_src_count;
                        }
                        contained_in_existing = true;
                        break;
                    }
                }
                if (contained_in_existing) {
                    continue;
                }
                if (out_absorbed_dst_intervals != nullptr) {
                    for (std::size_t i = cand_begin; i < cand_end; ++i) {
                        TimeFrameInterval const existing = dst_owning_const->getInterval(i);
                        if ((is_overlapping(existing, item.dst_iv) ||
                             is_contiguous(existing, item.dst_iv)) &&
                            !is_touched(i)) {
                            out_absorbed_dst_intervals->push_back(existing);
                        }
                    }
                }
            }
        }

        auto const splice = target._addEventInternal(item.dst_iv);
        if (!splice.changed) {
            continue;
        }
        any_changed = true;
        ++contributing_src_count;

        if (build_receipt && n_dst_before > 0U) {
            dst_map = composeFlatIndexMappings(dst_map, splice.toMappingDescriptor());
        }

        for (std::size_t & t_idx: touched_curr_indices) {
            if (splice.splice_pos <= t_idx && t_idx < splice.splice_pos + splice.removed_in) {
                t_idx = splice.splice_pos;
            } else if (t_idx >= splice.splice_pos + splice.removed_in) {
                t_idx = t_idx + splice.inserted_out - splice.removed_in;
            }
        }
        if (!is_touched(splice.splice_pos)) {
            touched_curr_indices.push_back(splice.splice_pos);
        }

        for (auto & [curr_d, s_idx]: active_src_links) {
            (void) s_idx;
            if (splice.splice_pos <= curr_d && curr_d < splice.splice_pos + splice.removed_in) {
                curr_d = splice.splice_pos;
            } else if (curr_d >= splice.splice_pos + splice.removed_in) {
                curr_d = curr_d + splice.inserted_out - splice.removed_in;
            }
        }
        active_src_links.emplace_back(splice.splice_pos, item.src_idx);
    }

    if (!any_changed) {
        target._assertCacheCoherent();
        if (notify == NotifyObservers::Yes) {
            target.notifyObservers();
        }
        return {matched_count, {}};
    }

    target._identity.bumpVersion();
    target._cacheOptimizationPointers();

    if (out_minted_or_expanded_dst_ids != nullptr) {
        for (std::size_t const curr_d: touched_curr_indices) {
            EntityId const eid = target.getStoredEntityId(curr_d);
            if (eid.isValid()) {
                out_minted_or_expanded_dst_ids->insert(eid);
            }
        }
    }

    if (notify == NotifyObservers::Yes) {
        target.notifyObservers();
    }

    if (!build_receipt) {
        return {matched_count, CopyReceipt{.copied_count = contributing_src_count}};
    }

    PiecewiseRunMap retained_or_absorbed;
    if (n_dst_before > 0U) {
        if (auto * pw = std::get_if<PiecewiseRunMap>(&dst_map)) {
            retained_or_absorbed = std::move(*pw);
        } else if (auto const * aff = std::get_if<AffineBijection1To1>(&dst_map);
                   aff != nullptr && aff->element_count > 0U && aff->src_offset >= 0) {
            retained_or_absorbed = PiecewiseRunMap({ContiguousIndexRun{
                    .dst_start = 0U,
                    .src_start = static_cast<std::size_t>(aff->src_offset),
                    .count = aff->element_count}});
        }
    }

    return {matched_count,
            CopyReceipt{
                    .copied_count = contributing_src_count,
                    .dst_from_src = PiecewiseRunMap::fromIndexPairs(active_src_links),
                    .dst_retained_or_absorbed = std::move(retained_or_absorbed)}};
}

std::size_t DigitalIntervalSeries::deleteByEntityIds(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    return _deleteByEntityIdsImpl(entity_ids, notify, /*build_receipt=*/false).removed_count;
}

Neuralyzer::Entity::Lineage::RemovalReceipt DigitalIntervalSeries::deleteByEntityIdsWithReceipt(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify) {
    return _deleteByEntityIdsImpl(entity_ids, notify, /*build_receipt=*/true);
}

Neuralyzer::Entity::Lineage::RemovalReceipt DigitalIntervalSeries::_deleteByEntityIdsImpl(
        std::unordered_set<EntityId> const & entity_ids,
        NotifyObservers const notify,
        bool const build_receipt) {
    std::size_t const n_before = _storage.size();
    if (entity_ids.empty() || n_before == 0U) {
        _assertCacheCoherent();
        return {};
    }

    std::vector<size_t> indices_to_remove;
    for (size_t i = 0; i < n_before; ++i) {
        EntityId const eid = _storage.getEntityId(i);
        if (eid != EntityId{0} && entity_ids.contains(eid)) {
            indices_to_remove.push_back(i);
        }
    }

    if (indices_to_remove.empty()) {
        _assertCacheCoherent();
        return {};
    }

    auto * owning = _ensureMutableOwning();
    if (!owning) {
        return {};
    }

    LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
    std::vector<EntityId> removed_ids;
    if (reg) {
        removed_ids.reserve(indices_to_remove.size());
        for (size_t const idx: indices_to_remove) {
            EntityId const eid = owning->getEntityId(idx);
            if (eid != EntityId{0}) {
                removed_ids.push_back(eid);
            }
        }
    }

    size_t const removed_count = owning->removeBySortedIndices(indices_to_remove);

    if (removed_count > 0) {
        if (reg && !removed_ids.empty()) {
            reg->markDeletedBatch(removed_ids, NotifyObservers::No);
        }
        _identity.bumpVersion();
        _cacheOptimizationPointers();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
        Neuralyzer::Entity::Lineage::RemovalReceipt receipt;
        receipt.removed_count = removed_count;
        if (build_receipt) {
            receipt.survivors =
                    Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1::fromErasedIndices(
                            n_before, indices_to_remove);
        }
        return receipt;
    }

    _assertCacheCoherent();
    return {};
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
        ClockTicksInterval const & interval) {
    if (!source) {
        return nullptr;
    }
    auto const resolved = source->_resolveClockTicksRange(interval);
    if (!resolved.has_value()) {
        return createView(source, TimeFrameIndex{1}, TimeFrameIndex{0});
    }
    return createView(source, resolved->start, resolved->end);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::shared_ptr<DigitalIntervalSeries> DigitalIntervalSeries::createView(
        std::shared_ptr<DigitalIntervalSeries const> const & source,
        ClockTicks const start,
        ClockTicks const end) {
    return createView(source, ClockTicksInterval{start, end});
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

std::optional<TimeFrameIndex> DigitalIntervalSeries::_resolveClockTicks(
        ClockTicks const time,
        ClockLookupMode const mode) const {
    if (!_time_frame) {
        return TimeFrameIndex{time.getValue()};
    }
    return _time_frame->resolveIndexAtTime(time, mode);
}

std::optional<TimeFrameInterval> DigitalIntervalSeries::_resolveClockTicksRange(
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

std::optional<TimeFrameInterval> DigitalIntervalSeries::_resolveClockTicksIntervalEndpoints(
        ClockTicksInterval const & interval,
        ClockLookupMode const mode) const {
    if (interval.start > interval.end) {
        return std::nullopt;
    }
    auto const start_idx = _resolveClockTicks(interval.start, mode);
    auto const end_idx = _resolveClockTicks(interval.end, mode);
    if (!start_idx.has_value() || !end_idx.has_value() || *start_idx > *end_idx) {
        return std::nullopt;
    }
    return TimeFrameInterval{*start_idx, *end_idx};
}

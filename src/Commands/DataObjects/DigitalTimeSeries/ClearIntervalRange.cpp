/**
 * @file ClearIntervalRange.cpp
 * @brief Implementation of the undoable `ClearIntervalRange` command.
 */

#include "ClearIntervalRange.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace commands {

ClearIntervalRange::ClearIntervalRange(ClearIntervalRangeParams p)
    : _params(std::move(p)) {}

std::string ClearIntervalRange::commandName() const { return "ClearIntervalRange"; }

std::string ClearIntervalRange::toJson() const { return rfl::json::write(_params); }

bool ClearIntervalRange::isUndoable() const { return true; }

CommandResult ClearIntervalRange::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("ClearIntervalRange requires CommandContext::data_manager");
    }
    if (_params.interval_key.empty()) {
        return CommandResult::error("ClearIntervalRange requires a non-empty interval_key");
    }
    if (_params.start_frame < 0 || _params.start_frame > _params.end_frame) {
        return CommandResult::error(
                "ClearIntervalRange requires 0 <= start_frame <= end_frame");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.interval_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "ClearIntervalRange: key '" + _params.interval_key + "' not found in DataManager");
    }

    auto series = ctx.data_manager->getData<DigitalIntervalSeries>(cid);
    if (!series) {
        return CommandResult::error(
                "ClearIntervalRange: key '" + _params.interval_key +
                "' is not a DigitalIntervalSeries");
    }
    if (series->isView() || series->isLazy()) {
        return CommandResult::error(
                "ClearIntervalRange: cannot mutate view or lazy DigitalIntervalSeries '" +
                _params.interval_key + "'");
    }
    if (series->layout() != IntervalLayout::Disjoint) {
        return CommandResult::error(
                "ClearIntervalRange requires IntervalLayout::Disjoint on '" +
                _params.interval_key + "'");
    }

    TimeFrameIndex const clear_start(_params.start_frame);
    TimeFrameIndex const clear_end(_params.end_frame);

    VersionedEntityId const before_vid = detail::snapshotContainerVersion(*ctx.data_manager, cid);
    std::vector<TimeFrameInterval> const before_ivs = detail::snapshotStoredIntervals(*series);
    std::vector<EntityId> const before_ids =
            detail::snapshotOrderedDiscreteIds(DataTypeVariant{series});

    // Binary search for the first interval with iv.end >= clear_start (disjoint intervals are sorted)
    auto const first_it = std::ranges::lower_bound(
            before_ivs,
            clear_start,
            {},
            [](TimeFrameInterval const & iv) { return iv.end; });
    auto const first_idx = static_cast<std::size_t>(first_it - before_ivs.begin());

    std::vector<TimeFrameInterval> overlapping_ivs;
    std::unordered_set<EntityId> overlapping_ids;
    std::vector<TimeFrameInterval> clipped_remainders;

    for (std::size_t i = first_idx; i < before_ivs.size(); ++i) {
        TimeFrameInterval const & iv = before_ivs[i];
        if (iv.start > clear_end) {
            break;
        }
        overlapping_ivs.push_back(iv);
        if (i < before_ids.size() && before_ids[i].isValid()) {
            overlapping_ids.insert(before_ids[i]);
        }
        if (iv.start < clear_start) {
            clipped_remainders.push_back(TimeFrameInterval{
                    iv.start, TimeFrameIndex(clear_start.getValue() - 1)});
        }
        if (iv.end > clear_end) {
            clipped_remainders.push_back(TimeFrameInterval{
                    TimeFrameIndex(clear_end.getValue() + 1), iv.end});
        }
    }

    if (!overlapping_ids.empty()) {
        static_cast<void>(series->deleteByEntityIds(
                overlapping_ids,
                clipped_remainders.empty() ? NotifyObservers::Yes : NotifyObservers::No));
        for (TimeFrameInterval const & rem: clipped_remainders) {
            series->addEvent(rem);
        }
        static_cast<void>(detail::commitIntervalMutationOpNode(
                *ctx.data_manager,
                before_vid,
                before_ivs,
                before_ids,
                *series,
                "ClearIntervalRange",
                toJson()));
    }

    _container_id = cid;
    _previous_overlapping_intervals = std::move(overlapping_ivs);
    _executed = true;
    return CommandResult::ok({_params.interval_key});
}

CommandResult ClearIntervalRange::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("ClearIntervalRange::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error(
                "ClearIntervalRange::undo requires CommandContext::data_manager");
    }

    if (_previous_overlapping_intervals.empty()) {
        _executed = false;
        return CommandResult::ok({_params.interval_key});
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.interval_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "ClearIntervalRange::undo: container '" + _params.interval_key + "' not found");
    }

    auto series = ctx.data_manager->getData<DigitalIntervalSeries>(target_cid);
    if (!series) {
        return CommandResult::error(
                "ClearIntervalRange::undo: container '" + _params.interval_key +
                "' is not a DigitalIntervalSeries");
    }

    VersionedEntityId const before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
    std::vector<TimeFrameInterval> const before_ivs = detail::snapshotStoredIntervals(*series);
    std::vector<EntityId> const before_ids =
            detail::snapshotOrderedDiscreteIds(DataTypeVariant{series});

    for (TimeFrameInterval const & orig_iv: _previous_overlapping_intervals) {
        series->addEvent(orig_iv);
    }

    static_cast<void>(detail::commitIntervalMutationOpNode(
            *ctx.data_manager,
            before_vid,
            before_ivs,
            before_ids,
            *series,
            "Undo(ClearIntervalRange)",
            toJson()));

    _previous_overlapping_intervals.clear();
    _executed = false;
    return CommandResult::ok({_params.interval_key});
}

}// namespace commands

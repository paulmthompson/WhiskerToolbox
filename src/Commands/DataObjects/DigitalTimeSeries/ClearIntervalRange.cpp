/**
 * @file ClearIntervalRange.cpp
 * @brief Implementation of the undoable `ClearIntervalRange` command.
 */

#include "ClearIntervalRange.hpp"

#include "Commands/MutationGuard.hpp"
#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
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
    auto const iv_span = series->owningIntervalsSpan();
    auto const id_span = series->owningEntityIdsSpan();
    std::size_t const n_before = iv_span.size();

    // Binary search for the first interval with iv.end >= clear_start (disjoint intervals are sorted)
    auto const first_it = std::ranges::lower_bound(
            iv_span,
            clear_start,
            {},
            [](TimeFrameInterval const & iv) { return iv.end; });
    auto const first_idx = static_cast<std::size_t>(first_it - iv_span.begin());

    std::vector<TimeFrameInterval> overlapping_ivs;
    std::unordered_set<EntityId> overlapping_ids;
    std::vector<TimeFrameInterval> clipped_remainders;
    bool has_left_rem = false;
    bool has_right_rem = false;
    std::size_t last_idx = first_idx;

    for (std::size_t i = first_idx; i < n_before; ++i) {
        TimeFrameInterval const & iv = iv_span[i];
        if (iv.start > clear_end) {
            break;
        }
        last_idx = i;
        overlapping_ivs.push_back(iv);
        if (i < id_span.size() && id_span[i].isValid()) {
            overlapping_ids.insert(id_span[i]);
        }
        if (iv.start < clear_start) {
            has_left_rem = true;
            clipped_remainders.push_back(TimeFrameInterval{
                    iv.start, TimeFrameIndex(clear_start.getValue() - 1)});
        }
        if (iv.end > clear_end) {
            has_right_rem = true;
            clipped_remainders.push_back(TimeFrameInterval{
                    TimeFrameIndex(clear_end.getValue() + 1), iv.end});
        }
    }

    auto const to_ticks = [&series](TimeFrameInterval const & iv) -> ClockTicksInterval {
        if (auto const tf = series->getTimeFrame();
            tf && tf->getTotalFrameCount() > 0) {
            return toClockTicksInterval(iv, *tf);
        }
        return ClockTicksInterval{ClockTicks{iv.start.getValue()}, ClockTicks{iv.end.getValue()}};
    };

    if (!overlapping_ivs.empty()) {
        CommandGuard const guard;
        Neuralyzer::Entity::Lineage::RemovalReceipt del_receipt;
        if (!overlapping_ids.empty()) {
            del_receipt = series->deleteByEntityIdsWithReceipt(
                    overlapping_ids,
                    clipped_remainders.empty() ? NotifyObservers::Yes : NotifyObservers::No);
        } else {
            for (TimeFrameInterval const & iv: overlapping_ivs) {
                static_cast<void>(series->removeInterval(to_ticks(iv)));
            }
        }
        if (!clipped_remainders.empty()) {
            static_cast<void>(
                    series->addIntervalsWithReceipt(clipped_remainders, NotifyObservers::Yes));
        }

        Neuralyzer::Entity::Lineage::MappingDescriptor mapping =
                Neuralyzer::Entity::Lineage::PiecewiseRunMap{};
        if (clipped_remainders.empty() && static_cast<bool>(del_receipt)) {
            mapping = std::move(del_receipt).toMappingDescriptor();
        } else {
            std::vector<Neuralyzer::Entity::Lineage::ContiguousIndexRun> runs;
            runs.reserve(2U);
            if (first_idx > 0U) {
                runs.push_back(Neuralyzer::Entity::Lineage::ContiguousIndexRun{
                        .dst_start = 0U,
                        .src_start = 0U,
                        .count = first_idx});
            }
            std::size_t const rem_count = clipped_remainders.size();
            if (last_idx + 1U < n_before) {
                runs.push_back(Neuralyzer::Entity::Lineage::ContiguousIndexRun{
                        .dst_start = first_idx + rem_count,
                        .src_start = last_idx + 1U,
                        .count = n_before - (last_idx + 1U)});
            }
            std::vector<Neuralyzer::Entity::Lineage::SparseIndexOutlier> outliers;
            outliers.reserve(rem_count);
            std::size_t rem_dst = first_idx;
            if (has_left_rem) {
                outliers.push_back(Neuralyzer::Entity::Lineage::SparseIndexOutlier{
                        .dst_idx = rem_dst++,
                        .src_idx = first_idx});
            }
            if (has_right_rem) {
                outliers.push_back(Neuralyzer::Entity::Lineage::SparseIndexOutlier{
                        .dst_idx = rem_dst++,
                        .src_idx = last_idx});
            }
            mapping = Neuralyzer::Entity::Lineage::PiecewiseRunMap(
                    std::move(runs), std::move(outliers));
        }

        static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                *ctx.data_manager,
                before_vid,
                std::move(mapping),
                Neuralyzer::Entity::Lineage::StepRecipe{
                        .operation_name = "ClearIntervalRange",
                        .params_json = toJson()}));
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
    std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor> restored_mapping;

    {
        CommandGuard const guard;
        restored_mapping = series->addIntervalsWithReceipt(
                _previous_overlapping_intervals, NotifyObservers::Yes);
    }

    if (restored_mapping.has_value()) {
        static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                *ctx.data_manager,
                before_vid,
                std::move(*restored_mapping),
                Neuralyzer::Entity::Lineage::StepRecipe{
                        .operation_name = "Undo(ClearIntervalRange)",
                        .params_json = toJson()}));
    }

    _previous_overlapping_intervals.clear();
    _executed = false;
    return CommandResult::ok({_params.interval_key});
}

}// namespace commands

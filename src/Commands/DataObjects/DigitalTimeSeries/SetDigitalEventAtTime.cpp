/**
 * @file SetDigitalEventAtTime.cpp
 * @brief Implementation of the undoable `SetDigitalEventAtTime` command.
 */

#include "SetDigitalEventAtTime.hpp"

#include "Commands/MutationGuard.hpp"
#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace commands {

namespace {

[[nodiscard]] bool applyDigitalEventAtTime(
        DataManager & dm,
        EntityId const cid,
        DigitalEventSeries & series,
        TimeFrameIndex const target,
        bool const want_present,
        std::string const & op_name,
        std::string const & params_json) {
    VersionedEntityId const before_vid = detail::snapshotContainerVersion(dm, cid);
    CommandGuard const guard;

    if (want_present) {
        std::array<TimeFrameIndex, 1> const single{target};
        if (auto run_map = series.addEventsWithReceipt(single, NotifyObservers::Yes);
            run_map.has_value()) {
            static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                    dm,
                    before_vid,
                    Neuralyzer::Entity::Lineage::MappingDescriptor{std::move(*run_map)},
                    Neuralyzer::Entity::Lineage::StepRecipe{
                            .operation_name = op_name,
                            .params_json = params_json}));
            return true;
        }
        return false;
    }

    auto const ev_span = series.owningEventsSpan();
    std::size_t const n_before = ev_span.size();
    auto const lb = std::ranges::lower_bound(ev_span, target);
    if (lb == ev_span.end() || *lb != target) {
        return false;
    }
    auto const erase_idx = static_cast<std::size_t>(lb - ev_span.begin());
    EntityId const erase_eid = series.getStoredEntityId(erase_idx);
    if (erase_eid.isValid()) {
        auto receipt = series.deleteByEntityIdsWithReceipt({erase_eid}, NotifyObservers::Yes);
        if (!receipt) {
            return false;
        }
        static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                dm,
                before_vid,
                std::move(receipt).toMappingDescriptor(),
                Neuralyzer::Entity::Lineage::StepRecipe{
                        .operation_name = op_name,
                        .params_json = params_json}));
        return true;
    }
    auto const series_tf = series.getTimeFrame();
    ClockTicks const target_ticks =
            (series_tf && series_tf->getTotalFrameCount() > 0)
                    ? series_tf->getTimeAtIndex(target)
                    : ClockTicks{target.getValue()};
    if (!series.removeEvent(target_ticks)) {
        return false;
    }
    static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
            dm,
            before_vid,
            Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1::fromErasedContiguousRange(
                    n_before, erase_idx, 1U),
            Neuralyzer::Entity::Lineage::StepRecipe{
                    .operation_name = op_name,
                    .params_json = params_json}));
    return true;
}

}// namespace

SetDigitalEventAtTime::SetDigitalEventAtTime(SetDigitalEventAtTimeParams p)
    : _params(std::move(p)) {}

std::string SetDigitalEventAtTime::commandName() const { return "SetDigitalEventAtTime"; }

std::string SetDigitalEventAtTime::toJson() const { return rfl::json::write(_params); }

bool SetDigitalEventAtTime::isUndoable() const { return true; }

CommandResult SetDigitalEventAtTime::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("SetDigitalEventAtTime requires CommandContext::data_manager");
    }
    if (_params.data_key.empty()) {
        return CommandResult::error("SetDigitalEventAtTime requires a non-empty data_key");
    }
    if (_params.time < 0) {
        return CommandResult::error("SetDigitalEventAtTime requires non-negative time");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "SetDigitalEventAtTime: key '" + _params.data_key + "' not found in DataManager");
    }

    auto series = ctx.data_manager->getData<DigitalEventSeries>(cid);
    if (!series) {
        return CommandResult::error(
                "SetDigitalEventAtTime: key '" + _params.data_key +
                "' is not a DigitalEventSeries");
    }
    if (series->isView() || series->isLazy() || series->storesRelativeTimes()) {
        return CommandResult::error(
                "SetDigitalEventAtTime: cannot mutate view, lazy, or relative-time "
                "DigitalEventSeries '" +
                _params.data_key + "'");
    }

    bool const changed = applyDigitalEventAtTime(
            *ctx.data_manager,
            cid,
            *series,
            TimeFrameIndex(_params.time),
            _params.present,
            "SetDigitalEventAtTime",
            toJson());

    _container_id = cid;
    _changed = changed;
    _executed = true;
    return CommandResult::ok({_params.data_key});
}

CommandResult SetDigitalEventAtTime::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("SetDigitalEventAtTime::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error(
                "SetDigitalEventAtTime::undo requires CommandContext::data_manager");
    }

    if (!_changed) {
        _executed = false;
        return CommandResult::ok({_params.data_key});
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.data_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "SetDigitalEventAtTime::undo: container '" + _params.data_key + "' not found");
    }

    auto series = ctx.data_manager->getData<DigitalEventSeries>(target_cid);
    if (!series) {
        return CommandResult::error(
                "SetDigitalEventAtTime::undo: container '" + _params.data_key +
                "' is not a DigitalEventSeries");
    }

    static_cast<void>(applyDigitalEventAtTime(
            *ctx.data_manager,
            target_cid,
            *series,
            TimeFrameIndex(_params.time),
            !_params.present,
            "Undo(SetDigitalEventAtTime)",
            toJson()));

    _changed = false;
    _executed = false;
    return CommandResult::ok({_params.data_key});
}

}// namespace commands

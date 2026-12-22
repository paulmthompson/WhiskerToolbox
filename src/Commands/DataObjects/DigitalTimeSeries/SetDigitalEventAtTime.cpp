/**
 * @file SetDigitalEventAtTime.cpp
 * @brief Implementation of the undoable `SetDigitalEventAtTime` command.
 */

#include "SetDigitalEventAtTime.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

#include <utility>

namespace commands {

namespace {

[[nodiscard]] bool hasStoredEventAtTime(
        DigitalEventSeries const & series,
        TimeFrameIndex target) {
    for (std::size_t i = 0U; i < series.size(); ++i) {
        if (series.getStoredEvent(i) == target) {
            return true;
        }
    }
    return false;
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

    TimeFrameIndex const target(_params.time);
    VersionedEntityId const before_vid = detail::snapshotContainerVersion(*ctx.data_manager, cid);
    std::vector<EntityId> const before_ids =
            detail::snapshotOrderedDiscreteIds(DataTypeVariant{series});

    bool changed = false;
    if (_params.present) {
        if (!hasStoredEventAtTime(*series, target)) {
            series->addEvent(target);
            changed = true;
            static_cast<void>(detail::commitElementRestorationOpNode(
                    *ctx.data_manager, before_vid, before_ids, "SetDigitalEventAtTime", toJson()));
        }
    } else {
        if (series->removeEvent(target)) {
            changed = true;
            static_cast<void>(detail::commitSurvivorDeletionOpNode(
                    *ctx.data_manager, before_vid, before_ids, "SetDigitalEventAtTime", toJson()));
        }
    }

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

    TimeFrameIndex const target(_params.time);
    VersionedEntityId const before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
    std::vector<EntityId> const before_ids =
            detail::snapshotOrderedDiscreteIds(DataTypeVariant{series});

    if (_params.present) {
        if (series->removeEvent(target)) {
            static_cast<void>(detail::commitSurvivorDeletionOpNode(
                    *ctx.data_manager,
                    before_vid,
                    before_ids,
                    "Undo(SetDigitalEventAtTime)",
                    toJson()));
        }
    } else {
        if (!hasStoredEventAtTime(*series, target)) {
            series->addEvent(target);
            static_cast<void>(detail::commitElementRestorationOpNode(
                    *ctx.data_manager,
                    before_vid,
                    before_ids,
                    "Undo(SetDigitalEventAtTime)",
                    toJson()));
        }
    }

    _changed = false;
    _executed = false;
    return CommandResult::ok({_params.data_key});
}

}// namespace commands

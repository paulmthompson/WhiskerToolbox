/**
 * @file SetTimeFrame.cpp
 * @brief Implementation of the SetTimeFrame command
 */

#include "SetTimeFrame.hpp"

#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <rfl/json.hpp>

namespace commands {

SetTimeFrame::SetTimeFrame(SetTimeFrameParams p)
    : _params(std::move(p)) {}

std::string SetTimeFrame::commandName() const { return "SetTimeFrame"; }

std::string SetTimeFrame::toJson() const { return rfl::json::write(_params); }

bool SetTimeFrame::isUndoable() const { return true; }

CommandResult SetTimeFrame::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    if (_params.data_key.empty() || _params.time_key.empty()) {
        return CommandResult::error("data_key and time_key must be non-empty");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "Data key '" + _params.data_key + "' not found in DataManager");
    }

    EntityId const new_clock_id = ctx.data_manager->resolveTimeKey(TimeKey(_params.time_key));
    if (!new_clock_id.isValid()) {
        return CommandResult::error(
                "TimeFrame key '" + _params.time_key + "' not found in DataManager");
    }

    EntityId const prev_clock_id = ctx.data_manager->getClockId(cid);
    if (!ctx.data_manager->setTimeKey(cid, new_clock_id)) {
        return CommandResult::error(
                "Failed to rebind TimeFrame for '" + _params.data_key + "'");
    }

    _container_id = cid;
    _previous_clock_id = prev_clock_id;
    _executed = true;
    return CommandResult::ok({_params.data_key});
}

CommandResult SetTimeFrame::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("SetTimeFrame::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.data_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "Target container '" + _params.data_key + "' not found during undo");
    }
    if (!_previous_clock_id.isValid() || !ctx.data_manager->hasTime(_previous_clock_id)) {
        return CommandResult::error("Previous TimeFrame clock not found during undo");
    }

    if (!ctx.data_manager->setTimeKey(target_cid, _previous_clock_id)) {
        return CommandResult::error(
                "Failed to restore previous TimeFrame for '" + _params.data_key + "'");
    }

    _executed = false;
    return CommandResult::ok({_params.data_key});
}

}// namespace commands

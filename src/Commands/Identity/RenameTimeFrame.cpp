/**
 * @file RenameTimeFrame.cpp
 * @brief Implementation of the RenameTimeFrame command
 */

#include "RenameTimeFrame.hpp"

#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <rfl/json.hpp>

namespace commands {

RenameTimeFrame::RenameTimeFrame(RenameTimeFrameParams p)
    : _params(std::move(p)) {}

std::string RenameTimeFrame::commandName() const { return "RenameTimeFrame"; }

std::string RenameTimeFrame::toJson() const { return rfl::json::write(_params); }

bool RenameTimeFrame::isUndoable() const { return true; }

CommandResult RenameTimeFrame::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }
    if (_params.old_time_key.empty() || _params.new_time_key.empty()) {
        return CommandResult::error("old_time_key and new_time_key must be non-empty");
    }

    EntityId const clock_id = ctx.data_manager->resolveTimeKey(TimeKey(_params.old_time_key));
    if (!clock_id.isValid()) {
        return CommandResult::error(
                "TimeFrame key '" + _params.old_time_key + "' not found in DataManager");
    }

    if (_params.old_time_key == _params.new_time_key) {
        _clock_id = clock_id;
        _was_noop = true;
        _executed = true;
        return CommandResult::ok({_params.new_time_key});
    }

    if (ctx.data_manager->hasTime(TimeKey(_params.new_time_key)) ||
        reg->findTimeFrameByKey(_params.new_time_key).isValid()) {
        return CommandResult::error(
                "Destination TimeFrame key '" + _params.new_time_key + "' already exists");
    }

    if (!reg->renameContainer(clock_id, _params.new_time_key, NotifyObservers::Yes)) {
        return CommandResult::error(
                "Failed to rename TimeFrame key '" + _params.old_time_key + "' to '" +
                _params.new_time_key + "'");
    }

    _clock_id = clock_id;
    _was_noop = false;
    _executed = true;
    return CommandResult::ok({_params.old_time_key, _params.new_time_key});
}

CommandResult RenameTimeFrame::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("RenameTimeFrame::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }

    if (_was_noop) {
        _executed = false;
        return CommandResult::ok({_params.old_time_key});
    }

    EntityId const target_clock_id =
            ctx.data_manager->hasTime(_clock_id)
                    ? _clock_id
                    : ctx.data_manager->resolveTimeKey(TimeKey(_params.new_time_key));
    if (!target_clock_id.isValid()) {
        return CommandResult::error(
                "Renamed TimeFrame '" + _params.new_time_key + "' not found during undo");
    }
    if (ctx.data_manager->hasTime(TimeKey(_params.old_time_key)) ||
        reg->findTimeFrameByKey(_params.old_time_key).isValid()) {
        return CommandResult::error(
                "Original TimeFrame key '" + _params.old_time_key +
                "' is already occupied during undo");
    }

    if (!reg->renameContainer(target_clock_id, _params.old_time_key, NotifyObservers::Yes)) {
        return CommandResult::error(
                "Failed to restore TimeFrame key '" + _params.old_time_key + "' during undo");
    }

    _executed = false;
    return CommandResult::ok({_params.new_time_key, _params.old_time_key});
}

}// namespace commands

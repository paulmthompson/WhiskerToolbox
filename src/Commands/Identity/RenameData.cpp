/**
 * @file RenameData.cpp
 * @brief Implementation of the RenameData command
 */

#include "RenameData.hpp"

#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Observer/Observer_Data.hpp"

#include <rfl/json.hpp>

namespace commands {

RenameData::RenameData(RenameDataParams p)
    : _params(std::move(p)) {}

std::string RenameData::commandName() const { return "RenameData"; }

std::string RenameData::toJson() const { return rfl::json::write(_params); }

bool RenameData::isUndoable() const { return true; }

CommandResult RenameData::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }
    if (_params.old_key.empty() || _params.new_key.empty()) {
        return CommandResult::error("old_key and new_key must be non-empty");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.old_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "Data key '" + _params.old_key + "' not found in DataManager");
    }

    if (_params.old_key == _params.new_key) {
        _container_id = cid;
        _was_noop = true;
        _executed = true;
        return CommandResult::ok({_params.new_key});
    }

    if (ctx.data_manager->hasData(_params.new_key) ||
        reg->findContainerByKey(_params.new_key).isValid()) {
        return CommandResult::error(
                "Destination data key '" + _params.new_key + "' already exists");
    }

    if (!reg->renameContainer(cid, _params.new_key, NotifyObservers::Yes)) {
        return CommandResult::error(
                "Failed to rename data key '" + _params.old_key + "' to '" + _params.new_key + "'");
    }

    _container_id = cid;
    _was_noop = false;
    _executed = true;
    return CommandResult::ok({_params.old_key, _params.new_key});
}

CommandResult RenameData::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("RenameData::undo called before execute");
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
        return CommandResult::ok({_params.old_key});
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.new_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "Renamed container '" + _params.new_key + "' not found during undo");
    }
    if (ctx.data_manager->hasData(_params.old_key) ||
        reg->findContainerByKey(_params.old_key).isValid()) {
        return CommandResult::error(
                "Original data key '" + _params.old_key + "' is already occupied during undo");
    }

    if (!reg->renameContainer(target_cid, _params.old_key, NotifyObservers::Yes)) {
        return CommandResult::error(
                "Failed to restore data key '" + _params.old_key + "' during undo");
    }

    _executed = false;
    return CommandResult::ok({_params.new_key, _params.old_key});
}

}// namespace commands

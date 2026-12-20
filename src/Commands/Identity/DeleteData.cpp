/**
 * @file DeleteData.cpp
 * @brief Implementation of the DeleteData command
 */

#include "DeleteData.hpp"

#include "Core/CommandContext.hpp"

#include "Commands/MutationGuard.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"

#include <rfl/json.hpp>

namespace commands {

DeleteData::DeleteData(DeleteDataParams p)
    : _params(std::move(p)) {}

std::string DeleteData::commandName() const { return "DeleteData"; }

std::string DeleteData::toJson() const { return rfl::json::write(_params); }

bool DeleteData::isUndoable() const { return true; }

CommandResult DeleteData::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }
    if (_params.data_key.empty()) {
        return CommandResult::error("data_key must be non-empty");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "Data key '" + _params.data_key + "' not found in DataManager");
    }

    auto variant_opt = ctx.data_manager->getDataVariant(cid);
    if (!variant_opt.has_value()) {
        return CommandResult::error(
                "Data variant for '" + _params.data_key + "' not found in DataManager");
    }

    EntityId const clock_id = ctx.data_manager->getClockId(cid);
    TimeKey const tk = ctx.data_manager->getTimeKey(cid);
    ContainerOrigin const origin =
            reg->containerOrigin(cid).value_or(ContainerOrigin::ManualInMemory);

    CommandGuard const guard;
    if (!ctx.data_manager->deleteData(cid)) {
        return CommandResult::error(
                "Failed to delete data key '" + _params.data_key + "'");
    }

    _saved_variant = std::move(variant_opt);
    _saved_clock_id = clock_id;
    _saved_time_key = tk;
    _saved_origin = origin;
    _executed = true;
    return CommandResult::ok({_params.data_key});
}

CommandResult DeleteData::undo(CommandContext const & ctx) {
    if (!_executed || !_saved_variant.has_value()) {
        return CommandResult::error("DeleteData::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }

    TimeKey restore_tk{""};
    if (_saved_clock_id.isValid() && ctx.data_manager->hasTime(_saved_clock_id)) {
        restore_tk = TimeKey(reg->containerName(_saved_clock_id));
    }
    if (restore_tk.empty() && !_saved_time_key.empty() &&
        ctx.data_manager->hasTime(_saved_time_key)) {
        restore_tk = _saved_time_key;
    }
    if (restore_tk.empty()) {
        return CommandResult::error(
                "Cannot undo DeleteData for '" + _params.data_key +
                "': original TimeFrame clock is no longer hosted");
    }

    CommandGuard const guard;
    ContainerWriteResult const res = ctx.data_manager->writeData(
            _params.data_key,
            *_saved_variant,
            restore_tk,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = _saved_origin});
    if (!res.ok()) {
        return CommandResult::error(
                "Cannot undo DeleteData for '" + _params.data_key +
                "': destination key already exists or could not be registered");
    }

    _saved_variant.reset();
    _executed = false;
    return CommandResult::ok({_params.data_key});
}

}// namespace commands

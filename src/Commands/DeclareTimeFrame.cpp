/**
 * @file DeclareTimeFrame.cpp
 * @brief Implementation of the DeclareTimeFrame command.
 */

#include "DeclareTimeFrame.hpp"

#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <memory>
#include <rfl/json.hpp>
#include <utility>

namespace commands {

DeclareTimeFrame::DeclareTimeFrame(DeclareTimeFrameParams p)
    : _params(std::move(p)) {}

std::string DeclareTimeFrame::commandName() const {
    return "DeclareTimeFrame";
}

std::string DeclareTimeFrame::toJson() const {
    return rfl::json::write(_params);
}

CommandResult DeclareTimeFrame::execute(CommandContext const & ctx) {
    _executed = false;
    _created_stub = false;
    _declared_clock_id = EntityId{0};

    if (!ctx.data_manager) {
        return CommandResult::error("DeclareTimeFrame requires CommandContext::data_manager");
    }
    if (_params.time_key.empty()) {
        return CommandResult::error("DeclareTimeFrame requires a non-empty time_key");
    }

    TimeKey const key(_params.time_key);
    bool const reject_populated = _params.reject_if_populated.value_or(false);

    if (ctx.data_manager->hasTime(key)) {
        auto const existing_tf = ctx.data_manager->getTime(key);
        if (reject_populated && existing_tf != nullptr && existing_tf->getTotalFrameCount() > 0) {
            return CommandResult::error(
                    "DeclareTimeFrame: TimeFrame '" + _params.time_key +
                    "' already exists and is populated");
        }
        _created_stub = false;
        _declared_clock_id = ctx.data_manager->resolveTimeKey(key);
        _executed = true;
        return CommandResult::ok({_params.time_key});
    }

    auto stub_tf = std::make_shared<TimeFrame>();
    if (!ctx.data_manager->setTime(
                key, std::move(stub_tf), /*overwrite=*/false, ContainerOrigin::ManualInMemory)) {
        return CommandResult::error(
                "DeclareTimeFrame: failed to register stub TimeFrame '" + _params.time_key + "'");
    }

    _created_stub = true;
    _declared_clock_id = ctx.data_manager->resolveTimeKey(key);
    _executed = true;
    return CommandResult::ok({_params.time_key});
}

CommandResult DeclareTimeFrame::undo(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DeclareTimeFrame::undo requires CommandContext::data_manager");
    }
    if (!_executed) {
        return CommandResult::error("DeclareTimeFrame was not executed successfully");
    }

    std::string live_tk = _params.time_key;
    auto const * reg = ctx.data_manager->getEntityRegistry();
    if (_declared_clock_id.isValid() && ctx.data_manager->hasTime(_declared_clock_id) &&
        reg != nullptr) {
        std::string const resolved_name = reg->containerName(_declared_clock_id);
        if (!resolved_name.empty()) {
            live_tk = resolved_name;
        }
    }

    if (!_created_stub) {
        _executed = false;
        return CommandResult::ok({std::move(live_tk)});
    }

    TimeKey const live_key(live_tk);
    for (EntityId const cid: ctx.data_manager->getAllContainerIds()) {
        bool const references_clock =
                (_declared_clock_id.isValid() &&
                 ctx.data_manager->getClockId(cid) == _declared_clock_id) ||
                (!_declared_clock_id.isValid() &&
                 ctx.data_manager->getTimeKey(cid) == live_key);
        if (references_clock) {
            return CommandResult::error(
                    "DeclareTimeFrame::undo: cannot remove declared TimeFrame '" + live_tk +
                    "' while live containers still reference it");
        }
    }

    if (_declared_clock_id.isValid() && ctx.data_manager->hasTime(_declared_clock_id)) {
        ctx.data_manager->removeTime(_declared_clock_id);
    } else {
        ctx.data_manager->removeTime(live_key);
    }

    _created_stub = false;
    _declared_clock_id = EntityId{0};
    _executed = false;
    return CommandResult::ok({std::move(live_tk)});
}

}// namespace commands

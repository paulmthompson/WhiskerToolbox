/**
 * @file CommandDispatcher.cpp
 * @brief Implementation of the session CommandDispatcher facade.
 */

#include "Commands/Core/CommandDispatcher.hpp"

#include "Commands/Core/CommandDescriptor.hpp"
#include "TimeController/TimeController.hpp"

#include <rfl/json.hpp>

#include <utility>
#include <vector>

namespace commands {

CommandDispatcher::CommandDispatcher(
        std::shared_ptr<DataManager> data_manager,
        TimeController * const time_controller)
    : _data_manager(std::move(data_manager)),
      _time_controller(time_controller) {}

void CommandDispatcher::setTimeController(TimeController * const time_controller) noexcept {
    _time_controller = time_controller;
}

void CommandDispatcher::setUndoableCommandSink(UndoableCommandSink sink) {
    _undo_sink = std::move(sink);
}

void CommandDispatcher::addObserver(ICommandObserver * const observer) {
    _observer_hub.addObserver(observer);
}

void CommandDispatcher::removeObserver(ICommandObserver * const observer) noexcept {
    _observer_hub.removeObserver(observer);
}

CommandContext CommandDispatcher::makeContext(
        std::map<std::string, std::string> extra_runtime_vars) {
    CommandContext ctx;
    ctx.data_manager = _data_manager;
    ctx.time_controller = _time_controller;
    ctx.observer = &_observer_hub;

    if (_time_controller != nullptr) {
        ctx.runtime_variables["current_frame"] =
                std::to_string(_time_controller->currentTimeIndex().getValue());
        ctx.runtime_variables["current_time_key"] =
                _time_controller->activeTimeKey().str();
    }

    for (auto & [key, value]: extra_runtime_vars) {
        ctx.runtime_variables.insert_or_assign(key, std::move(value));
    }

    return ctx;
}

SequenceResult CommandDispatcher::dispatchSequence(
        CommandSequenceDescriptor const & seq,
        bool const stop_on_error,
        std::map<std::string, std::string> extra_runtime_vars) {
    auto ctx = makeContext(std::move(extra_runtime_vars));
    auto seq_result = executeSequence(seq, ctx, stop_on_error);

    if (seq_result.result.success && _undo_sink) {
        std::vector<std::unique_ptr<ICommand>> remaining;
        remaining.reserve(seq_result.executed_commands.size());
        for (auto & cmd: seq_result.executed_commands) {
            if (cmd && cmd->isUndoable()) {
                _undo_sink(std::move(cmd));
            } else if (cmd) {
                remaining.push_back(std::move(cmd));
            }
        }
        seq_result.executed_commands = std::move(remaining);
    }

    return seq_result;
}

CommandResult CommandDispatcher::dispatchSingle(
        std::string const & command_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & params_json,
        std::map<std::string, std::string> extra_runtime_vars) {
    CommandDescriptor desc;
    desc.command_name = command_name;

    if (!params_json.empty()) {
        auto parsed = rfl::json::read<rfl::Generic>(params_json);
        if (parsed) {
            desc.parameters = std::move(parsed.value());
        }
    }

    CommandSequenceDescriptor seq;
    seq.commands = {std::move(desc)};

    auto seq_result = dispatchSequence(seq, /*stop_on_error=*/true, std::move(extra_runtime_vars));
    return seq_result.result;
}

}// namespace commands

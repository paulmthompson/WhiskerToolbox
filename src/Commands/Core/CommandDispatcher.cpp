/**
 * @file CommandDispatcher.cpp
 * @brief Implementation of the session CommandDispatcher facade.
 */

#include "Commands/Core/CommandDispatcher.hpp"

#include "Commands/Core/CommandDescriptor.hpp"
#include "DataManager/Commands/MutationGuard.hpp"
#include "TimeController/TimeController.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <ranges>
#include <utility>
#include <vector>

namespace commands {

namespace {

/**
 * @brief Internal composite `ICommand` bundling multiple succeeded undoable commands into a
 *        single atomic LIFO undo (and forward redo) step.
 */
class CompositeUndoCommand final : public ICommand {
public:
    CompositeUndoCommand(
            std::string sequence_name,
            std::vector<std::unique_ptr<ICommand>> commands)
        : _sequence_name(std::move(sequence_name)),
          _commands(std::move(commands)) {}

    [[nodiscard]] std::string commandName() const override {
        return "CompositeUndoCommand";
    }

    [[nodiscard]] std::string toJson() const override {
        nlohmann::json root = nlohmann::json::object();
        if (!_sequence_name.empty()) {
            root["name"] = _sequence_name;
        }
        nlohmann::json arr = nlohmann::json::array();
        for (auto const & cmd: _commands) {
            if (!cmd) {
                continue;
            }
            nlohmann::json entry = nlohmann::json::object();
            entry["command_name"] = cmd->commandName();
            auto parsed = nlohmann::json::parse(cmd->toJson(), nullptr, false);
            if (!parsed.is_discarded()) {
                entry["parameters"] = std::move(parsed);
            }
            arr.push_back(std::move(entry));
        }
        root["commands"] = std::move(arr);
        return root.dump();
    }

    [[nodiscard]] bool isMutating() const override {
        return std::ranges::any_of(_commands,
                                   [](auto const & cmd) { return cmd && cmd->isMutating(); });
    }

    [[nodiscard]] bool isUndoable() const override {
        return !_commands.empty();
    }

    CommandResult execute(CommandContext const & ctx) override {
        if (_commands.empty()) {
            return CommandResult::error("CompositeUndoCommand contains no commands");
        }
        if (_is_executed) {
            return CommandResult::error("CompositeUndoCommand is already in an executed state");
        }

        CommandContext inner_ctx = ctx;
        inner_ctx.nesting_depth = ctx.nesting_depth + 1U;

        std::vector<std::string> affected_keys;
        for (std::size_t i = 0; i < _commands.size(); ++i) {
            auto & sub_cmd = _commands[i];
            if (!sub_cmd) {
                continue;
            }
            std::string const sub_name = sub_cmd->commandName();
            std::string const sub_json = sub_cmd->toJson();
            CommandDispatchInfo const info{
                    .command_name = sub_name,
                    .effective_params_json = sub_json,
                    .sequence_index = i,
                    .nesting_depth = inner_ctx.nesting_depth};
            if (inner_ctx.observer != nullptr) {
                inner_ctx.observer->beforeExecute(info, inner_ctx);
            }
            CommandResult res;
            {
                [[maybe_unused]] CommandGuard const guard(sub_cmd->isMutating());
                res = sub_cmd->execute(inner_ctx);
            }
            if (inner_ctx.observer != nullptr) {
                inner_ctx.observer->afterExecute(info, *sub_cmd, res, inner_ctx);
            }
            if (!res.success) {
                return CommandResult::error(
                        "Redo failed for sub-command '" + sub_name + "': " + res.error_message);
            }
            affected_keys.insert(
                    affected_keys.end(),
                    res.affected_keys.begin(),
                    res.affected_keys.end());
        }

        _is_executed = true;
        return CommandResult::ok(std::move(affected_keys));
    }

    CommandResult undo(CommandContext const & ctx) override {
        if (_commands.empty()) {
            return CommandResult::error("CompositeUndoCommand contains no commands");
        }
        if (!_is_executed) {
            return CommandResult::error("CompositeUndoCommand is not in an executed state");
        }

        CommandContext inner_ctx = ctx;
        inner_ctx.nesting_depth = ctx.nesting_depth + 1U;

        std::vector<std::string> undone_keys;
        std::size_t undo_index = 0U;
        for (auto & sub_cmd: std::ranges::reverse_view(_commands)) {
            if (!sub_cmd || !sub_cmd->isUndoable()) {
                continue;
            }
            auto res = undoCommand(*sub_cmd, inner_ctx, undo_index++);
            if (!res.success) {
                return CommandResult::error(
                        "Undo failed for sub-command '" +
                        sub_cmd->commandName() + "': " + res.error_message);
            }
            undone_keys.insert(
                    undone_keys.end(),
                    res.affected_keys.begin(),
                    res.affected_keys.end());
        }

        _is_executed = false;
        return CommandResult::ok(std::move(undone_keys));
    }

private:
    std::string _sequence_name;
    std::vector<std::unique_ptr<ICommand>> _commands;
    bool _is_executed = true;
};

}// namespace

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
        std::map<std::string, std::string> extra_runtime_vars,
        SequenceUndoPolicy const undo_policy) {
    auto ctx = makeContext(std::move(extra_runtime_vars));
    auto seq_result = executeSequence(seq, ctx, stop_on_error);

    if (_undo_sink) {
        switch (undo_policy) {
            case SequenceUndoPolicy::PerCommand: {
                if (seq_result.result.success) {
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
                break;
            }
            case SequenceUndoPolicy::AtomicComposite: {
                std::vector<std::unique_ptr<ICommand>> undoable_cmds;
                std::vector<std::unique_ptr<ICommand>> remaining;
                undoable_cmds.reserve(seq_result.executed_commands.size());
                remaining.reserve(seq_result.executed_commands.size());
                for (auto & cmd: seq_result.executed_commands) {
                    if (cmd && cmd->isUndoable()) {
                        undoable_cmds.push_back(std::move(cmd));
                    } else if (cmd) {
                        remaining.push_back(std::move(cmd));
                    }
                }
                seq_result.executed_commands = std::move(remaining);
                if (!undoable_cmds.empty()) {
                    _undo_sink(std::make_unique<CompositeUndoCommand>(
                            seq.name.value_or(""),
                            std::move(undoable_cmds)));
                }
                break;
            }
            case SequenceUndoPolicy::Suppress:
                break;
        }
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

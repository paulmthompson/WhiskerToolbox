/**
 * @file ForEachKey.cpp
 * @brief Implementation of the ForEachKey meta-command
 */

#include "ForEachKey.hpp"

#include "Core/CommandContext.hpp"
#include "Core/SequenceExecution.hpp"

#include <algorithm>
#include <ranges>
#include <rfl/json.hpp>
#include <string_view>
#include <utility>

namespace commands {

ForEachKey::ForEachKey(ForEachKeyParams p)
    : _params(std::move(p)) {}

std::string ForEachKey::commandName() const { return "ForEachKey"; }

std::string ForEachKey::toJson() const { return rfl::json::write(_params); }

bool ForEachKey::isMutating() const {
    return std::ranges::any_of(_executed_commands,
                               [](auto const & cmd) { return cmd->isMutating(); });
}

bool ForEachKey::isUndoable() const {
    return !_executed_commands.empty() &&
           std::ranges::all_of(_executed_commands,
                               [](auto const & cmd) { return cmd->isUndoable(); });
}

CommandResult ForEachKey::execute(CommandContext const & ctx) {
    _executed_commands.clear();
    if (_params.items.empty() || _params.commands.empty()) {
        return CommandResult::ok();
    }

    CommandSequenceDescriptor sub_seq;
    sub_seq.commands = _params.commands;

    std::vector<std::string> all_affected_keys;

    for (auto const & item: _params.items) {
        CommandContext inner_ctx = ctx;
        inner_ctx.runtime_variables[_params.variable] = item;
        inner_ctx.nesting_depth = ctx.nesting_depth + 1U;

        SequenceResult item_result =
                executeSequence(sub_seq, inner_ctx, /*stop_on_error=*/true);
        for (auto & executed_cmd: item_result.executed_commands) {
            _executed_commands.push_back(std::move(executed_cmd));
        }

        if (!item_result.result.success) {
            std::string err = item_result.result.error_message;
            constexpr std::string_view kUnknownPrefix = "Unknown command ";
            if (err.starts_with(kUnknownPrefix)) {
                err.replace(0U, kUnknownPrefix.size(), "Unknown sub-command ");
            }
            std::string msg = "ForEachKey (";
            msg.append(_params.variable).append("=").append(item).append("): ").append(err);
            return CommandResult::error(std::move(msg));
        }

        all_affected_keys.insert(
                all_affected_keys.end(),
                item_result.result.affected_keys.begin(),
                item_result.result.affected_keys.end());
    }

    return CommandResult::ok(std::move(all_affected_keys));
}

CommandResult ForEachKey::undo(CommandContext const & ctx) {
    CommandContext inner_ctx = ctx;
    inner_ctx.nesting_depth = ctx.nesting_depth + 1U;
    std::size_t undo_index = 0U;

    for (auto & executed_command: std::ranges::reverse_view(_executed_commands)) {
        if (executed_command->isUndoable()) {
            auto const result = undoCommand(*executed_command, inner_ctx, undo_index++);
            if (!result.success) {
                return CommandResult::error(
                        "Undo failed for sub-command '" +
                        executed_command->commandName() + "': " + result.error_message);
            }
        }
    }
    _executed_commands.clear();
    return CommandResult::ok();
}

}// namespace commands

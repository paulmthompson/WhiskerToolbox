/**
 * @file SequenceExecution.cpp
 * @brief Implementation of command sequence execution with variable substitution
 */

#include "SequenceExecution.hpp"

#include "CommandDescriptor.hpp"
#include "CommandFactory.hpp"
#include "CommandRecorder.hpp"
#include "ICommand.hpp"
#include "ICommandObserver.hpp"
#include "VariableSubstitution.hpp"

#include "DataManager/Commands/MutationGuard.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>
#include <utility>
#include <vector>

namespace commands {

namespace {

[[nodiscard]] bool hasTemplatePlaceholder(std::string const & value) {
    return value.find("${") != std::string::npos;
}

void transformCommandPathFields(nlohmann::json & root_params,
                                std::string const & root_command_name,
                                std::filesystem::path const & base_dir,
                                bool make_relative) {
    struct Entry {
        nlohmann::json * params;
        std::string command_name;
    };

    std::vector<Entry> worklist;
    worklist.push_back(Entry{.params = &root_params, .command_name = root_command_name});

    while (!worklist.empty()) {
        auto current = std::move(worklist.back());
        worklist.pop_back();

        auto & cmd_obj = *current.params;
        if (!cmd_obj.is_object()) {
            continue;
        }

        auto transformKey = [&](char const * key) {
            if (!cmd_obj.contains(key) || !cmd_obj[key].is_string()) {
                return;
            }
            auto const raw = cmd_obj[key].get<std::string>();
            if (raw.empty() || hasTemplatePlaceholder(raw)) {
                return;
            }

            std::filesystem::path const p(raw);
            if (make_relative) {
                if (!p.is_absolute()) {
                    return;
                }
                auto const norm_base = std::filesystem::absolute(base_dir).lexically_normal();
                auto const norm_p = p.lexically_normal();
                auto const rel = norm_p.lexically_relative(norm_base);
                if (!rel.empty()) {
                    auto const rel_str = rel.generic_string();
                    if (!rel_str.starts_with("..")) {
                        cmd_obj[key] = rel_str;
                    }
                }
            } else {
                if (!p.is_absolute()) {
                    cmd_obj[key] = (base_dir / p).lexically_normal().string();
                }
            }
        };

        if (current.command_name == "LoadData") {
            transformKey("filepath");
        } else if (current.command_name == "SaveData") {
            transformKey("path");
        } else if (current.command_name == "RunTransformsV2Pipeline" ||
                   current.command_name == "RunTransformsV2PipelineAtTime") {
            transformKey("pipeline_path");
        } else if (current.command_name == "ForEachKey" && cmd_obj.contains("commands") &&
                   cmd_obj["commands"].is_array()) {
            for (auto & sub: cmd_obj["commands"]) {
                if (sub.is_object() && sub.contains("command_name") &&
                    sub["command_name"].is_string() && sub.contains("parameters") &&
                    sub["parameters"].is_object()) {
                    worklist.push_back(Entry{
                            .params = &sub["parameters"],
                            .command_name = sub["command_name"].get<std::string>(),
                    });
                }
            }
        }
    }
}

CommandSequenceDescriptor transformSequencePaths(CommandSequenceDescriptor const & seq,
                                                 std::filesystem::path const & base_dir,
                                                 bool make_relative) {
    if (base_dir.empty()) {
        return seq;
    }

    CommandSequenceDescriptor out = seq;
    for (auto & desc: out.commands) {
        if (!desc.parameters.has_value()) {
            continue;
        }
        auto const json_str = rfl::json::write(desc.parameters.value());
        auto parsed = nlohmann::json::parse(json_str, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            continue;
        }
        transformCommandPathFields(parsed, desc.command_name, base_dir, make_relative);
        auto updated = rfl::json::read<rfl::Generic>(parsed.dump());
        if (updated) {
            desc.parameters = std::move(updated.value());
        }
    }
    return out;
}

}// namespace

SequenceResult executeSequence(
        CommandSequenceDescriptor const & seq,
        CommandContext const & ctx,
        bool stop_on_error,
        CommandRecorder * recorder) {

    // Fall back to the recorder embedded in the context if none was passed explicitly
    auto * effective_recorder = recorder != nullptr ? recorder : ctx.recorder;

    SequenceResult seq_result;
    std::vector<std::string> all_affected_keys;

    for (int i = 0; std::cmp_less(i, seq.commands.size()); ++i) {
        auto const & desc = seq.commands[static_cast<size_t>(i)];

        // Resolve parameters with two-pass variable substitution
        std::string resolved_json;
        if (desc.parameters.has_value()) {
            // Serialize to JSON string for substitution
            resolved_json = rfl::json::write(desc.parameters.value());

            // Pass 1: Static variables from the sequence descriptor
            if (seq.variables.has_value()) {
                resolved_json = substituteVariables(resolved_json, seq.variables.value());
            }

            // Pass 2: Runtime variables from the context
            if (!ctx.runtime_variables.empty()) {
                resolved_json = substituteVariables(resolved_json, ctx.runtime_variables);
            }
        }

        // Also substitute variables in the command name itself
        auto resolved_name = desc.command_name;
        if (seq.variables.has_value()) {
            resolved_name = substituteVariables(resolved_name, seq.variables.value());
        }
        if (!ctx.runtime_variables.empty()) {
            resolved_name = substituteVariables(resolved_name, ctx.runtime_variables);
        }

        // Create the command via factory (using JSON string directly to avoid
        // the rfl::Generic round-trip that converts integers to doubles)
        auto cmd = createCommandFromJson(resolved_name, resolved_json);
        if (!cmd) {
            seq_result.result = CommandResult::error(
                    "Unknown command '" + resolved_name + "' (index " +
                    std::to_string(i) + ")");
            seq_result.failed_index = i;
            if (stop_on_error) {
                return seq_result;
            }
            continue;
        }

        CommandDispatchInfo const dispatch_info{
                .command_name = resolved_name,
                .effective_params_json = resolved_json,
                .sequence_index = static_cast<std::size_t>(i),
                .nesting_depth = ctx.nesting_depth};
        if (ctx.observer != nullptr) {
            ctx.observer->beforeExecute(dispatch_info, ctx);
        }

        // Execute the command inside a CommandGuard scope
        CommandResult cmd_result;
        {
            [[maybe_unused]] CommandGuard const guard;
            cmd_result = cmd->execute(ctx);
        }

        if (ctx.observer != nullptr) {
            ctx.observer->afterExecute(dispatch_info, *cmd, cmd_result, ctx);
        }

        if (!cmd_result.success) {
            seq_result.result = CommandResult::error(
                    "Command '" + resolved_name + "' failed (index " +
                    std::to_string(i) + "): " + cmd_result.error_message);
            seq_result.failed_index = i;
            if (stop_on_error) {
                // Still retain the command for potential partial undo
                seq_result.executed_commands.push_back(std::move(cmd));
                return seq_result;
            }
        }

        // Record the resolved descriptor on top-level success
        if (cmd_result.success && effective_recorder != nullptr && ctx.nesting_depth == 0U) {
            CommandDescriptor resolved_desc;
            resolved_desc.command_name = resolved_name;
            resolved_desc.description = desc.description;
            // Parse the resolved JSON to rfl::Generic for storage in the descriptor.
            // This may convert integers to doubles, but createCommandFromJson()
            // applies normalizeJsonNumbers() on replay, so the round-trip is safe.
            auto parsed_for_record = rfl::json::read<rfl::Generic>(resolved_json);
            if (parsed_for_record) {
                resolved_desc.parameters = std::move(parsed_for_record.value());
            }
            effective_recorder->record(std::move(resolved_desc));
        }

        all_affected_keys.insert(
                all_affected_keys.end(),
                cmd_result.affected_keys.begin(),
                cmd_result.affected_keys.end());

        seq_result.executed_commands.push_back(std::move(cmd));
    }

    // Only report success if no command failed
    if (seq_result.failed_index == -1) {
        seq_result.result = CommandResult::ok(std::move(all_affected_keys));
    } else {
        // Preserve the error from the last failure, but merge affected keys from
        // commands that did succeed
        seq_result.result.affected_keys = std::move(all_affected_keys);
    }
    return seq_result;
}

CommandResult executeSingleCommand(
        std::string const & command_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & params_json,
        CommandContext const & ctx) {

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

    auto seq_result = executeSequence(seq, ctx);
    return seq_result.result;
}

CommandResult undoCommand(
        ICommand & command,
        CommandContext const & ctx,
        std::size_t const sequence_index) {
    std::string const cmd_name = command.commandName();
    std::string const params_json = command.toJson();
    CommandDispatchInfo const dispatch_info{
            .command_name = cmd_name,
            .effective_params_json = params_json,
            .sequence_index = sequence_index,
            .nesting_depth = ctx.nesting_depth};

    if (ctx.observer != nullptr) {
        ctx.observer->beforeUndo(dispatch_info, command, ctx);
    }

    CommandResult undo_result;
    {
        [[maybe_unused]] CommandGuard const guard;
        undo_result = command.undo(ctx);
    }

    if (ctx.observer != nullptr) {
        ctx.observer->afterUndo(dispatch_info, command, undo_result, ctx);
    }

    return undo_result;
}

CommandSequenceDescriptor resolveSequenceRelativePaths(
        CommandSequenceDescriptor const & seq,
        std::filesystem::path const & base_dir) {
    return transformSequencePaths(seq, base_dir, /*make_relative=*/false);
}

CommandSequenceDescriptor relativizeSequencePaths(
        CommandSequenceDescriptor const & seq,
        std::filesystem::path const & base_dir) {
    return transformSequencePaths(seq, base_dir, /*make_relative=*/true);
}

}// namespace commands

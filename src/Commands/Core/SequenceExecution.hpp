/**
 * @file SequenceExecution.hpp
 * @brief Execution, undo, and path normalization for `CommandSequenceDescriptor` pipelines.
 *
 * Applies two-pass `${variable}` substitution (static sequence variables followed by runtime
 * `CommandContext` variables), polls `CommandContext::should_cancel` before each step, instantiates
 * registered commands, enforces `CommandGuard` mutation scopes, notifies `ICommandObserver`
 * hooks, and retains strictly the commands whose `execute()` call succeeded.
 *
 * @note Owns stateless sequence execution and path rewriting; session-scoped observer fan-out
 *       and undo-stack routing reside in `CommandDispatcher`.
 */

#ifndef SEQUENCE_EXECUTION_HPP
#define SEQUENCE_EXECUTION_HPP

#include "CommandContext.hpp"
#include "CommandResult.hpp"
#include "ICommand.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace commands {

struct CommandSequenceDescriptor;

/**
 * @brief Result of executing a command sequence.
 */
struct SequenceResult {
    /** @brief Overall success or failure result for the sequence. */
    CommandResult result;

    /**
     * @brief Commands whose `execute()` call succeeded, in execution order.
     *
     * Failed or uninstantiated commands are never retained here, so every entry with
     * `isUndoable() == true` is in a valid post-execute state for LIFO `undo()`.
     */
    std::vector<std::unique_ptr<ICommand>> executed_commands;

    /** @brief 0-based index of the command that failed or was cancelled, or -1 if all succeeded. */
    int failed_index = -1;
};

/**
 * @brief Execute a sequence of command descriptors.
 *
 * Applies two-pass variable substitution:
 *   1. Static pass from CommandSequenceDescriptor::variables
 *   2. Runtime pass from CommandContext::runtime_variables
 *
 * Then creates and executes each command in order, notifying any
 * `ICommandObserver` attached to @p ctx (`beforeExecute` / `afterExecute`).
 *
 * @param seq The command sequence descriptor (JSON-deserialized).
 * @param ctx Runtime context with DataManager, runtime variables, and optional observer.
 * @param stop_on_error If true, stop on the first command failure (default: true).
 * @return SequenceResult containing the overall result, executed commands, and failure index.
 */
SequenceResult executeSequence(
        CommandSequenceDescriptor const & seq,
        CommandContext const & ctx,
        bool stop_on_error = true);

/**
 * @brief Execute a single command through the sequence execution pipeline.
 *
 * Convenience wrapper that routes a single command through executeSequence(),
 * enabling lifecycle observer notifications (via ctx.observer) and MutationGuard support.
 *
 * @param command_name The command factory name (e.g., "SaveData", "SynthesizeData").
 * @param params_json JSON-serialized command parameters.
 * @param ctx Runtime context with DataManager, runtime variables, and optional observer.
 * @return CommandResult indicating success or failure.
 */
CommandResult executeSingleCommand(
        std::string const & command_name,
        std::string const & params_json,
        CommandContext const & ctx);

/**
 * @brief Revert a previously executed command inside a CommandGuard scope while notifying
 *        any `ICommandObserver` attached to @p ctx (`beforeUndo` / `afterUndo`).
 *
 * @param command Executed command instance to revert.
 * @param ctx Runtime execution context.
 * @param sequence_index Optional 0-based index within the enclosing undo batch.
 * @return CommandResult returned by `command.undo(ctx)`.
 */
CommandResult undoCommand(
        ICommand & command,
        CommandContext const & ctx,
        std::size_t sequence_index = 0);

/**
 * @brief Return a copy of @p seq with relative LoadData/SaveData paths resolved against @p base_dir.
 *
 * Paths that are empty, already absolute, or contain template variable placeholders ("${")
 * are left unchanged. Recursively handles nested sub-commands (e.g. ForEachKey).
 */
[[nodiscard]] CommandSequenceDescriptor resolveSequenceRelativePaths(
        CommandSequenceDescriptor const & seq,
        std::filesystem::path const & base_dir);

/**
 * @brief Return a copy of @p seq with absolute LoadData/SaveData paths under @p base_dir rewritten as relative paths.
 *
 * Only paths lexically inside @p base_dir (not escaping via "..") are relativized;
 * paths outside @p base_dir or containing "${" placeholders are preserved verbatim.
 */
[[nodiscard]] CommandSequenceDescriptor relativizeSequencePaths(
        CommandSequenceDescriptor const & seq,
        std::filesystem::path const & base_dir);

}// namespace commands

#endif// SEQUENCE_EXECUTION_HPP

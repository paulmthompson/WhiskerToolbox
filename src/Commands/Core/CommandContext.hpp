/**
 * @file CommandContext.hpp
 * @brief Non-serialized runtime environment passed to commands during execution and undo.
 *
 * Supplies `ICommand` implementations and `executeSequence()` with shared session services
 * (`DataManager`, optional `TimeController`, lifecycle `ICommandObserver`), runtime `${variable}`
 * bindings, progress reporting, cooperative sequence cancellation, and recursion depth tracking.
 *
 * @note Owns transient execution-time handles and callbacks only; serializable command parameters
 *       belong in concrete command parameter structs and `CommandDescriptor`.
 */

#ifndef COMMAND_CONTEXT_HPP
#define COMMAND_CONTEXT_HPP

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

class DataManager;
class TimeController;

namespace commands {

class ICommandObserver;

/**
 * @brief Runtime context provided to every command at execution time.
 *
 * This struct is not serialized — it is the environment that commands run in.
 */
struct CommandContext {
    /**
     * @brief Shared DataManager that commands read from and mutate.
     *
     * Must be non-null for most commands.
     */
    std::shared_ptr<DataManager> data_manager;

    /**
     * @brief Optional non-owning visualization time controller supplied by the host session.
     *
     * Navigation commands such as `AdvanceFrame` require this pointer to be non-null.
     */
    TimeController * time_controller = nullptr;

    /**
     * @brief Runtime-resolved values for ${variable} substitution in command parameters.
     *
     * Examples include `current_frame` and `mark_frame`.
     */
    std::map<std::string, std::string> runtime_variables;

    /**
     * @brief Optional progress callback invoked during long-running commands.
     *
     * Receives values in the range [0.0, 1.0].
     */
    std::function<void(float)> on_progress;

    /**
     * @brief Optional non-owning lifecycle observer notified around command execution and undo.
     */
    ICommandObserver * observer = nullptr;

    /**
     * @brief Active sequence nesting depth (0 for top-level sequences; incremented by composite commands).
     */
    std::uint32_t nesting_depth = 0;

    /**
     * @brief Optional cooperative cancellation predicate polled before each command in `executeSequence()`.
     *
     * Returning `true` aborts remaining commands cleanly with an error result while retaining
     * all previously succeeded commands in `SequenceResult::executed_commands`.
     */
    std::function<bool()> should_cancel;
};

}// namespace commands

#endif// COMMAND_CONTEXT_HPP

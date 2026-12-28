/**
 * @file CommandDispatcher.hpp
 * @brief Qt-free session command dispatcher owning a `CommandObserverHub` and configurable undo routing.
 *
 * Wraps `executeSequence()` with session-level `DataManager`, `TimeController`, and observer-hub
 * injection while routing executed undoable `ICommand` instances to an optional `UndoableCommandSink`
 * according to `SequenceUndoPolicy` (`PerCommand`, `AtomicComposite`, or `Suppress`).
 *
 * @note Owns session dispatch context assembly and undo-sink policy routing; undo-stack storage and
 *       UI presentation belong to upper-layer consumers.
 */

#ifndef COMMAND_DISPATCHER_HPP
#define COMMAND_DISPATCHER_HPP

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "Commands/Core/SequenceExecution.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

class DataManager;
class TimeController;

namespace commands {

struct CommandSequenceDescriptor;

/**
 * @brief Policy governing how `CommandDispatcher::dispatchSequence()` forwards executed undoable
 *        commands to its configured `UndoableCommandSink`.
 */
enum class SequenceUndoPolicy : std::uint8_t {
    PerCommand,     ///< Default: forward each undoable command individually when the sequence succeeds overall
    AtomicComposite,///< Wrap all succeeded undoable commands into one LIFO composite ICommand (even on partial failure)
    Suppress,       ///< Do not forward any commands to UndoableCommandSink (e.g. non-interactive replay)
};

/**
 * @brief Central Qt-free session command runner (main-thread / single-owner).
 *
 * Pre-populates `CommandContext` with the session's `DataManager`, optional
 * `TimeController`, runtime time variables (`current_frame`, `current_time_key`),
 * and an internal `CommandObserverHub`. When an `UndoableCommandSink` is configured,
 * top-level undoable `ICommand` instances from successful dispatches are forwarded
 * to the sink rather than discarded.
 *
 * @note Not thread-safe; registered observers and `TimeController` must outlive this
 *       dispatcher or be unregistered via `removeObserver()` / `setTimeController(nullptr)`
 *       before destruction.
 */
class CommandDispatcher {
public:
    /// Callback receiving ownership of executed top-level undoable commands on success.
    using UndoableCommandSink = std::function<void(std::unique_ptr<ICommand>)>;

    /**
     * @brief Construct a session CommandDispatcher.
     * @param data_manager Shared DataManager targeted by dispatched commands.
     * @param time_controller Optional non-owning TimeController for navigation commands
     *        and `current_frame` / `current_time_key` runtime variables.
     */
    explicit CommandDispatcher(
            std::shared_ptr<DataManager> data_manager,
            TimeController * time_controller = nullptr);

    ~CommandDispatcher() = default;

    CommandDispatcher(CommandDispatcher const &) = delete;
    CommandDispatcher & operator=(CommandDispatcher const &) = delete;
    CommandDispatcher(CommandDispatcher &&) = delete;
    CommandDispatcher & operator=(CommandDispatcher &&) = delete;

    /// Update the non-owning TimeController pointer (may be nullptr).
    void setTimeController(TimeController * time_controller) noexcept;

    /// Return the currently configured TimeController (may be nullptr).
    [[nodiscard]] TimeController * timeController() const noexcept { return _time_controller; }

    /// Return the session DataManager.
    [[nodiscard]] std::shared_ptr<DataManager> const & dataManager() const noexcept {
        return _data_manager;
    }

    /**
     * @brief Configure an optional sink receiving ownership of successful top-level undoable commands.
     *
     * When set, `dispatchSequence()` and `dispatchSingle()` move each executed command with
     * `isUndoable() == true` into @p sink upon sequence success (removing transferred entries
     * from `SequenceResult::executed_commands`). Pass an empty function to disable.
     */
    void setUndoableCommandSink(UndoableCommandSink sink);

    /// Register a non-owning lifecycle observer (no-op if null or already registered).
    void addObserver(ICommandObserver * observer);

    /// Unregister a previously registered lifecycle observer.
    void removeObserver(ICommandObserver * observer) noexcept;

    /// Access the internal observer hub for callers constructing custom execution flows.
    [[nodiscard]] ICommandObserver * observerHub() noexcept { return &_observer_hub; }

    /**
     * @brief Build a CommandContext pre-populated with session dependencies and runtime variables.
     *
     * Populates `current_frame` and `current_time_key` when a `TimeController` is attached,
     * then merges @p extra_runtime_vars (which take precedence on key collisions).
     *
     * @param extra_runtime_vars Optional additional runtime template variables.
     * @return Populated CommandContext referencing this dispatcher's observer hub.
     */
    [[nodiscard]] CommandContext makeContext(
            std::map<std::string, std::string> extra_runtime_vars = {});

    /**
     * @brief Execute a command sequence through this dispatcher.
     *
     * Notifies all registered observers and routes executed undoable `ICommand` instances
     * to the configured `UndoableCommandSink` according to @p undo_policy:
     *   - `SequenceUndoPolicy::PerCommand`: forwards each undoable command individually when
     *     overall `seq_result.result.success` is `true`.
     *   - `SequenceUndoPolicy::AtomicComposite`: bundles all succeeded undoable commands into a
     *     single LIFO composite `ICommand` whenever at least one undoable command succeeded
     *     (including partial-success runs under `stop_on_error == false` or cancellation).
     *   - `SequenceUndoPolicy::Suppress`: never invokes `UndoableCommandSink`.
     *
     * @param seq Command sequence descriptor to execute.
     * @param stop_on_error If true, stop on the first failing command.
     * @param extra_runtime_vars Optional additional runtime template variables.
     * @param undo_policy Undo-sink forwarding policy (defaults to `SequenceUndoPolicy::PerCommand`).
     * @return SequenceResult from `executeSequence()` with transferred undoable commands removed
     *         from `executed_commands`.
     */
    SequenceResult dispatchSequence(
            CommandSequenceDescriptor const & seq,
            bool stop_on_error = true,
            std::map<std::string, std::string> extra_runtime_vars = {},
            SequenceUndoPolicy undo_policy = SequenceUndoPolicy::PerCommand);

    /**
     * @brief Execute a single command through this dispatcher.
     *
     * Notifies all registered observers and forwards the executed `ICommand` to the
     * configured `UndoableCommandSink` when `isUndoable()` is true and execution succeeds.
     *
     * @param command_name Registered command name.
     * @param params_json JSON-serialized parameters for the command.
     * @param extra_runtime_vars Optional additional runtime template variables.
     * @return CommandResult indicating success or failure.
     */
    CommandResult dispatchSingle(
            std::string const & command_name,
            std::string const & params_json,
            std::map<std::string, std::string> extra_runtime_vars = {});

private:
    std::shared_ptr<DataManager> _data_manager;
    TimeController * _time_controller{nullptr};
    CommandObserverHub _observer_hub;
    UndoableCommandSink _undo_sink;
};

}// namespace commands

#endif// COMMAND_DISPATCHER_HPP

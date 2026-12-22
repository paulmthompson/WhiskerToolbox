/**
 * @file CommandRecorder.hpp
 * @brief Lightweight ICommandObserver that captures executed CommandDescriptors for replay and testing.
 */

#ifndef COMMAND_RECORDER_HPP
#define COMMAND_RECORDER_HPP

#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "Observer/Observer_Data.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace commands {

/**
 * @brief Records top-level successful CommandDescriptors during command execution for replay
 *        and golden trace tests, with push notifications for subscribed listeners.
 *
 * Implements `ICommandObserver`: when attached to a `CommandContext` or `CommandObserverHub`,
 * `afterExecute()` captures every successful top-level (`nesting_depth == 0`) command with
 * its post-substitution parameters and optional description.
 *
 * @note Observer callbacks are not thread-safe. Subscribers must store the returned
 *       `ObserverData::CallbackID` and call `removeObserver()` before destruction.
 */
class CommandRecorder final : public ICommandObserver {
public:
    CommandRecorder() = default;
    ~CommandRecorder() override = default;

    CommandRecorder(CommandRecorder const &) = delete;
    CommandRecorder & operator=(CommandRecorder const &) = delete;
    CommandRecorder(CommandRecorder &&) = delete;
    CommandRecorder & operator=(CommandRecorder &&) = delete;

    /**
     * @brief Lifecycle observer hook invoked after command execution.
     *
     * Records successful top-level (`info.nesting_depth == 0`) commands into the trace
     * and notifies registered listeners. Nested sub-commands and failed commands are ignored.
     *
     * @param info Dispatch metadata (resolved command name, params JSON, optional description, depth).
     * @param command Executed command instance.
     * @param result Execution outcome.
     * @param ctx Execution context.
     */
    void afterExecute(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandResult const & result,
            CommandContext const & ctx) override;

    /**
     * @brief Append a command descriptor to the trace and notify observers.
     *
     * @param desc Descriptor to record (moved into internal storage).
     */
    void record(CommandDescriptor desc);

    /**
     * @brief Access the recorded trace.
     *
     * @return Const reference to the ordered list of recorded descriptors.
     */
    [[nodiscard]] std::vector<CommandDescriptor> const & trace() const noexcept { return _trace; }

    /**
     * @brief Produce a CommandSequenceDescriptor from the recorded trace.
     *
     * @param name Optional name for the generated sequence.
     * @return A sequence descriptor containing the recorded commands.
     */
    [[nodiscard]] CommandSequenceDescriptor toSequence(std::string name = "") const;

    /**
     * @brief Reset the recorder, clearing all recorded descriptors and notifying observers.
     */
    void clear();

    /**
     * @brief Return the number of recorded descriptors.
     *
     * @return Count of descriptors in the trace.
     */
    [[nodiscard]] std::size_t size() const noexcept { return _trace.size(); }

    /**
     * @brief Report whether the trace is empty.
     *
     * @return True if no descriptors have been recorded.
     */
    [[nodiscard]] bool empty() const noexcept { return _trace.empty(); }

    /**
     * @brief Subscribe a callback invoked synchronously after `record()` and `clear()`.
     *
     * @param callback Callable to invoke when the trace changes.
     * @param name Optional observer label for diagnostics.
     * @return Handle to pass to `removeObserver()` before the subscriber is destroyed.
     */
    [[nodiscard]] ObserverData::CallbackID addObserver(
            ObserverData::ObserverCallback callback,
            std::string name = "Anonymous");

    /**
     * @brief Unsubscribe a previously registered observer callback.
     *
     * @param id Handle returned by `addObserver()`.
     */
    void removeObserver(ObserverData::CallbackID id);

private:
    std::vector<CommandDescriptor> _trace;
    ObserverData _observers{"CommandRecorder"};
};

}// namespace commands

#endif// COMMAND_RECORDER_HPP

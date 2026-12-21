/**
 * @file ICommandObserver.hpp
 * @brief Zero-mutation lifecycle observer interface and fan-out hub for command execution and undo.
 */

#ifndef ICOMMAND_OBSERVER_HPP
#define ICOMMAND_OBSERVER_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace commands {

struct CommandContext;
struct CommandResult;
class ICommand;

/**
 * @brief Per-command dispatch metadata supplied to `ICommandObserver` callbacks.
 */
struct CommandDispatchInfo {
    /// Post-substitution command identifier registered in `CommandRegistry`.
    std::string_view command_name{};
    /// Post-substitution JSON payload passed to command creation or serialized from `toJson()`.
    std::string_view effective_params_json{};
    /// Optional human-readable description from the originating `CommandDescriptor`.
    std::optional<std::string_view> description{};
    /// 0-based index of this command within the enclosing sequence.
    std::size_t sequence_index = 0;
    /// Active nesting depth (`0` for top-level sequences; `> 0` for composite sub-sequences).
    std::uint32_t nesting_depth = 0;
};

/**
 * @brief Non-intrusive observer notified before and after command `execute()` and `undo()` calls.
 *
 * Implementations must not mutate command outcomes; default method bodies are no-ops so
 * observers only override the lifecycle hooks they care about.
 */
class ICommandObserver {
public:
    virtual ~ICommandObserver() = default;

    virtual void beforeExecute(
            CommandDispatchInfo const & /*info*/,
            CommandContext const & /*ctx*/) {}

    virtual void afterExecute(
            CommandDispatchInfo const & /*info*/,
            ICommand const & /*command*/,
            CommandResult const & /*result*/,
            CommandContext const & /*ctx*/) {}

    virtual void beforeUndo(
            CommandDispatchInfo const & /*info*/,
            ICommand const & /*command*/,
            CommandContext const & /*ctx*/) {}

    virtual void afterUndo(
            CommandDispatchInfo const & /*info*/,
            ICommand const & /*command*/,
            CommandResult const & /*result*/,
            CommandContext const & /*ctx*/) {}
};

/**
 * @brief Composite `ICommandObserver` fanning lifecycle notifications out to multiple listeners.
 *
 * Non-owning and single-threaded; registered pointers must outlive the hub or unregister via
 * `removeObserver()` before destruction.
 */
class CommandObserverHub final : public ICommandObserver {
public:
    CommandObserverHub() = default;

    /// Register a non-null observer if not already present.
    void addObserver(ICommandObserver * observer);

    /// Unregister @p observer if present.
    void removeObserver(ICommandObserver * observer) noexcept;

    /// Remove all registered observers.
    void clear() noexcept;

    [[nodiscard]] bool empty() const noexcept { return _observers.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return _observers.size(); }

    void beforeExecute(
            CommandDispatchInfo const & info,
            CommandContext const & ctx) override;

    void afterExecute(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandResult const & result,
            CommandContext const & ctx) override;

    void beforeUndo(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandContext const & ctx) override;

    void afterUndo(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandResult const & result,
            CommandContext const & ctx) override;

private:
    std::vector<ICommandObserver *> _observers;
};

}// namespace commands

#endif// ICOMMAND_OBSERVER_HPP

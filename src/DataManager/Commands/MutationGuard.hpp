/**
 * @file MutationGuard.hpp
 * @brief Debug-only guard detecting DataManager mutations outside mutating commands
 *
 * Tracks a 3-state thread_local scope (`OutsideCommand`, `InsideMutatingCommand`,
 * `InsideReadOnlyCommand`). In debug builds, DataManager mutators warn when called
 * outside any command and assert when called inside a declared read-only command.
 */

#ifndef MUTATION_GUARD_HPP
#define MUTATION_GUARD_HPP

namespace commands {

#ifndef NDEBUG

/// @brief Active thread-local command mutation scope in debug builds.
enum class CommandMutationScope {
    OutsideCommand,
    InsideMutatingCommand,
    InsideReadOnlyCommand,
};

/// @brief Returns the active thread-local command mutation scope.
[[nodiscard]] CommandMutationScope commandMutationScope();

/// @brief Returns true when the current thread is inside a mutating command's execute/undo call.
[[nodiscard]] bool isInsideCommand();

/// @brief RAII guard establishing the thread-local mutation scope for a command execution.
///
/// Used internally by `executeSequence()` and `undoCommand()` to distinguish mutating
/// commands (which may call DataManager mutators) from declared read-only commands
/// (for which DataManager mutations assert in debug builds).
class CommandGuard {
public:
    /// @param allow_mutations When true, enters `InsideMutatingCommand`; when false,
    ///        enters `InsideReadOnlyCommand` where DataManager mutations assert.
    explicit CommandGuard(bool allow_mutations = true);
    ~CommandGuard();

    CommandGuard(CommandGuard const &) = delete;
    CommandGuard & operator=(CommandGuard const &) = delete;
    CommandGuard(CommandGuard &&) = delete;
    CommandGuard & operator=(CommandGuard &&) = delete;

private:
    CommandMutationScope _previous;
};

/// @brief Check whether a DataManager mutation is permitted in the current scope.
///
/// Emits a warning if called outside any command, and asserts if called inside a
/// declared read-only command (`CommandGuard(false)`).
/// @param method_name Name of the DataManager method being called (for diagnostics).
void warnIfOutsideCommand(char const * method_name);

#else

// In release builds, everything compiles away to nothing
inline bool isInsideCommand() { return true; }

class [[maybe_unused]] CommandGuard {
public:
    explicit CommandGuard(bool /*allow_mutations*/ = true) {}
};

inline void warnIfOutsideCommand(char const * /*method_name*/) {}

#endif// NDEBUG

}// namespace commands

#endif// MUTATION_GUARD_HPP

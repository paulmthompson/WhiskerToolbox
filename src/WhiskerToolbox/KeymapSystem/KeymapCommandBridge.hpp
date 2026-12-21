/**
 * @file KeymapCommandBridge.hpp
 * @brief Builds CommandContext from EditorRegistry and runs executeSequence()
 */

#ifndef KEYMAP_SYSTEM_KEYMAP_COMMAND_BRIDGE_HPP
#define KEYMAP_SYSTEM_KEYMAP_COMMAND_BRIDGE_HPP

#include "Commands/Core/SequenceExecution.hpp"

#include <memory>

class DataManager;
class EditorRegistry;

namespace commands {
class CommandDispatcher;
}// namespace commands

namespace KeymapSystem {

/// @brief Run a command sequence using @p data_manager and time state from @p registry.
///
/// When @p dispatcher is non-null, routes execution through `dispatcher->dispatchSequence()`
/// (notifying all registered session observers and forwarding undoable commands to any
/// configured undo sink). Otherwise builds a standalone `CommandContext` populated with
/// `current_frame` and `current_time_key` from `registry->timeController()`.
///
/// @param data_manager Application DataManager (non-null required when @p dispatcher is null).
/// @param registry Used for EditorRegistry::timeController(); may be null if sequences need
///        only DataManager (navigation commands that use TimeController will fail otherwise).
/// @param seq Command sequence descriptor to execute.
/// @param dispatcher Optional session CommandDispatcher (preferred when available).
///
/// @return Sequence execution outcome; fails if no DataManager is available.
[[nodiscard]] commands::SequenceResult executeCommandSequenceFromRegistry(
        std::shared_ptr<DataManager> data_manager,
        EditorRegistry * registry,
        commands::CommandSequenceDescriptor const & seq,
        commands::CommandDispatcher * dispatcher = nullptr);

}// namespace KeymapSystem

#endif// KEYMAP_SYSTEM_KEYMAP_COMMAND_BRIDGE_HPP

/**
 * @file WorkspaceCommandObserver.cpp
 * @brief Implementation of WorkspaceCommandObserver.
 */

#include "WorkspaceCommandObserver.hpp"

#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"
#include "WorkspaceManager.hpp"

namespace StateManagement {

WorkspaceCommandObserver::WorkspaceCommandObserver(WorkspaceManager * const workspace) noexcept
    : _workspace(workspace) {}

void WorkspaceCommandObserver::afterExecute(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & command,
        commands::CommandResult const & result,
        commands::CommandContext const & /*ctx*/) {
    if (_workspace == nullptr || !result.success || info.nesting_depth != 0U) {
        return;
    }

    if (command.isMutating()) {
        _workspace->markDirty();
    }
}

void WorkspaceCommandObserver::afterUndo(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & /*command*/,
        commands::CommandResult const & result,
        commands::CommandContext const & /*ctx*/) {
    if (_workspace == nullptr || !result.success || info.nesting_depth != 0U) {
        return;
    }

    _workspace->markDirty();
}

}// namespace StateManagement

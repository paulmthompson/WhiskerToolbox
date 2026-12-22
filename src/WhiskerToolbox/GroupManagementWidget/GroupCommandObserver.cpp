/**
 * @file GroupCommandObserver.cpp
 * @brief Implementation of GroupCommandObserver.
 */

#include "GroupCommandObserver.hpp"

#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"
#include "GroupManager.hpp"

GroupCommandObserver::GroupCommandObserver(GroupManager * const group_manager) noexcept
    : _group_manager(group_manager) {}

void GroupCommandObserver::afterExecute(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & command,
        commands::CommandResult const & result,
        commands::CommandContext const & /*ctx*/) {
    if (_group_manager == nullptr || !result.success || info.nesting_depth != 0U) {
        return;
    }

    if (command.isMutating()) {
        _group_manager->refreshLiveGroupCounts();
    }
}

void GroupCommandObserver::afterUndo(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & /*command*/,
        commands::CommandResult const & result,
        commands::CommandContext const & /*ctx*/) {
    if (_group_manager == nullptr || !result.success || info.nesting_depth != 0U) {
        return;
    }

    _group_manager->refreshLiveGroupCounts();
}

/**
 * @file WorkspaceCommandObserver.hpp
 * @brief Command lifecycle observer marking WorkspaceManager dirty on mutating top-level commands.
 */

#ifndef WORKSPACE_COMMAND_OBSERVER_HPP
#define WORKSPACE_COMMAND_OBSERVER_HPP

#include "Commands/Core/ICommandObserver.hpp"

namespace StateManagement {

class WorkspaceManager;

/**
 * @brief Marks `WorkspaceManager` dirty on successful top-level mutating commands and undos.
 *
 * Registered on the session `CommandDispatcher` so mutating commands executed from any
 * widget, hotkey, or JSON replay automatically mark the active workspace dirty, while
 * read-only commands (`ICommand::isMutating() == false`) and failed/nested dispatches
 * leave a clean workspace clean.
 *
 * @note Non-owning and main-thread only. The referenced `WorkspaceManager` must outlive
 *       this observer, and this observer must be unregistered from its `CommandDispatcher`
 *       before destruction.
 */
class WorkspaceCommandObserver final : public commands::ICommandObserver {
public:
    /**
     * @brief Construct a workspace dirty-tracking observer.
     * @param workspace Non-owning pointer to WorkspaceManager (may be nullptr).
     */
    explicit WorkspaceCommandObserver(WorkspaceManager * workspace) noexcept;

    ~WorkspaceCommandObserver() override = default;

    WorkspaceCommandObserver(WorkspaceCommandObserver const &) = delete;
    WorkspaceCommandObserver & operator=(WorkspaceCommandObserver const &) = delete;
    WorkspaceCommandObserver(WorkspaceCommandObserver &&) = delete;
    WorkspaceCommandObserver & operator=(WorkspaceCommandObserver &&) = delete;

    void afterExecute(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

    void afterUndo(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

private:
    WorkspaceManager * _workspace{nullptr};
};

}// namespace StateManagement

#endif// WORKSPACE_COMMAND_OBSERVER_HPP

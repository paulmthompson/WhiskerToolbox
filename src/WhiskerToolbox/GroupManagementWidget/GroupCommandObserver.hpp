/**
 * @file GroupCommandObserver.hpp
 * @brief Command lifecycle observer refreshing GroupManager live member counts on mutating commands.
 */

#ifndef GROUP_COMMAND_OBSERVER_HPP
#define GROUP_COMMAND_OBSERVER_HPP

#include "Commands/Core/ICommandObserver.hpp"

class GroupManager;

/**
 * @brief Refreshes `GroupManager` live group counts after top-level mutating commands and undos.
 *
 * Registered on the session `CommandDispatcher` so entity deletions, container deletions,
 * and undos from any widget, hotkey, or replay keep `GroupManagementWidget` synchronized
 * without requiring widgets to manually ungroup entities before deleting them.
 *
 * @note Non-owning and main-thread only. The referenced `GroupManager` must outlive this
 *       observer, and this observer must be unregistered from its `CommandDispatcher`
 *       before destruction.
 */
class GroupCommandObserver final : public commands::ICommandObserver {
public:
    /**
     * @brief Construct a group-refresh observer.
     * @param group_manager Non-owning pointer to GroupManager (may be nullptr).
     */
    explicit GroupCommandObserver(GroupManager * group_manager) noexcept;

    ~GroupCommandObserver() override = default;

    GroupCommandObserver(GroupCommandObserver const &) = delete;
    GroupCommandObserver & operator=(GroupCommandObserver const &) = delete;
    GroupCommandObserver(GroupCommandObserver &&) = delete;
    GroupCommandObserver & operator=(GroupCommandObserver &&) = delete;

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
    GroupManager * _group_manager{nullptr};
};

#endif// GROUP_COMMAND_OBSERVER_HPP

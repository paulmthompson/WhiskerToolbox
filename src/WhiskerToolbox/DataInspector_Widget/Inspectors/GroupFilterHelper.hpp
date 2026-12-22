#ifndef GROUP_FILTER_HELPER_HPP
#define GROUP_FILTER_HELPER_HPP

/**
 * @file GroupFilterHelper.hpp
 * @brief Helper functions for group filter combo box management and inspector command dispatch.
 *
 * Provides shared functionality for populating and managing group filter combo boxes in
 * inspector widgets, as well as dispatching discrete entity move/copy/delete and image-size
 * rescaling operations through the session `CommandDispatcher` (falling back to standalone
 * `executeSingleCommand` when no dispatcher is attached).
 *
 * @note Lives inside `DataInspector_Widget` and keeps `Commands/` headers confined to
 *       `GroupFilterHelper.cpp` so public inspector headers remain decoupled from command
 *       serialization types.
 */

#include "Entity/EntityTypes.hpp"
#include "GroupManagementWidget/GroupManager.hpp"

#include <QComboBox>
#include <QObject>
#include <QString>

#include <memory>
#include <string>
#include <vector>

class DataManager;
struct ImageSize;

namespace commands {
class CommandDispatcher;
}// namespace commands

/**
 * @brief Populate a group filter combo box with available groups
 *
 * Clears the combo box and populates it with:
 * - "All Groups" as the first item (index 0)
 * - All groups from the GroupManager (if provided)
 *
 * Signals are blocked during population to avoid triggering filter changes.
 *
 * @param combo_box The combo box to populate
 * @param group_manager Pointer to GroupManager (can be nullptr)
 *
 * @post combo_box contains "All Groups" plus all groups from group_manager
 * @post combo_box current index is set to 0 ("All Groups") if no valid selection exists
 */
void populateGroupFilterCombo(QComboBox * combo_box, GroupManager * group_manager);

/**
 * @brief Connect GroupManager signals to a slot for updating group filter combo
 *
 * Connects the groupCreated, groupRemoved, and groupModified signals from
 * GroupManager to the provided slot. This allows the combo box to automatically
 * update when groups change.
 *
 * @param group_manager Pointer to GroupManager (can be nullptr)
 * @param receiver Object that will receive the signals
 * @param slot Slot function to call when groups change
 *
 * @note Uses Qt5-style connect syntax. The slot should repopulate the combo box.
 */
template<typename Receiver>
void connectGroupManagerSignals(GroupManager * group_manager, Receiver * receiver, void (Receiver::*slot)()) {
    if (group_manager && receiver) {
        QObject::connect(group_manager, &GroupManager::groupCreated, receiver, slot);
        QObject::connect(group_manager, &GroupManager::groupRemoved, receiver, slot);
        QObject::connect(group_manager, &GroupManager::groupModified, receiver, slot);
    }
}

/**
 * @brief Restore selection in group filter combo box after repopulation
 *
 * Attempts to restore the previous selection after the combo box has been
 * repopulated. Tries to restore by index first, then by text if index fails.
 * Falls back to "All Groups" (index 0) if the previous selection is no longer valid.
 *
 * @param combo_box The combo box to restore selection in
 * @param previous_index The index that was selected before repopulation
 * @param previous_text The text that was selected before repopulation (optional)
 *
 * @post combo_box has a valid selection (at least index 0)
 */
void restoreGroupFilterSelection(QComboBox * combo_box, int previous_index, QString const & previous_text = QString());

/**
 * @brief Dispatch a `MoveByEntityIds` command for the selected discrete entities.
 *
 * Deduplicates and filters invalid (`EntityId{0}`) identifiers before dispatching through
 * @p dispatcher (or `executeSingleCommand` when @p dispatcher is nullptr).
 *
 * @param data_manager Shared DataManager hosting @p source_key and @p target_key.
 * @param dispatcher Non-owning session CommandDispatcher (may be nullptr).
 * @param source_key Logical key of the source container.
 * @param target_key Logical key of the destination container.
 * @param selected_entity_ids EntityIds selected for moving.
 * @param convert_clock Whether to convert timestamps across differing clocks.
 * @return true if the command succeeded, false otherwise.
 */
[[nodiscard]] bool dispatchMoveEntitiesByIds(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & source_key,
        std::string const & target_key,
        std::vector<EntityId> const & selected_entity_ids,
        bool convert_clock = false);

/**
 * @brief Dispatch a `CopyByEntityIds` command for the selected discrete entities.
 *
 * Deduplicates and filters invalid (`EntityId{0}`) identifiers before dispatching through
 * @p dispatcher (or `executeSingleCommand` when @p dispatcher is nullptr).
 *
 * @param data_manager Shared DataManager hosting @p source_key and @p target_key.
 * @param dispatcher Non-owning session CommandDispatcher (may be nullptr).
 * @param source_key Logical key of the source container.
 * @param target_key Logical key of the destination container.
 * @param selected_entity_ids EntityIds selected for copying.
 * @param convert_clock Whether to convert timestamps across differing clocks.
 * @return true if the command succeeded, false otherwise.
 */
[[nodiscard]] bool dispatchCopyEntitiesByIds(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & source_key,
        std::string const & target_key,
        std::vector<EntityId> const & selected_entity_ids,
        bool convert_clock = false);

/**
 * @brief Dispatch a `DeleteByEntityIds` command for the selected discrete entities.
 *
 * Deduplicates and filters invalid (`EntityId{0}`) identifiers before dispatching through
 * @p dispatcher (or `executeSingleCommand` when @p dispatcher is nullptr).
 *
 * @param data_manager Shared DataManager hosting @p data_key.
 * @param dispatcher Non-owning session CommandDispatcher (may be nullptr).
 * @param data_key Logical key of the container to delete entities from.
 * @param selected_entity_ids EntityIds selected for deletion.
 * @return true if the command succeeded, false otherwise.
 */
[[nodiscard]] bool dispatchDeleteEntitiesByIds(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & data_key,
        std::vector<EntityId> const & selected_entity_ids);

/**
 * @brief Dispatch a rescaling `ChangeImageSize` command for a spatial container.
 *
 * @param data_manager Shared DataManager hosting @p data_key.
 * @param dispatcher Non-owning session CommandDispatcher (may be nullptr).
 * @param data_key Logical key of the PointData, LineData, or MaskData container.
 * @param target_size Positive target image dimensions.
 * @return true if the command succeeded, false otherwise.
 */
[[nodiscard]] bool dispatchChangeImageSize(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & data_key,
        ImageSize const & target_size);

/**
 * @brief Dispatch a metadata-only `SetImageSize` command for a spatial container.
 *
 * @param data_manager Shared DataManager hosting @p data_key.
 * @param dispatcher Non-owning session CommandDispatcher (may be nullptr).
 * @param data_key Logical key of the PointData, LineData, or MaskData container.
 * @param target_size Positive target image dimensions (metadata only, no coordinate scaling).
 * @return true if the command succeeded, false otherwise.
 */
[[nodiscard]] bool dispatchSetImageSize(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & data_key,
        ImageSize const & target_size);

#endif// GROUP_FILTER_HELPER_HPP

/**
 * @file GroupFilterHelper.cpp
 * @brief Implementation of inspector group-filter helpers and command dispatch wrappers.
 */

#include "GroupFilterHelper.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/DataObjects/ChangeImageSize.hpp"
#include "Commands/DataObjects/SetImageSize.hpp"
#include "Commands/Identity/CopyByEntityIds.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/Identity/MoveByEntityIds.hpp"
#include "Commands/register_core_commands.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "DataManager/DataManager.hpp"
#include "GroupManagementWidget/GroupManager.hpp"

#include <rfl/json.hpp>

#include <QComboBox>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <optional>
#include <utility>

namespace {

[[nodiscard]] std::vector<std::uint64_t> collectValidSortedRawIds(
        std::vector<EntityId> const & entity_ids) {
    std::vector<std::uint64_t> raw_ids;
    raw_ids.reserve(entity_ids.size());
    for (EntityId const eid: entity_ids) {
        if (eid != EntityId(0)) {
            raw_ids.push_back(eid.id);
        }
    }
    std::ranges::sort(raw_ids);
    auto const dup = std::ranges::unique(raw_ids);
    raw_ids.erase(dup.begin(), dup.end());
    return raw_ids;
}

template<typename ParamsT>
[[nodiscard]] bool dispatchTypedCommand(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        char const * command_name,
        ParamsT const & params) {
    if (!data_manager) {
        return false;
    }

    commands::register_core_commands();

    auto const params_json = rfl::json::write(params);

    commands::CommandResult res;
    if (dispatcher != nullptr) {
        res = dispatcher->dispatchSingle(command_name, params_json);
    } else {
        commands::CommandContext ctx;
        ctx.data_manager = data_manager;
        res = commands::executeSingleCommand(command_name, params_json, ctx);
    }

    if (!res.success) {
        std::cerr << "GroupFilterHelper: " << command_name
                  << " failed: " << res.error_message << std::endl;
    }
    return res.success;
}

}// namespace

void populateGroupFilterCombo(QComboBox * combo_box, GroupManager * group_manager) {
    if (!combo_box) {
        return;
    }

    // Block signals temporarily to avoid triggering filter changes during population
    combo_box->blockSignals(true);
    combo_box->clear();
    combo_box->addItem("All Groups");

    if (!group_manager) {
        combo_box->setCurrentIndex(0);// Ensure "All Groups" is selected
        combo_box->blockSignals(false);
        return;
    }

    auto groups = group_manager->getGroups();
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        combo_box->addItem(it.value().name);
    }

    // Ensure "All Groups" is selected by default if no valid selection
    if (combo_box->currentIndex() < 0) {
        combo_box->setCurrentIndex(0);
    }
    combo_box->blockSignals(false);
}

void restoreGroupFilterSelection(QComboBox * combo_box, int previous_index, QString const & previous_text) {
    if (!combo_box) {
        return;
    }

    // Try to restore by index first
    if (previous_index >= 0 && previous_index < combo_box->count()) {
        combo_box->setCurrentIndex(previous_index);
        return;
    }

    // If index doesn't work, try to find by text
    if (!previous_text.isEmpty()) {
        int const found_index = combo_box->findText(previous_text);
        if (found_index >= 0) {
            combo_box->setCurrentIndex(found_index);
            return;
        }
    }

    // Fall back to "All Groups"
    combo_box->setCurrentIndex(0);
}

bool dispatchMoveEntitiesByIds(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & source_key,
        std::string const & target_key,
        std::vector<EntityId> const & selected_entity_ids,
        bool convert_clock) {
    if (!data_manager || source_key.empty() || target_key.empty()) {
        return false;
    }

    auto raw_ids = collectValidSortedRawIds(selected_entity_ids);
    if (raw_ids.empty()) {
        return false;
    }

    commands::MoveByEntityIdsParams params;
    params.source_key = source_key;
    params.destination_key = target_key;
    params.entity_ids = std::move(raw_ids);
    params.convert_clock = convert_clock;

    return dispatchTypedCommand(data_manager, dispatcher, "MoveByEntityIds", params);
}

bool dispatchCopyEntitiesByIds(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & source_key,
        std::string const & target_key,
        std::vector<EntityId> const & selected_entity_ids,
        bool convert_clock) {
    if (!data_manager || source_key.empty() || target_key.empty()) {
        return false;
    }

    auto raw_ids = collectValidSortedRawIds(selected_entity_ids);
    if (raw_ids.empty()) {
        return false;
    }

    commands::CopyByEntityIdsParams params;
    params.source_key = source_key;
    params.destination_key = target_key;
    params.entity_ids = std::move(raw_ids);
    params.convert_clock = convert_clock;

    return dispatchTypedCommand(data_manager, dispatcher, "CopyByEntityIds", params);
}

bool dispatchDeleteEntitiesByIds(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & data_key,
        std::vector<EntityId> const & selected_entity_ids) {
    if (!data_manager || data_key.empty()) {
        return false;
    }

    auto raw_ids = collectValidSortedRawIds(selected_entity_ids);
    if (raw_ids.empty()) {
        return false;
    }

    commands::DeleteByEntityIdsParams params;
    params.data_key = data_key;
    params.entity_ids = std::move(raw_ids);

    return dispatchTypedCommand(data_manager, dispatcher, "DeleteByEntityIds", params);
}

bool dispatchChangeImageSize(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & data_key,
        ImageSize const & target_size) {
    if (!data_manager || data_key.empty() || target_size.width <= 0 || target_size.height <= 0) {
        return false;
    }

    commands::ChangeImageSizeParams params;
    params.data_key = data_key;
    params.width = target_size.width;
    params.height = target_size.height;

    return dispatchTypedCommand(data_manager, dispatcher, "ChangeImageSize", params);
}

bool dispatchSetImageSize(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        std::string const & data_key,
        ImageSize const & target_size) {
    if (!data_manager || data_key.empty() || target_size.width <= 0 || target_size.height <= 0) {
        return false;
    }

    commands::SetImageSizeParams params;
    params.data_key = data_key;
    params.image_size = target_size;

    return dispatchTypedCommand(data_manager, dispatcher, "SetImageSize", params);
}

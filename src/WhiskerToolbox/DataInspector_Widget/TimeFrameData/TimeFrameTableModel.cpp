/**
 * @file TimeFrameTableModel.cpp
 * @brief Table model displaying TimeFrame samples and their registered TimeEntity groups.
 */

#include "TimeFrameTableModel.hpp"

#include "WhiskerToolbox/GroupManagementWidget/GroupManager.hpp"

void TimeFrameTableModel::setTimeValues(std::vector<ClockTicks> const & times,
                                        std::string const & time_key,
                                        EntityRegistry * registry) {
    beginResetModel();
    _all_data.clear();
    _all_data.reserve(times.size());

    std::vector<EntityId> frame_ids;
    if (registry && !time_key.empty() && !times.empty()) {
        frame_ids.resize(times.size(), EntityId{0});
        registry->ensureSequentialIds(
                time_key, EntityKind::TimeEntity, TimeFrameIndex{0}, frame_ids);
    }

    for (size_t i = 0; i < times.size(); ++i) {
        EntityId const frame_eid = i < frame_ids.size() ? frame_ids[i] : EntityId{0};
        TimeFrameTableRow row{.index = TimeFrameIndex(static_cast<int64_t>(i)),
                              .time_value = times[i],
                              .entity_id = frame_eid,
                              .group_name = QStringLiteral("No Group")};

        if (_group_manager && frame_eid != EntityId(0)) {
            int const group_id = _group_manager->getEntityGroup(frame_eid);
            if (group_id != -1) {
                auto const group = _group_manager->getGroup(group_id);
                if (group.has_value()) {
                    row.group_name = group->name;
                }
            }
        }

        _all_data.push_back(std::move(row));
    }

    _applyGroupFilter();
    endResetModel();
}

void TimeFrameTableModel::setGroupManager(GroupManager * group_manager) {
    _group_manager = group_manager;
}

void TimeFrameTableModel::setGroupFilter(int group_id) {
    _filtered_group_id = group_id;
    _applyGroupFilter();
}

void TimeFrameTableModel::clearGroupFilter() {
    setGroupFilter(-1);
}

void TimeFrameTableModel::_applyGroupFilter() {
    beginResetModel();
    _display_data.clear();

    if (_filtered_group_id == -1) {
        _display_data = _all_data;
    } else {
        for (auto const & row: _all_data) {
            if (_group_manager && row.entity_id != EntityId(0)) {
                int const entity_group_id = _group_manager->getEntityGroup(row.entity_id);
                if (entity_group_id == _filtered_group_id) {
                    _display_data.push_back(row);
                }
            }
        }
    }
    endResetModel();
}

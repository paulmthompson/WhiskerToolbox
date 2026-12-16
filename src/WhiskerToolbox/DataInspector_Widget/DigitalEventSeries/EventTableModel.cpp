/**
 * @file EventTableModel.cpp
 * @brief Implementation of EventTableModel with group support
 */

#include "EventTableModel.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "WhiskerToolbox/DataInspector_Widget/utils/InspectorTableSort.hpp"
#include "WhiskerToolbox/GroupManagementWidget/GroupManager.hpp"

#include <iostream>
#include <utility>

namespace {

[[nodiscard]] bool eventRowLess(int column, EventTableRow const & lhs, EventTableRow const & rhs) {
    switch (column) {
        case 0:
            return lhs.time.getValue() < rhs.time.getValue();
        case 1:
            return QString::localeAwareCompare(lhs.group_name, rhs.group_name) < 0;
        default:
            return false;
    }
}

}// namespace

EventTableModel::EventTableModel(QObject * parent)
    : QAbstractTableModel(parent) {}

void EventTableModel::setEvents(DigitalEventSeries const * event_data) {
    beginResetModel();
    _display_data.clear();
    _all_data.clear();
    _event_data_source = event_data;

    if (event_data) {
        auto time_frame = event_data->getTimeFrame();

        auto lookupGroupName = [this](EntityId eid) -> QString {
            if (_group_manager && eid != EntityId(0)) {
                int const group_id = _group_manager->getEntityGroup(eid);
                if (group_id != -1) {
                    auto group = _group_manager->getGroup(group_id);
                    if (group.has_value()) {
                        return group->name;
                    }
                }
            }
            return QStringLiteral("No Group");
        };

        if (time_frame) {
            for (auto const & event_with_id: event_data->view()) {
                EntityId const eid = event_with_id.id();
                TimeFrameIndex const event_index =
                        time_frame->getIndexAtTime(event_with_id.time(), false);
                _all_data.push_back(EventTableRow{
                        .time = event_index,
                        .entity_id = eid,
                        .group_name = lookupGroupName(eid)});
            }
        } else {
            // Detached / preview series without an attached TimeFrame: read raw stored indices
            _all_data.reserve(event_data->size());
            for (size_t i = 0; i < event_data->size(); ++i) {
                EntityId const eid = event_data->getStoredEntityId(i);
                TimeFrameIndex const event_index =
                        event_data->storesRelativeTimes()
                                ? TimeFrameIndex(event_data->getStoredRelativeEvent(i).getValue())
                                : event_data->getStoredEvent(i);
                _all_data.push_back(EventTableRow{
                        .time = event_index,
                        .entity_id = eid,
                        .group_name = lookupGroupName(eid)});
            }
        }
    }

    _applyGroupFilter();
    endResetModel();
}

void EventTableModel::setGroupManager(GroupManager * group_manager) {
    _group_manager = group_manager;
    if (_event_data_source) {
        setEvents(_event_data_source);
    }
}

void EventTableModel::setGroupFilter(int group_id) {
    _filtered_group_id = group_id;
    _applyGroupFilter();
}

void EventTableModel::clearGroupFilter() {
    setGroupFilter(-1);
}

int EventTableModel::rowCount(QModelIndex const & parent) const {
    Q_UNUSED(parent);
    return static_cast<int>(_display_data.size());
}

int EventTableModel::columnCount(QModelIndex const & parent) const {
    Q_UNUSED(parent);
    return 2;// Frame, Group
}

QVariant EventTableModel::data(QModelIndex const & index, int role) const {
    if (!index.isValid() || role != Qt::DisplayRole) {
        return QVariant{};
    }

    if (index.row() < 0 || static_cast<std::size_t>(index.row()) >= _display_data.size()) {
        return QVariant{};
    }

    EventTableRow const & row = _display_data.at(static_cast<std::size_t>(index.row()));

    switch (index.column()) {
        case 0:
            return QString::number(row.time.getValue());
        case 1:
            return QVariant::fromValue(row.group_name);
        default:
            return QVariant{};
    }
}

QVariant EventTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole) {
        return QVariant{};
    }

    if (orientation == Qt::Horizontal) {
        switch (section) {
            case 0:
                return QString("Frame");
            case 1:
                return QString("Group");
            default:
                return QVariant{};
        }
    }

    return QVariant{};
}

Qt::ItemFlags EventTableModel::flags(QModelIndex const & index) const {
    if (!index.isValid()) {
        return Qt::ItemIsEnabled;
    }
    return QAbstractTableModel::flags(index);
}

EventTableRow EventTableModel::getRowData(int row) const {
    if (row >= 0 && std::cmp_less(row, _display_data.size())) {
        return _display_data[static_cast<size_t>(row)];
    }
    return EventTableRow{.time = TimeFrameIndex(-1), .entity_id = EntityId(0), .group_name = "Invalid"};
}

TimeFrameIndex EventTableModel::getEvent(int row) const {
    if (row >= 0 && std::cmp_less(row, _display_data.size())) {
        return _display_data[static_cast<size_t>(row)].time;
    }
    return TimeFrameIndex(-1);
}

void EventTableModel::sort(int column, Qt::SortOrder order) {
    if (column < 0 || column >= columnCount(QModelIndex{})) {
        return;
    }

    _sort_column = column;
    _sort_order = order;

    emit layoutAboutToBeChanged();
    _sortDisplayData();
    emit layoutChanged();
}

void EventTableModel::_sortDisplayData() {
    stableSortDisplayRows(_display_data, _sort_column, _sort_order, eventRowLess);
}

void EventTableModel::_applyGroupFilter() {
    beginResetModel();
    _display_data.clear();

    if (_filtered_group_id == -1) {
        _display_data = _all_data;
    } else {
        for (auto const & row: _all_data) {
            if (_group_manager) {
                int const entity_group_id = _group_manager->getEntityGroup(row.entity_id);
                if (entity_group_id == _filtered_group_id) {
                    _display_data.push_back(row);
                }
            }
        }
    }

    _sortDisplayData();
    endResetModel();
}

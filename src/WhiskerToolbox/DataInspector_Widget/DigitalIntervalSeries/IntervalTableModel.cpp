#include "IntervalTableModel.hpp"

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "WhiskerToolbox/DataInspector_Widget/utils/InspectorTableSort.hpp"
#include "WhiskerToolbox/GroupManagementWidget/GroupManager.hpp"

#include <iostream>
#include <utility>

namespace {

/**
 * @brief Compute inclusive sample count for a digital interval.
 * @param interval Interval with inclusive start and end indices.
 * @return Number of samples covered by the interval.
 */
[[nodiscard]] int64_t inclusiveIntervalDuration(TimeFrameInterval const & interval) noexcept {
    return interval.end.getValue() - interval.start.getValue() + 1;
}

[[nodiscard]] bool intervalRowLess(int column, IntervalTableRow const & lhs, IntervalTableRow const & rhs) {
    switch (column) {
        case 0:
            return lhs.interval.start.getValue() < rhs.interval.start.getValue();
        case 1:
            return lhs.interval.end.getValue() < rhs.interval.end.getValue();
        case 2:
            return inclusiveIntervalDuration(lhs.interval) < inclusiveIntervalDuration(rhs.interval);
        case 3:
            return QString::localeAwareCompare(lhs.group_name, rhs.group_name) < 0;
        default:
            return false;
    }
}

}// namespace

IntervalTableModel::IntervalTableModel(QObject * parent)
    : QAbstractTableModel(parent) {}

void IntervalTableModel::setIntervals(DigitalIntervalSeries const * interval_data) {
    beginResetModel();
    _display_data.clear();
    _all_data.clear();
    _interval_data_source = interval_data;

    if (interval_data) {
        auto time_frame = interval_data->getTimeFrame();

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
            for (auto const & interval_with_id: interval_data->view()) {
                EntityId const eid = interval_with_id.id();
                TimeFrameIndex const start_index =
                        time_frame->getIndexAtTime(interval_with_id.interval.start, false);
                TimeFrameIndex const end_index =
                        time_frame->getIndexAtTime(interval_with_id.interval.end, true);
                _all_data.push_back(IntervalTableRow{
                        .interval = TimeFrameInterval{start_index, end_index},
                        .entity_id = eid,
                        .group_name = lookupGroupName(eid)});
            }
        } else {
            // Detached / preview series without an attached TimeFrame: read raw stored intervals
            _all_data.reserve(interval_data->size());
            for (size_t i = 0; i < interval_data->size(); ++i) {
                _all_data.push_back(IntervalTableRow{
                        .interval = interval_data->getStoredInterval(i),
                        .entity_id = EntityId(0),
                        .group_name = QStringLiteral("No Group")});
            }
        }
    }

    _applyGroupFilter();
    endResetModel();
}

void IntervalTableModel::setGroupManager(GroupManager * group_manager) {
    _group_manager = group_manager;
    if (_interval_data_source) {
        setIntervals(_interval_data_source);
    }
}

void IntervalTableModel::setGroupFilter(int group_id) {
    _filtered_group_id = group_id;
    _applyGroupFilter();
}

void IntervalTableModel::clearGroupFilter() {
    setGroupFilter(-1);
}

int IntervalTableModel::rowCount(QModelIndex const & parent) const {
    Q_UNUSED(parent);
    return static_cast<int>(_display_data.size());
}

int IntervalTableModel::columnCount(QModelIndex const & parent) const {
    Q_UNUSED(parent);
    return 4;// Start, End, Duration, Group
}

QVariant IntervalTableModel::data(QModelIndex const & index, int role) const {
    if (!index.isValid() || role != Qt::DisplayRole) {
        return QVariant{};
    }

    if (index.row() < 0 || static_cast<std::size_t>(index.row()) >= _display_data.size()) {
        return QVariant{};
    }

    IntervalTableRow const & row = _display_data.at(static_cast<std::size_t>(index.row()));

    switch (index.column()) {
        case 0:
            return QString::number(row.interval.start.getValue());
        case 1:
            return QString::number(row.interval.end.getValue());
        case 2:
            return QVariant::fromValue(inclusiveIntervalDuration(row.interval));
        case 3:
            return QVariant::fromValue(row.group_name);
        default:
            return QVariant{};
    }
}

QVariant IntervalTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole) {
        return QVariant{};
    }

    if (orientation == Qt::Horizontal) {
        switch (section) {
            case 0:
                return QString("Start");
            case 1:
                return QString("End");
            case 2:
                return QString("Duration");
            case 3:
                return QString("Group");
            default:
                return QVariant{};
        }
    }

    return QVariant{};
}

Qt::ItemFlags IntervalTableModel::flags(QModelIndex const & index) const {
    if (!index.isValid()) {
        return Qt::ItemIsEnabled;
    }
    return QAbstractTableModel::flags(index);
}

IntervalTableRow IntervalTableModel::getRowData(int row) const {
    if (row >= 0 && std::cmp_less(row, _display_data.size())) {
        return _display_data[static_cast<size_t>(row)];
    }
    return IntervalTableRow{.interval = TimeFrameInterval{TimeFrameIndex{-1}, TimeFrameIndex{-1}}, .entity_id = EntityId(0), .group_name = "Invalid"};
}

TimeFrameInterval IntervalTableModel::getInterval(int row) const {
    if (row >= 0 && std::cmp_less(row, _display_data.size())) {
        return _display_data[static_cast<size_t>(row)].interval;
    }
    return TimeFrameInterval{TimeFrameIndex{-1}, TimeFrameIndex{-1}};
}

void IntervalTableModel::sort(int column, Qt::SortOrder order) {
    if (column < 0 || column >= columnCount(QModelIndex{})) {
        return;
    }

    _sort_column = column;
    _sort_order = order;

    emit layoutAboutToBeChanged();
    _sortDisplayData();
    emit layoutChanged();
}

void IntervalTableModel::_sortDisplayData() {
    stableSortDisplayRows(_display_data, _sort_column, _sort_order, intervalRowLess);
}

void IntervalTableModel::_applyGroupFilter() {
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

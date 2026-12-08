#include "TimeFrameDataView.hpp"

#include "TimeFrameTableModel.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "WhiskerToolbox/GroupManagementWidget/GroupManager.hpp"

#include <QHeaderView>
#include <QLabel>
#include <QTableView>
#include <QVBoxLayout>

TimeFrameDataView::TimeFrameDataView(
        std::shared_ptr<DataManager> data_manager,
        QWidget * parent)
    : BaseDataView(std::move(data_manager), parent),
      _table_model(new TimeFrameTableModel(this)) {
    _setupUi();
}

TimeFrameDataView::~TimeFrameDataView() {
    TimeFrameDataView::removeCallbacks();
}

void TimeFrameDataView::setActiveKey(std::string const & key) {
    if (!_is_detached && _active_key == key) {
        return;
    }

    removeCallbacks();
    _is_detached = false;
    _detached_data.reset();
    _active_key = key;
    _display_label = key;
    updateView();
}

void TimeFrameDataView::setDataObjectImpl(DataViewObjectVariant const & data,
                                          std::string const & label) {
    removeCallbacks();
    _active_key.clear();
    _is_detached = true;
    _display_label = label;
    if (auto const * ptr = std::get_if<std::shared_ptr<TimeFrame>>(&data)) {
        _detached_data = *ptr;
    } else {
        _detached_data.reset();
    }
    updateView();
}

void TimeFrameDataView::removeCallbacks() {
    // TimeFrame objects don't currently support per-object callbacks
}

std::shared_ptr<TimeFrame> TimeFrameDataView::_resolveData() const {
    if (_is_detached) {
        return _detached_data;
    }
    if (!dataManager() || _active_key.empty()) {
        return nullptr;
    }
    return dataManager()->getTime(TimeKey(_active_key));
}

void TimeFrameDataView::updateView() {
    if (!_table_model) {
        return;
    }

    if (!_is_detached && _active_key.empty()) {
        _table_model->setTimeValues({}, {}, nullptr);
        _info_label->setText(QStringLiteral("No TimeFrame selected"));
        _info_label->setVisible(true);
        _table_view->setVisible(false);
        return;
    }

    auto timeframe = _resolveData();
    if (!timeframe) {
        _table_model->setTimeValues({}, {}, nullptr);
        _info_label->setText(
                _is_detached
                        ? QStringLiteral("No TimeFrame data")
                        : QStringLiteral("TimeFrame not found: %1")
                                  .arg(QString::fromStdString(_active_key)));
        _info_label->setVisible(true);
        _table_view->setVisible(false);
        return;
    }

    // Build the time values vector by iterating through all indices
    auto const total = timeframe->getTotalFrameCount();
    std::vector<ClockTicks> times;
    times.reserve(static_cast<size_t>(total));
    for (int i = 0; i < total; ++i) {
        times.push_back(timeframe->getTimeAtIndex(TimeFrameIndex(i)));
    }

    EntityRegistry * registry = (!_is_detached && dataManager())
                                        ? dataManager()->getEntityRegistry()
                                        : nullptr;
    _table_model->setTimeValues(times, _display_label, registry);

    QString const label_str = _display_label.empty()
                                      ? QStringLiteral("Preview")
                                      : QString::fromStdString(_display_label);
    _info_label->setText(
            QStringLiteral("TimeFrame: %1  |  %2 entries")
                    .arg(label_str)
                    .arg(total));
    _info_label->setVisible(true);
    _table_view->setVisible(true);
}

void TimeFrameDataView::_setupUi() {
    _layout = new QVBoxLayout(this);
    _layout->setContentsMargins(0, 0, 0, 0);
    _layout->setSpacing(2);

    _info_label = new QLabel(QStringLiteral("No TimeFrame selected"), this);
    _info_label->setWordWrap(true);
    _info_label->setContentsMargins(4, 4, 4, 4);
    _layout->addWidget(_info_label);

    _table_view = new QTableView(this);
    _table_view->setModel(_table_model);
    _table_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    _table_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _table_view->setAlternatingRowColors(true);
    _table_view->setSortingEnabled(true);
    _table_view->horizontalHeader()->setStretchLastSection(true);
    _table_view->setVisible(false);

    _layout->addWidget(_table_view);
}

void TimeFrameDataView::setGroupManager(GroupManager * group_manager) {
    // Disconnect from old group manager
    if (_group_manager) {
        disconnect(_group_manager, nullptr, this, nullptr);
    }

    _group_manager = group_manager;
    if (_table_model) {
        _table_model->setGroupManager(group_manager);
    }

    // Connect to new group manager signals
    if (_group_manager) {
        connect(_group_manager, &GroupManager::groupCreated,
                this, &TimeFrameDataView::_onGroupChanged);
        connect(_group_manager, &GroupManager::groupRemoved,
                this, &TimeFrameDataView::_onGroupChanged);
        connect(_group_manager, &GroupManager::groupModified,
                this, &TimeFrameDataView::_onGroupChanged);
    }
}

void TimeFrameDataView::setGroupFilter(int group_id) {
    if (_table_model) {
        _table_model->setGroupFilter(group_id);
    }
}

void TimeFrameDataView::clearGroupFilter() {
    if (_table_model) {
        _table_model->clearGroupFilter();
    }
}

void TimeFrameDataView::_onGroupChanged() {
    // Refresh the view to update group information and reapply filters
    updateView();
}

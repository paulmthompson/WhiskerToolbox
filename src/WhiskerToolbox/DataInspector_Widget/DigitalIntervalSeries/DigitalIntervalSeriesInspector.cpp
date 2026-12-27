#include "DigitalIntervalSeriesInspector.hpp"
#include "ui_DigitalIntervalSeriesInspector.h"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/ClearIntervalRange.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/FlipEventAtTime.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataExport_Widget/GenericDataSaver_Widget.hpp"
#include "DataInspector_Widget/DataInspectorState.hpp"
#include "DataInspector_Widget/Inspectors/GroupFilterHelper.hpp"
#include "DataManager.hpp"
#include "DataManager_Widget/utils/DataManager_Widget_utils.hpp"
#include "DigitalIntervalSeriesDataView.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "WhiskerToolbox/GroupManagementWidget/GroupManager.hpp"

#include "KeymapSystem/KeyAction.hpp"
#include "KeymapSystem/KeyActionAdapter.hpp"
#include "KeymapSystem/KeymapManager.hpp"

#include <rfl/json.hpp>

#include <QAction>
#include <QComboBox>
#include <QEvent>
#include <QItemDelegate>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPoint>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

[[nodiscard]] bool dispatchSingleIntervalCommand(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        char const * command_name,
        std::string const & params_json) {
    if (!data_manager) {
        return false;
    }

    commands::register_core_commands();

    commands::CommandResult res;
    if (dispatcher != nullptr) {
        res = dispatcher->dispatchSingle(command_name, params_json);
    } else {
        commands::CommandContext ctx;
        ctx.data_manager = data_manager;
        res = commands::executeSingleCommand(command_name, params_json, ctx);
    }

    if (!res.success) {
        std::cerr << "DigitalIntervalSeriesInspector: " << command_name
                  << " failed: " << res.error_message << std::endl;
    }
    return res.success;
}

[[nodiscard]] bool dispatchIntervalSequence(
        std::shared_ptr<DataManager> const & data_manager,
        commands::CommandDispatcher * dispatcher,
        commands::CommandSequenceDescriptor const & seq) {
    if (!data_manager || seq.commands.empty()) {
        return false;
    }

    commands::register_core_commands();

    if (dispatcher != nullptr) {
        auto const seq_res = dispatcher->dispatchSequence(seq);
        if (!seq_res.result.success) {
            std::cerr << "DigitalIntervalSeriesInspector: sequence '" << seq.name.value_or("")
                      << "' failed: " << seq_res.result.error_message << std::endl;
        }
        return seq_res.result.success;
    }

    commands::CommandContext ctx;
    ctx.data_manager = data_manager;
    auto const seq_res = commands::executeSequence(seq, ctx);
    if (!seq_res.result.success) {
        std::cerr << "DigitalIntervalSeriesInspector: sequence '" << seq.name.value_or("")
                  << "' failed: " << seq_res.result.error_message << std::endl;
    }
    return seq_res.result.success;
}

template<typename ParamsT>
[[nodiscard]] std::optional<commands::CommandDescriptor> makeCommandDescriptor(
        char const * command_name,
        ParamsT const & params) {
    auto parsed = rfl::json::read<rfl::Generic>(rfl::json::write(params));
    if (!parsed) {
        return std::nullopt;
    }
    commands::CommandDescriptor desc;
    desc.command_name = command_name;
    desc.parameters = std::move(*parsed);
    return desc;
}

[[nodiscard]] std::vector<EntityId> collectSelectedIntervalEntityIds(
        DigitalIntervalSeries const & series,
        DigitalIntervalSeriesDataView const * data_view,
        std::vector<TimeFrameInterval> const & selected_intervals) {
    if (data_view != nullptr) {
        auto ids = data_view->getSelectedEntityIds();
        if (!ids.empty()) {
            return ids;
        }
    }

    std::vector<EntityId> matched_ids;
    matched_ids.reserve(selected_intervals.size());
    for (std::size_t i = 0; i < series.size(); ++i) {
        TimeFrameInterval const stored = series.getStoredInterval(i);
        if (std::ranges::any_of(selected_intervals, [&](TimeFrameInterval const & sel) {
                return sel.start == stored.start && sel.end == stored.end;
            })) {
            EntityId const eid = series.getStoredEntityId(i);
            if (eid != EntityId(0)) {
                matched_ids.push_back(eid);
            }
        }
    }
    return matched_ids;
}

}// namespace

DigitalIntervalSeriesInspector::DigitalIntervalSeriesInspector(
        std::shared_ptr<DataManager> data_manager,
        GroupManager * group_manager,
        QWidget * parent)
    : BaseInspector(std::move(data_manager), group_manager, parent),
      ui(new Ui::DigitalIntervalSeriesInspector) {
    ui->setupUi(this);

    // Allow stylesheet border to render on this QWidget
    setAttribute(Qt::WA_StyledBackground, true);

    // Initialize start frame label as hidden
    ui->start_frame_label->setVisible(false);

    _saver_widget = new GenericDataSaver_Widget(
            DM_DataType::DigitalInterval, dataManager(), commandDispatcher(), ui->export_section);
    auto * export_layout = new QVBoxLayout();
    export_layout->setContentsMargins(0, 0, 0, 0);
    export_layout->addWidget(_saver_widget);

    _connectSignals();

    // Setup collapsible export section
    ui->export_section->setContentLayout(*export_layout);
    ui->export_section->setTitle("Export Options");
    ui->export_section->toggle(false);// Start collapsed
    connect(_saver_widget, &GenericDataSaver_Widget::layoutChanged,
            ui->export_section, &Section::updateHeights);

    // Initialize group filter combo box
    _populateGroupFilterCombo();

    // Set up group manager signals if group manager exists
    connectGroupManagerSignals(groupManager(), this, &DigitalIntervalSeriesInspector::_onGroupChanged);
}

DigitalIntervalSeriesInspector::~DigitalIntervalSeriesInspector() {
    DigitalIntervalSeriesInspector::removeCallbacks();
    delete ui;
}

void DigitalIntervalSeriesInspector::setActiveKey(std::string const & key) {
    _active_key = key;

    if (!_active_key.empty() && _callback_id != -1) {
        dataManager()->removeCallbackFromData(_active_key, _callback_id);
    }

    // Reset interval creation state when switching to new key
    _cancelIntervalCreation();

    _assignCallbacks();

    _calculateIntervals();

    if (_saver_widget) {
        _saver_widget->setActiveKey(key);
    }
}

void DigitalIntervalSeriesInspector::setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
    BaseInspector::setCommandDispatcher(dispatcher);
    if (_saver_widget) {
        _saver_widget->setCommandDispatcher(dispatcher);
    }
}

void DigitalIntervalSeriesInspector::removeCallbacks() {
    if (!_active_key.empty() && _callback_id != -1) {
        dataManager()->removeCallbackFromData(_active_key, _callback_id);
        _callback_id = -1;
    }

    // Cancel any ongoing interval creation
    _cancelIntervalCreation();
}

void DigitalIntervalSeriesInspector::updateView() {
    // DigitalIntervalSeriesInspector auto-updates through callbacks
    // No explicit updateTable method needed
}

void DigitalIntervalSeriesInspector::setDataView(DigitalIntervalSeriesDataView * view) {
    // Disconnect from old view if any
    if (_data_view) {
        disconnect(_data_view, &DigitalIntervalSeriesDataView::moveIntervalsRequested, this, nullptr);
        disconnect(_data_view, &DigitalIntervalSeriesDataView::copyIntervalsRequested, this, nullptr);
        disconnect(_data_view, &DigitalIntervalSeriesDataView::moveIntervalsToGroupRequested, this, nullptr);
        disconnect(_data_view, &DigitalIntervalSeriesDataView::removeIntervalsFromGroupRequested, this, nullptr);
        disconnect(_data_view, &DigitalIntervalSeriesDataView::deleteIntervalsRequested, this, nullptr);
    }

    _data_view = view;
    if (_data_view) {
        // Set up selection provider
        setSelectionProvider([view]() {
            return view->getSelectedIntervals();
        });

        // Set group manager on the view
        if (groupManager()) {
            _data_view->setGroupManager(groupManager());
        }

        // Connect to view signals for move/copy operations
        connect(_data_view, &DigitalIntervalSeriesDataView::moveIntervalsRequested,
                this, &DigitalIntervalSeriesInspector::_moveIntervalsToTarget);
        connect(_data_view, &DigitalIntervalSeriesDataView::copyIntervalsRequested,
                this, &DigitalIntervalSeriesInspector::_copyIntervalsToTarget);

        // Connect to view signals for group management operations
        connect(_data_view, &DigitalIntervalSeriesDataView::moveIntervalsToGroupRequested,
                this, &DigitalIntervalSeriesInspector::_moveIntervalsToGroup);
        connect(_data_view, &DigitalIntervalSeriesDataView::removeIntervalsFromGroupRequested,
                this, &DigitalIntervalSeriesInspector::_removeIntervalsFromGroup);

        // Connect to view signal for delete operation
        connect(_data_view, &DigitalIntervalSeriesDataView::deleteIntervalsRequested,
                this, &DigitalIntervalSeriesInspector::_deleteSelectedIntervals);
    }
}

void DigitalIntervalSeriesInspector::setSelectionProvider(std::function<std::vector<TimeFrameInterval>()> provider) {
    _selection_provider = std::move(provider);
}

void DigitalIntervalSeriesInspector::_connectSignals() {
    connect(ui->create_interval_button, &QPushButton::clicked, this, &DigitalIntervalSeriesInspector::_createIntervalButton);
    connect(ui->remove_interval_button, &QPushButton::clicked, this, &DigitalIntervalSeriesInspector::_removeIntervalButton);
    connect(ui->flip_single_frame, &QPushButton::clicked, this, &DigitalIntervalSeriesInspector::_flipIntervalButton);
    connect(ui->extend_interval_button, &QPushButton::clicked, this, &DigitalIntervalSeriesInspector::_extendInterval);

    // Interval operation connections
    connect(ui->merge_intervals_button, &QPushButton::clicked, this, &DigitalIntervalSeriesInspector::_mergeIntervalsButton);

    // New interval creation enhancements
    connect(ui->cancel_interval_button, &QPushButton::clicked, this, &DigitalIntervalSeriesInspector::_cancelIntervalButton);
    connect(ui->create_interval_button, &QPushButton::customContextMenuRequested, this, &DigitalIntervalSeriesInspector::_createIntervalContextMenuRequested);

    // Group filter signals
    connect(ui->groupFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &DigitalIntervalSeriesInspector::_onGroupFilterChanged);
}

void DigitalIntervalSeriesInspector::_assignCallbacks() {
    if (!_active_key.empty()) {
        _callback_id = dataManager()->addCallbackToData(_active_key, [this]() {
            _calculateIntervals();
        });
    }
}

void DigitalIntervalSeriesInspector::_calculateIntervals() {
    auto intervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (intervals) {
        ui->total_interval_label->setText(QString::number(intervals->size()));
    } else {
        ui->total_interval_label->setText("0");
    }
}

int64_t DigitalIntervalSeriesInspector::_getCurrentTimeInSeriesFrame() const {
    if (!state()) {
        return -1;
    }

    auto const & time_position = state()->current_position;
    if (!time_position.isValid() || !time_position.time_frame) {
        return -1;
    }

    auto intervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!intervals) {
        return -1;
    }

    auto series_timeframe = intervals->getTimeFrame();
    if (!series_timeframe) {
        return -1;
    }

    // Convert the state's time_position to the series' timeframe
    TimeFrameIndex const converted_index = time_position.convertTo(series_timeframe);
    return converted_index.getValue();
}

void DigitalIntervalSeriesInspector::_markContactStart() {
    auto current_time = _getCurrentTimeInSeriesFrame();
    if (current_time < 0) {
        std::cerr << "DigitalIntervalSeriesInspector: Failed to get current time in series frame" << std::endl;
        return;
    }

    auto contactIntervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!contactIntervals) return;

    _interval_start = current_time;
    _interval_epoch = true;

    ui->create_interval_button->setText("Mark Interval End");
    ui->cancel_interval_button->setVisible(true);
    _updateStartFrameLabel(_interval_start);
}

void DigitalIntervalSeriesInspector::_markContactEnd() {
    if (!_interval_epoch) {
        return;
    }

    auto current_time = _getCurrentTimeInSeriesFrame();
    if (current_time < 0) {
        std::cerr << "DigitalIntervalSeriesInspector: Failed to get current time in series frame" << std::endl;
        return;
    }

    auto contactIntervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!contactIntervals) return;

    _interval_epoch = false;
    _interval_end = current_time;

    // Ensure proper ordering (start <= end) by swapping if necessary
    int64_t const start = std::min(_interval_start, _interval_end);
    int64_t const end = std::max(_interval_start, _interval_end);

    commands::AddIntervalParams params{
            .interval_key = _active_key,
            .start_frame = start,
            .end_frame = end,
            .create_if_missing = false};
    static_cast<void>(dispatchSingleIntervalCommand(
            dataManager(), commandDispatcher(), "AddInterval", rfl::json::write(params)));

    ui->create_interval_button->setText("Create Interval");
    ui->cancel_interval_button->setVisible(false);
    _updateStartFrameLabel(-1);
}

void DigitalIntervalSeriesInspector::_createIntervalButton() {
    if (_interval_epoch) {
        _markContactEnd();
    } else {
        _markContactStart();
    }
}

void DigitalIntervalSeriesInspector::setKeymapManager(KeymapSystem::KeymapManager * manager) {
    if (!manager || _key_adapter) {
        return;
    }

    _key_adapter = new KeymapSystem::KeyActionAdapter(this);
    _key_adapter->setTypeId(EditorLib::EditorTypeId(QStringLiteral("DigitalIntervalSeriesInspector")));

    // Set the instance ID so the active target system can address this specific inspector
    if (state()) {
        _key_adapter->setInstanceId(EditorLib::EditorInstanceId(state()->getInstanceId()));
    }

    _key_adapter->setHandler([this](QString const & action_id) -> bool {
        if (action_id == QStringLiteral("digital_interval_series.mark_contact_start")) {
            _markContactStart();
            return true;
        }
        if (action_id == QStringLiteral("digital_interval_series.mark_contact_end")) {
            _markContactEnd();
            return true;
        }
        if (action_id == QStringLiteral("digital_interval_series.flip_current_frame")) {
            _flipIntervalButton();
            return true;
        }
        return false;
    });

    manager->registerAdapter(_key_adapter);

    // Connect to activeTargetChanged to update visual indicator
    auto const my_type = EditorLib::EditorTypeId(QStringLiteral("DigitalIntervalSeriesInspector"));
    connect(manager, &KeymapSystem::KeymapManager::activeTargetChanged,
            this, [this, my_type](EditorLib::EditorTypeId const & type_id, EditorLib::EditorInstanceId const & instance_id) {
                if (type_id != my_type) {
                    return;
                }
                _updateActiveTargetIndicator(
                        _key_adapter && instance_id.isValid() &&
                        _key_adapter->instanceId() == instance_id);
            });
}

void DigitalIntervalSeriesInspector::_updateActiveTargetIndicator(bool is_active) {
    if (is_active) {
        setStyleSheet(QStringLiteral(
                "#DigitalIntervalSeriesInspector { border: 2px solid #4CAF50; }"));
    } else {
        setStyleSheet(QString());
    }
}

void DigitalIntervalSeriesInspector::_removeIntervalButton() {

    auto current_time = _getCurrentTimeInSeriesFrame();
    if (current_time < 0) {
        std::cerr << "DigitalIntervalSeriesInspector: Failed to get current time in series frame" << std::endl;
        return;
    }

    auto intervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!intervals) return;

    if (_interval_epoch) {
        _interval_epoch = false;
        ui->remove_interval_button->setText("Remove Interval");
        if (_interval_start < current_time) {
            commands::ClearIntervalRangeParams params{
                    .interval_key = _active_key,
                    .start_frame = _interval_start,
                    .end_frame = current_time - 1};
            static_cast<void>(dispatchSingleIntervalCommand(
                    dataManager(), commandDispatcher(), "ClearIntervalRange", rfl::json::write(params)));
        }
    } else {
        _interval_start = current_time;
        _interval_epoch = true;
        ui->remove_interval_button->setText("Mark Remove Interval End");
    }
}

void DigitalIntervalSeriesInspector::_flipIntervalButton() {

    auto current_time = _getCurrentTimeInSeriesFrame();
    if (current_time < 0) {
        std::cerr << "DigitalIntervalSeriesInspector: Failed to get current time in series frame" << std::endl;
        return;
    }

    auto intervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!intervals) return;

    auto series_timeframe = intervals->getTimeFrame();
    if (!series_timeframe) {
        std::cerr << "DigitalIntervalSeriesInspector: Series has no TimeFrame" << std::endl;
        return;
    }

    commands::FlipEventAtTimeParams params{
            .data_key = _active_key,
            .time = current_time};
    static_cast<void>(dispatchSingleIntervalCommand(
            dataManager(), commandDispatcher(), "FlipEventAtTime", rfl::json::write(params)));
}

void DigitalIntervalSeriesInspector::_extendInterval() {
    std::vector<TimeFrameInterval> const selected_intervals = _getSelectedIntervals();
    if (selected_intervals.empty()) {
        std::cout << "Error: No intervals selected in the view panel." << std::endl;
        return;
    }

    auto current_time = _getCurrentTimeInSeriesFrame();
    if (current_time < 0) {
        std::cerr << "DigitalIntervalSeriesInspector: Failed to get current time in series frame" << std::endl;
        return;
    }

    auto intervals = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!intervals) return;

    std::vector<commands::AddIntervalParams> add_ops;
    add_ops.reserve(selected_intervals.size());
    for (TimeFrameInterval const & interval: selected_intervals) {
        if (TimeFrameIndex(current_time) < interval.start) {
            add_ops.push_back(commands::AddIntervalParams{
                    .interval_key = _active_key,
                    .start_frame = current_time,
                    .end_frame = interval.end.getValue(),
                    .create_if_missing = false});
        } else if (TimeFrameIndex(current_time) > interval.end) {
            add_ops.push_back(commands::AddIntervalParams{
                    .interval_key = _active_key,
                    .start_frame = interval.start.getValue(),
                    .end_frame = current_time,
                    .create_if_missing = false});
        } else {
            std::cout << "Error: Current frame is within the selected interval." << std::endl;
        }
    }

    if (add_ops.size() == 1) {
        static_cast<void>(dispatchSingleIntervalCommand(
                dataManager(), commandDispatcher(), "AddInterval", rfl::json::write(add_ops.front())));
    } else if (add_ops.size() > 1) {
        commands::CommandSequenceDescriptor seq;
        seq.name = "ExtendIntervals";
        seq.commands.reserve(add_ops.size());
        for (auto const & op: add_ops) {
            if (auto desc = makeCommandDescriptor("AddInterval", op)) {
                seq.commands.push_back(std::move(*desc));
            }
        }
        static_cast<void>(dispatchIntervalSequence(dataManager(), commandDispatcher(), seq));
    }
}

std::vector<TimeFrameInterval> DigitalIntervalSeriesInspector::_getSelectedIntervals() {
    if (_selection_provider) {
        return _selection_provider();
    }
    return {};
}

void DigitalIntervalSeriesInspector::_moveIntervalsToTarget(std::string const & target_key) {
    std::vector<TimeFrameInterval> const selected_intervals = _getSelectedIntervals();
    if (selected_intervals.empty()) {
        std::cout << "No intervals selected to move." << std::endl;
        return;
    }

    auto source_interval_data = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    auto target_interval_data = dataManager()->getData<DigitalIntervalSeries>(target_key);

    if (!source_interval_data || !target_interval_data) {
        std::cerr << "Could not retrieve source or target DigitalIntervalSeries data." << std::endl;
        return;
    }

    auto source_tf = source_interval_data->getTimeFrame();
    auto target_tf = target_interval_data->getTimeFrame();
    if (!source_tf || !target_tf) {
        std::cerr << "DigitalIntervalSeriesInspector: Source or target timeframe is not set." << std::endl;
        return;
    }

    std::vector<ClockTicksInterval> selected_clock_intervals;
    selected_clock_intervals.reserve(selected_intervals.size());
    for (TimeFrameInterval const & interval: selected_intervals) {
        ClockTicksInterval const clock_interval{
                source_tf->getTimeAtIndex(interval.start),
                source_tf->getTimeAtIndex(interval.end)};
        target_interval_data->addEvent(clock_interval);
        selected_clock_intervals.push_back(clock_interval);
    }

    source_interval_data->removeIntervals(selected_clock_intervals);

    std::cout << "Moved " << selected_intervals.size() << " intervals from " << _active_key
              << " to " << target_key << std::endl;
}

void DigitalIntervalSeriesInspector::_copyIntervalsToTarget(std::string const & target_key) {
    if (!_data_view || _active_key.empty()) {
        return;
    }

    auto selected_entity_ids = _data_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "DigitalIntervalSeriesInspector: No intervals selected to copy." << std::endl;
        return;
    }

    if (dispatchCopyEntitiesByIds(
                dataManager(),
                commandDispatcher(),
                _active_key,
                target_key,
                selected_entity_ids,
                /*convert_clock=*/true)) {
        std::cout << "DigitalIntervalSeriesInspector: Copied selected intervals from "
                  << _active_key << " to " << target_key << std::endl;
    } else {
        std::cout << "DigitalIntervalSeriesInspector: Failed to copy selected intervals." << std::endl;
    }
}

void DigitalIntervalSeriesInspector::_mergeIntervalsButton() {
    std::vector<TimeFrameInterval> const selected_intervals = _getSelectedIntervals();
    if (selected_intervals.size() < 2) {
        std::cout << "Need at least 2 intervals selected to merge." << std::endl;
        return;
    }

    auto interval_data = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!interval_data) {
        std::cerr << "Could not retrieve DigitalIntervalSeries data." << std::endl;
        return;
    }

    // Find the overall range
    TimeFrameIndex min_start = selected_intervals[0].start;
    TimeFrameIndex max_end = selected_intervals[0].end;

    for (TimeFrameInterval const & interval: selected_intervals) {
        min_start = std::min(min_start, interval.start);
        max_end = std::max(max_end, interval.end);
    }

    auto const selected_ids = collectSelectedIntervalEntityIds(
            *interval_data, _data_view, selected_intervals);

    std::vector<std::uint64_t> raw_ids;
    raw_ids.reserve(selected_ids.size());
    for (EntityId const eid: selected_ids) {
        if (eid != EntityId(0)) {
            raw_ids.push_back(eid.id);
        }
    }
    std::ranges::sort(raw_ids);
    auto const dup = std::ranges::unique(raw_ids);
    raw_ids.erase(dup.begin(), dup.end());

    commands::CommandSequenceDescriptor seq;
    seq.name = "MergeIntervals";

    if (!raw_ids.empty()) {
        commands::DeleteByEntityIdsParams del_params;
        del_params.data_key = _active_key;
        del_params.entity_ids = std::move(raw_ids);
        if (auto desc = makeCommandDescriptor("DeleteByEntityIds", del_params)) {
            seq.commands.push_back(std::move(*desc));
        }
    }

    commands::AddIntervalParams add_params{
            .interval_key = _active_key,
            .start_frame = min_start.getValue(),
            .end_frame = max_end.getValue(),
            .create_if_missing = false};
    if (auto desc = makeCommandDescriptor("AddInterval", add_params)) {
        seq.commands.push_back(std::move(*desc));
    }

    if (dispatchIntervalSequence(dataManager(), commandDispatcher(), seq)) {
        std::cout << "Merged " << selected_intervals.size() << " intervals into range ["
                  << min_start.getValue() << ", " << max_end.getValue() << "]" << std::endl;
    }
}

void DigitalIntervalSeriesInspector::_updateStartFrameLabel(int64_t frame_number) {
    if (frame_number == -1) {
        ui->start_frame_label->setText("");
        ui->start_frame_label->setVisible(false);
    } else {
        ui->start_frame_label->setText(QString("Start: %1").arg(frame_number));
        ui->start_frame_label->setVisible(true);
    }
}

void DigitalIntervalSeriesInspector::_cancelIntervalCreation() {
    if (_interval_epoch) {
        _interval_epoch = false;
        ui->create_interval_button->setText("Create Interval");
        ui->cancel_interval_button->setVisible(false);
        _updateStartFrameLabel(-1);

        std::cout << "Interval creation cancelled" << std::endl;
    }
}

void DigitalIntervalSeriesInspector::_cancelIntervalButton() {
    _cancelIntervalCreation();
}

void DigitalIntervalSeriesInspector::_createIntervalContextMenuRequested(QPoint const & position) {
    _showCreateIntervalContextMenu(position);
}

void DigitalIntervalSeriesInspector::_showCreateIntervalContextMenu(QPoint const & position) {
    // Only show context menu if we're in interval creation mode
    if (!_interval_epoch) {
        return;
    }

    QMenu context_menu(this);
    QAction * cancel_action = context_menu.addAction("Cancel Interval Creation");

    connect(cancel_action, &QAction::triggered, this, &DigitalIntervalSeriesInspector::_cancelIntervalCreation);

    context_menu.exec(ui->create_interval_button->mapToGlobal(position));
}

void DigitalIntervalSeriesInspector::_deleteSelectedIntervals() {
    std::vector<TimeFrameInterval> const selected_intervals = _getSelectedIntervals();
    if (selected_intervals.empty()) {
        std::cout << "DigitalIntervalSeriesInspector: No intervals selected to delete." << std::endl;
        return;
    }

    auto interval_data_ptr = dataManager()->getData<DigitalIntervalSeries>(_active_key);
    if (!interval_data_ptr) {
        std::cerr << "DigitalIntervalSeriesInspector: DigitalIntervalSeries object ('" << _active_key << "') not found." << std::endl;
        return;
    }

    auto const selected_ids = collectSelectedIntervalEntityIds(
            *interval_data_ptr, _data_view, selected_intervals);
    if (selected_ids.empty()) {
        std::cout << "DigitalIntervalSeriesInspector: No matching intervals found to delete." << std::endl;
        return;
    }

    std::cout << "DigitalIntervalSeriesInspector: Deleting " << selected_ids.size()
              << " intervals from '" << _active_key << "'..." << std::endl;

    if (dispatchDeleteEntitiesByIds(
                dataManager(), commandDispatcher(), _active_key, selected_ids)) {
        std::cout << "DigitalIntervalSeriesInspector: Successfully deleted selected intervals." << std::endl;
    } else {
        std::cout << "DigitalIntervalSeriesInspector: Failed to delete selected intervals." << std::endl;
    }
}

void DigitalIntervalSeriesInspector::setGroupManager(GroupManager * group_manager) {
    BaseInspector::setGroupManager(group_manager);
    if (_data_view) {
        _data_view->setGroupManager(group_manager);
    }
    // Disconnect old connections if any
    if (groupManager()) {
        disconnect(groupManager(), nullptr, this, nullptr);
    }
    if (group_manager) {
        connectGroupManagerSignals(group_manager, this, &DigitalIntervalSeriesInspector::_onGroupChanged);
    }
    _populateGroupFilterCombo();
}

void DigitalIntervalSeriesInspector::_onGroupFilterChanged(int index) {
    if (!_data_view || !groupManager()) {
        return;
    }

    if (index == 0) {
        // "All Groups" selected
        _data_view->clearGroupFilter();
    } else {
        // Specific group selected (index - 1 because index 0 is "All Groups")
        auto groups = groupManager()->getGroups();
        auto group_ids = groups.keys();
        if (index - 1 < group_ids.size()) {
            int const group_id = group_ids[index - 1];
            _data_view->setGroupFilter(group_id);
        }
    }
}

void DigitalIntervalSeriesInspector::_onGroupChanged() {
    // Store current selection
    int const current_index = ui->groupFilterCombo->currentIndex();
    QString current_text;
    if (current_index >= 0 && current_index < ui->groupFilterCombo->count()) {
        current_text = ui->groupFilterCombo->itemText(current_index);
    }

    // Update the group filter combo box when groups change
    _populateGroupFilterCombo();

    // Restore selection
    restoreGroupFilterSelection(ui->groupFilterCombo, current_index, current_text);
}

void DigitalIntervalSeriesInspector::_populateGroupFilterCombo() {
    populateGroupFilterCombo(ui->groupFilterCombo, groupManager());
}

void DigitalIntervalSeriesInspector::_moveIntervalsToGroup(int group_id) {
    if (!_data_view || !groupManager()) {
        return;
    }

    auto selected_entity_ids = _data_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "DigitalIntervalSeriesInspector: No intervals selected to move to group." << std::endl;
        return;
    }

    std::unordered_set<EntityId> const entity_ids_set(selected_entity_ids.begin(), selected_entity_ids.end());

    // First, remove entities from their current groups
    groupManager()->ungroupEntities(entity_ids_set);

    // Then, assign entities to the specified group
    groupManager()->assignEntitiesToGroup(group_id, entity_ids_set);

    // Refresh the view to show updated group information
    if (_data_view) {
        _data_view->updateView();
    }

    std::cout << "DigitalIntervalSeriesInspector: Moved " << selected_entity_ids.size()
              << " selected intervals to group " << group_id << std::endl;
}

void DigitalIntervalSeriesInspector::_removeIntervalsFromGroup() {
    if (!_data_view || !groupManager()) {
        return;
    }

    auto selected_entity_ids = _data_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "DigitalIntervalSeriesInspector: No intervals selected to remove from group." << std::endl;
        return;
    }

    std::unordered_set<EntityId> const entity_ids_set(selected_entity_ids.begin(), selected_entity_ids.end());

    // Remove entities from all groups
    groupManager()->ungroupEntities(entity_ids_set);

    // Refresh the view to show updated group information
    if (_data_view) {
        _data_view->updateView();
    }

    std::cout << "DigitalIntervalSeriesInspector: Removed " << selected_entity_ids.size()
              << " selected intervals from their groups." << std::endl;
}

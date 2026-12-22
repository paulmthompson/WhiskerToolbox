#include "AnalogTimeSeriesInspector.hpp"
#include "ui_AnalogTimeSeriesInspector.h"

#include "DataExport_Widget/GenericDataSaver_Widget.hpp"
#include "DataManager/DataManager.hpp"

#include <QVBoxLayout>

AnalogTimeSeriesInspector::AnalogTimeSeriesInspector(
        std::shared_ptr<DataManager> data_manager,
        GroupManager * group_manager,
        QWidget * parent)
    : BaseInspector(std::move(data_manager), group_manager, parent),
      ui(new Ui::AnalogTimeSeriesInspector) {
    ui->setupUi(this);

    _saver_widget = new GenericDataSaver_Widget(
            DM_DataType::Analog, dataManager(), commandDispatcher(), ui->export_section);
    auto * export_layout = new QVBoxLayout();
    export_layout->setContentsMargins(0, 0, 0, 0);
    export_layout->addWidget(_saver_widget);

    // Setup collapsible export section
    ui->export_section->setContentLayout(*export_layout);
    ui->export_section->setTitle("Export Options");
    ui->export_section->toggle(false);// Start collapsed
    connect(_saver_widget, &GenericDataSaver_Widget::layoutChanged,
            ui->export_section, &Section::updateHeights);
}

AnalogTimeSeriesInspector::~AnalogTimeSeriesInspector() {
    AnalogTimeSeriesInspector::removeCallbacks();
    delete ui;
}

void AnalogTimeSeriesInspector::setActiveKey(std::string const & key) {
    _active_key = key;
    if (_saver_widget) {
        _saver_widget->setActiveKey(key);
    }
}

void AnalogTimeSeriesInspector::setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
    BaseInspector::setCommandDispatcher(dispatcher);
    if (_saver_widget) {
        _saver_widget->setCommandDispatcher(dispatcher);
    }
}

void AnalogTimeSeriesInspector::removeCallbacks() {
    // AnalogTimeSeriesInspector doesn't use observers currently
}

void AnalogTimeSeriesInspector::updateView() {
    // AnalogTimeSeriesInspector auto-updates through setActiveKey
    // No explicit updateTable method
}

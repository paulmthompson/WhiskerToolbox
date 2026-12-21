#include "DataImport_Widget.hpp"
#include "ui_DataImport_Widget.h"

#include "DataImportTypeRegistry.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
#include "EditorState/SelectionContext.hpp"
#include "GenericDataImport_Widget.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "ImportPreviewContext.hpp"

#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>

#include <array>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>

namespace {

struct StandardImportType {
    char const * type_id;
    char const * display_name;
    DM_DataType dm_type;
};

constexpr std::array<StandardImportType, 8> kStandardImportTypes = {{
        {.type_id = "TimeFrame", .display_name = "Time Frame", .dm_type = DM_DataType::Time},
        {.type_id = "AnalogTimeSeries", .display_name = "Analog Time Series", .dm_type = DM_DataType::Analog},
        {.type_id = "DigitalEventSeries", .display_name = "Digital Event Series", .dm_type = DM_DataType::DigitalEvent},
        {.type_id = "DigitalIntervalSeries", .display_name = "Digital Interval Series", .dm_type = DM_DataType::DigitalInterval},
        {.type_id = "LineData", .display_name = "Line Data", .dm_type = DM_DataType::Line},
        {.type_id = "MaskData", .display_name = "Mask Data", .dm_type = DM_DataType::Mask},
        {.type_id = "PointData", .display_name = "Point Data", .dm_type = DM_DataType::Points},
        {.type_id = "TensorData", .display_name = "Tensor Data", .dm_type = DM_DataType::Tensor},
}};

std::optional<StandardImportType> findStandardImportType(QString const & data_type) {
    for (auto const & entry: kStandardImportTypes) {
        if (data_type == QLatin1StringView(entry.type_id)) {
            return entry;
        }
    }
    return std::nullopt;
}

}// namespace

DataImport_Widget::DataImport_Widget(
        std::shared_ptr<DataImportWidgetState> state,
        std::shared_ptr<DataManager> data_manager,
        SelectionContext * selection_context,
        QWidget * parent,
        commands::CommandDispatcher * dispatcher,
        std::function<void()> on_export_load_config)
    : QWidget(parent),
      ui(new Ui::DataImport_Widget),
      _state(std::move(state)),
      _data_manager(std::move(data_manager)),
      _selection_context(selection_context),
      _command_dispatcher(dispatcher),
      _on_export_load_config(std::move(on_export_load_config)) {
    ui->setupUi(this);

    // Connect to SelectionContext for passive awareness
    connectToSelectionContext(_selection_context, this);

    // Set up data type combo box
    _setupDataTypeCombo();

    // Connect combo box to handler
    connect(ui->dataTypeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &DataImport_Widget::_onDataTypeComboChanged);

    // Connect to state changes
    connect(_state.get(), &DataImportWidgetState::selectedImportTypeChanged,
            this, &DataImport_Widget::_onStateTypeChanged);

    // Connect export load config footer button
    ui->exportLoadConfigButton->setEnabled(static_cast<bool>(_on_export_load_config));
    connect(ui->exportLoadConfigButton, &QPushButton::clicked,
            this, &DataImport_Widget::_onExportLoadConfigClicked);

    // Initialize from state if there's a previously selected type
    QString const initial_type = _state->selectedImportType();
    if (!initial_type.isEmpty()) {
        _switchToDataType(initial_type);
    } else {
        _updateHeader(QString());
    }
}

DataImport_Widget::~DataImport_Widget() {
    delete ui;
}

void DataImport_Widget::onDataFocusChanged(
        EditorLib::SelectedDataKey const & /* data_key */,
        QString const & data_type) {
    // Update state (this will trigger _onStateTypeChanged if different)
    _state->setSelectedImportType(data_type);
}

void DataImport_Widget::_onDataTypeComboChanged(int index) {
    if (index < 0) {
        return;
    }

    QString const data_type = ui->dataTypeCombo->itemData(index).toString();
    if (!data_type.isEmpty()) {
        _state->setSelectedImportType(data_type);
    }
}

void DataImport_Widget::_onStateTypeChanged(QString const & type) {
    _switchToDataType(type);

    // Update combo box to match (without triggering signal)
    ui->dataTypeCombo->blockSignals(true);
    int const index = ui->dataTypeCombo->findData(type);
    if (index >= 0) {
        ui->dataTypeCombo->setCurrentIndex(index);
    }
    ui->dataTypeCombo->blockSignals(false);
}

void DataImport_Widget::setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
    _command_dispatcher = dispatcher;
    for (auto & [type_key, widget]: _type_widgets) {
        (void) type_key;
        if (auto * generic = qobject_cast<GenericDataImport_Widget *>(widget)) {
            generic->setCommandDispatcher(dispatcher);
        }
    }
}

void DataImport_Widget::setExportLoadConfigCallback(std::function<void()> callback) {
    _on_export_load_config = std::move(callback);
    ui->exportLoadConfigButton->setEnabled(static_cast<bool>(_on_export_load_config));
}

void DataImport_Widget::_onExportLoadConfigClicked() {
    if (_on_export_load_config) {
        _on_export_load_config();
    }
}

GenericDataImport_Widget * DataImport_Widget::currentGenericWidget() const {
    return qobject_cast<GenericDataImport_Widget *>(ui->stackedWidget->currentWidget());
}

void DataImport_Widget::applySuggestedParameters(nlohmann::json const & patch) const {
    if (auto * generic = currentGenericWidget()) {
        generic->applySuggestedParameters(patch);
    }
}

void DataImport_Widget::_setupDataTypeCombo() {
    ui->dataTypeCombo->clear();

    // Add a "Select type..." placeholder
    ui->dataTypeCombo->addItem(tr("Select data type..."), QString());

    std::set<QString> added_types;
    auto const & loader_registry = LoaderRegistry::getInstance();

    // Add all standard types backed by LoaderRegistry + GenericDataImport_Widget
    for (auto const & entry: kStandardImportTypes) {
        if (!loader_registry.getSupportedLoadFormats(entry.dm_type).empty()) {
            QString const type_id = QString::fromLatin1(entry.type_id);
            ui->dataTypeCombo->addItem(QString::fromLatin1(entry.display_name), type_id);
            added_types.insert(type_id);
        }
    }

    // Also include any custom types registered only in DataImportTypeRegistry
    auto const & legacy_registry = DataImportTypeRegistry::instance();
    for (QString const & type: legacy_registry.supportedTypes()) {
        if (added_types.contains(type)) {
            continue;
        }
        QString const display_name = legacy_registry.displayName(type);
        ui->dataTypeCombo->addItem(display_name.isEmpty() ? type : display_name, type);
        added_types.insert(type);
    }
}

void DataImport_Widget::_switchToDataType(QString const & data_type) {
    _updateHeader(data_type);

    if (data_type.isEmpty()) {
        // Show placeholder/empty state
        ui->stackedWidget->setCurrentWidget(ui->emptyPage);
        emit clearPreviewRequested();
        return;
    }

    QWidget * widget = _getOrCreateWidgetForType(data_type);
    if (widget) {
        ui->stackedWidget->setCurrentWidget(widget);
        if (auto * generic = qobject_cast<GenericDataImport_Widget *>(widget)) {
            emit previewContextChanged(generic->currentPreviewContext());
        } else {
            emit clearPreviewRequested();
        }
    } else {
        // Type not registered - show placeholder
        ui->stackedWidget->setCurrentWidget(ui->emptyPage);
        ui->emptyLabel->setText(tr("No import widget available for type: %1").arg(data_type));
        emit clearPreviewRequested();
    }
}

QWidget * DataImport_Widget::_getOrCreateWidgetForType(QString const & data_type) {
    // Check cache first
    auto it = _type_widgets.find(data_type);
    if (it != _type_widgets.end()) {
        return it->second;
    }

    QWidget * widget = nullptr;

    // Prefer GenericDataImport_Widget for all LoaderRegistry-backed standard types
    if (auto const std_type = findStandardImportType(data_type)) {
        auto const formats = LoaderRegistry::getInstance().getSupportedLoadFormats(std_type->dm_type);
        if (!formats.empty()) {
            auto * generic_widget = new GenericDataImport_Widget(
                    std_type->dm_type,
                    data_type,
                    _data_manager,
                    _command_dispatcher,
                    this);
            connect(generic_widget, &GenericDataImport_Widget::importCompleted,
                    this, &DataImport_Widget::importCompleted);
            connect(generic_widget, &GenericDataImport_Widget::previewContextChanged,
                    this, [this, generic_widget](ImportPreviewContext const & ctx) {
                        if (currentGenericWidget() == generic_widget) {
                            emit previewContextChanged(ctx);
                        }
                    });
            connect(generic_widget, &GenericDataImport_Widget::testResultReady,
                    this, [this, generic_widget](DM_DataType dt, BatchLoadResult const & res) {
                        if (currentGenericWidget() == generic_widget) {
                            emit testResultReady(dt, res);
                        }
                    });
            connect(generic_widget, &GenericDataImport_Widget::testFailed,
                    this, [this, generic_widget](QString const & err) {
                        if (currentGenericWidget() == generic_widget) {
                            emit testFailed(err);
                        }
                    });
            widget = generic_widget;
        }
    }

    // Fall back to DataImportTypeRegistry for any custom/non-standard widget types
    if (!widget) {
        auto const & registry = DataImportTypeRegistry::instance();
        widget = registry.createWidget(data_type, _data_manager, this);
    }

    if (widget) {
        // Add to stacked widget and cache
        ui->stackedWidget->addWidget(widget);
        _type_widgets[data_type] = widget;
    }

    return widget;
}

void DataImport_Widget::_updateHeader(QString const & data_type) {
    if (data_type.isEmpty()) {
        ui->headerLabel->setText(tr("Data Import"));
        setWindowTitle(tr("Data Import"));
    } else {
        QString display_name;
        if (auto const std_type = findStandardImportType(data_type)) {
            display_name = QString::fromLatin1(std_type->display_name);
        } else {
            auto const & registry = DataImportTypeRegistry::instance();
            display_name = registry.displayName(data_type);
        }
        QString const title = display_name.isEmpty() ? data_type : display_name;

        ui->headerLabel->setText(tr("Import %1").arg(title));
        setWindowTitle(tr("Import %1").arg(title));
    }
}

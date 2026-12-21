#include "TensorInspector.hpp"

#include "TensorDesign/TensorColumnViews.hpp"
#include "TensorDesigner.hpp"

#include "Common/Collapsible_Widget/Section.hpp"
#include "DataExport_Widget/GenericDataSaver_Widget.hpp"
#include "DataManager/DataManager.hpp"

//https://stackoverflow.com/questions/72533139/libtorch-errors-when-used-with-qt-opencv-and-point-cloud-library
#undef slots
#include "Tensors/TensorData.hpp"
#define slots Q_SLOTS

#include "DataManager_Widget/utils/DataManager_Widget_utils.hpp"
#include "EditorState/SelectionContext.hpp"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include <iostream>

TensorInspector::TensorInspector(
        std::shared_ptr<DataManager> data_manager,
        GroupManager * group_manager,
        QWidget * parent)
    : BaseInspector(std::move(data_manager), group_manager, parent) {
    _setupDesignerUi();
}

TensorInspector::~TensorInspector() {
    TensorInspector::removeCallbacks();
}

void TensorInspector::setActiveKey(std::string const & key) {
    if (_active_key == key && _callback_id != -1) {
        return;
    }

    removeCallbacks();
    _active_key = key;
    _assignCallbacks();

    // If the active key has a LazyColumnTensorStorage tensor, set it on the designer
    if (_designer && !key.empty()) {
        _designer->setTensorKey(key);
    }

    if (_saver_widget) {
        _saver_widget->setActiveKey(key);
    }
    if (_view_prefix_edit && !_active_key.empty()) {
        _view_prefix_edit->setText(QString::fromStdString(_active_key));
    }
    _updateSectionVisibility();
}

void TensorInspector::setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
    BaseInspector::setCommandDispatcher(dispatcher);
    if (_saver_widget) {
        _saver_widget->setCommandDispatcher(dispatcher);
    }
}

void TensorInspector::removeCallbacks() {
    remove_callback(dataManager().get(), _active_key, _callback_id);
}

void TensorInspector::updateView() {
    // TensorInspector doesn't maintain its own UI - TensorDataView handles the table
    // This method is called when data changes, but the actual view update
    // is handled by TensorDataView through its own callbacks
}

void TensorInspector::setSelectionContext(SelectionContext * context) {
    if (_designer) {
        _designer->setSelectionContext(context);
    }
}

void TensorInspector::setOperationContext(EditorLib::OperationContext * context) {
    if (_designer) {
        _designer->setOperationContext(context);
    }
}

void TensorInspector::setPipelineLibraryDir(QString const & library_dir) {
    if (_designer) {
        _designer->setPipelineLibraryDir(library_dir);
    }
}

// =============================================================================
// Private slots
// =============================================================================

void TensorInspector::_onDataChanged() {
    updateView();
    _updateSectionVisibility();
}

void TensorInspector::_onTensorCreated(QString const & key) {
    setActiveKey(key.toStdString());
    emit tensorCreated(key);
}

void TensorInspector::_onCreateColumnViews() {
    if (_active_key.empty()) {
        QMessageBox::warning(this, QStringLiteral("Warning"),
                             QStringLiteral("No tensor selected"));
        return;
    }

    auto prefix = _view_prefix_edit->text().toStdString();
    if (prefix.empty()) {
        prefix = _active_key;
    }

    auto const count = Neuralyzer::TensorDesign::createTensorColumnViews(
            *dataManager(), _active_key, prefix, {});

    if (count > 0) {
        QMessageBox::information(this, QStringLiteral("Column Views"),
                                 QStringLiteral("Created %1 AnalogTimeSeries column view(s)")
                                         .arg(count));
    } else {
        QMessageBox::warning(this, QStringLiteral("Column Views"),
                             QStringLiteral("Failed to create column views. "
                                            "Check that the tensor is 2D."));
    }
}

// =============================================================================
// Private implementation
// =============================================================================

void TensorInspector::_setupDesignerUi() {
    auto * layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    auto * title_label = new QLabel(QStringLiteral("<b>Tensor Inspector</b>"), this);
    layout->addWidget(title_label);

    // Embed TensorDesigner
    _designer = new TensorDesigner(dataManager(), this);
    layout->addWidget(_designer);

    connect(_designer, &TensorDesigner::tensorCreated,
            this, &TensorInspector::_onTensorCreated);

    // === Export Section (collapsible) ===
    _export_section = new Section(this, QStringLiteral("Export"));
    auto * export_layout = new QVBoxLayout();
    export_layout->setContentsMargins(0, 0, 0, 0);

    _saver_widget = new GenericDataSaver_Widget(
            DM_DataType::Tensor, dataManager(), commandDispatcher(), _export_section);
    export_layout->addWidget(_saver_widget);

    _export_section->setContentLayout(*export_layout);
    connect(_saver_widget, &GenericDataSaver_Widget::layoutChanged,
            _export_section, &Section::updateHeights);
    layout->addWidget(_export_section);

    // === Populate from Analog Section (collapsible, shown when tensor is empty) ===
    _populate_section = new Section(this, QStringLiteral("Create from AnalogTimeSeries"));
    auto * populate_content = new QWidget(this);
    auto * populate_layout = new QVBoxLayout(populate_content);
    populate_layout->setContentsMargins(0, 0, 0, 0);

    auto * group_layout = new QHBoxLayout();
    group_layout->addWidget(new QLabel(QStringLiteral("Channel group:"), this));
    _analog_group_combo = new QComboBox(this);
    _analog_group_combo->setToolTip(
            QStringLiteral("Groups of AnalogTimeSeries sharing a common prefix"));
    group_layout->addWidget(_analog_group_combo, 1);

    _refresh_groups_btn = new QPushButton(QStringLiteral("Refresh"), this);
    _refresh_groups_btn->setToolTip(QStringLiteral("Re-scan DataManager for analog channel groups"));
    group_layout->addWidget(_refresh_groups_btn);
    populate_layout->addLayout(group_layout);

    _populate_btn = new QPushButton(QStringLiteral("Populate Tensor"), this);
    _populate_btn->setToolTip(
            QStringLiteral("Pack the selected analog channels into this tensor"));
    populate_layout->addWidget(_populate_btn);

    _populate_section->setContentLayout(*populate_layout);
    layout->addWidget(_populate_section);

    connect(_refresh_groups_btn, &QPushButton::clicked,
            this, &TensorInspector::_onRefreshAnalogGroups);
    connect(_populate_btn, &QPushButton::clicked,
            this, &TensorInspector::_onPopulateFromAnalog);

    // === Column Views Section (collapsible) ===
    _column_views_section = new Section(this, QStringLiteral("Column Views"));
    auto * views_content = new QWidget(this);
    auto * views_layout = new QVBoxLayout(views_content);
    views_layout->setContentsMargins(0, 0, 0, 0);

    auto * prefix_layout = new QHBoxLayout();
    prefix_layout->addWidget(new QLabel(QStringLiteral("Key prefix:"), this));
    _view_prefix_edit = new QLineEdit(this);
    _view_prefix_edit->setPlaceholderText(QStringLiteral("e.g. tensor_views"));
    prefix_layout->addWidget(_view_prefix_edit);
    views_layout->addLayout(prefix_layout);

    _create_views_btn = new QPushButton(QStringLiteral("Create Column Views"), this);
    _create_views_btn->setToolTip(
            QStringLiteral("Create zero-copy AnalogTimeSeries views for each column"));
    views_layout->addWidget(_create_views_btn);

    _column_views_section->setContentLayout(*views_layout);
    layout->addWidget(_column_views_section);

    connect(_create_views_btn, &QPushButton::clicked,
            this, &TensorInspector::_onCreateColumnViews);

    layout->addStretch();
}

void TensorInspector::_assignCallbacks() {
    if (!_active_key.empty()) {
        auto tensor_data = dataManager()->getData<TensorData>(_active_key);
        if (tensor_data) {
            _callback_id = dataManager()->addCallbackToData(_active_key, [this]() { _onDataChanged(); });
        } else {
            std::cerr << "TensorInspector: No TensorData found for key '" << _active_key
                      << "' to attach callback." << std::endl;
        }
    }
}

void TensorInspector::_onPopulateFromAnalog() {
    if (_active_key.empty()) {
        QMessageBox::warning(this, QStringLiteral("Warning"),
                             QStringLiteral("No tensor selected"));
        return;
    }

    auto const idx = _analog_group_combo->currentIndex();
    if (idx < 0 || static_cast<std::size_t>(idx) >= _cached_groups.size()) {
        QMessageBox::warning(this, QStringLiteral("Warning"),
                             QStringLiteral("No channel group selected. Click Refresh first."));
        return;
    }

    // Copy all member data to locals before calling into DataManager.
    // setData() triggers observer notifications that can destroy this widget.
    auto const tensor_key = _active_key;
    auto const group = _cached_groups[static_cast<std::size_t>(idx)];
    auto dm = dataManager();
    QPointer<TensorInspector> const guard(this);

    auto const success = Neuralyzer::TensorDesign::populateTensorFromAnalogKeys(
            *dm, tensor_key, group.keys);

    if (!guard) {
        return;// 'this' was destroyed during observer notification
    }

    if (success) {
        QMessageBox::information(this, QStringLiteral("Success"),
                                 QStringLiteral("Tensor populated with %1 channels from \"%2\"")
                                         .arg(group.keys.size())
                                         .arg(QString::fromStdString(group.prefix)));
        _updateSectionVisibility();
    } else {
        QMessageBox::warning(this, QStringLiteral("Error"),
                             QStringLiteral("Failed to populate tensor. Ensure all channels "
                                            "share the same TimeFrame and sample count."));
    }
}

void TensorInspector::_onRefreshAnalogGroups() {
    _cached_groups = Neuralyzer::TensorDesign::discoverAnalogKeyGroups(*dataManager());

    _analog_group_combo->clear();
    for (auto const & group: _cached_groups) {
        auto const label = QString::fromStdString(group.prefix) +
                           QStringLiteral(" (%1 channels)").arg(group.keys.size());
        _analog_group_combo->addItem(label);
    }

    _populate_btn->setEnabled(!_cached_groups.empty());
}

void TensorInspector::_updateSectionVisibility() {
    if (_active_key.empty()) {
        return;
    }

    auto tensor = dataManager()->getData<TensorData>(_active_key);
    bool const is_empty = !tensor || tensor->isEmpty();

    // Show populate section only when tensor is empty
    if (_populate_section) {
        _populate_section->setVisible(is_empty);
        if (is_empty) {
            _onRefreshAnalogGroups();
        }
    }

    // Show column views and export only when tensor has data
    if (_column_views_section) {
        _column_views_section->setVisible(!is_empty);
    }
    if (_export_section) {
        _export_section->setVisible(!is_empty);
    }
}

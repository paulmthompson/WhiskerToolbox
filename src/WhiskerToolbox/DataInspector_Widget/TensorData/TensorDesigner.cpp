/**
 * @file TensorDesigner.cpp
 * @brief Implementation of `TensorDesigner` `RowSourceSpec` selection, `ColumnSpec` list management, and lazy builds
 */
#include "TensorDesigner.hpp"

#include "ColumnConfigDialog.hpp"

#include "DataInspector_Widget/DataInspectorState.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "EditorState/SelectionContext.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/ColumnRecipePresetRegistry.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/DesignPresetRegistry.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TimeFrame/TimeFrame.hpp"

//https://stackoverflow.com/questions/72533139/libtorch-errors-when-used-with-qt-opencv-and-point-cloud-library
#undef slots
#include "Tensors/TensorData.hpp"
#define slots Q_SLOTS

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariant>

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <type_traits>
#include <utility>

namespace {

using Neuralyzer::TensorDesign::ColumnSpec;
using Neuralyzer::TensorDesign::CompiledTensorDesignPlan;
using Neuralyzer::TensorDesign::DesignSpec;
using Neuralyzer::TensorDesign::RowSourceKind;
using Neuralyzer::TensorDesign::RowSourceSpec;

[[nodiscard]] int rowSourceKindToComboIndex(RowSourceKind const kind) noexcept {
    switch (kind) {
        case RowSourceKind::DataContainer:
            return 1;
        case RowSourceKind::TimeFrame:
            return 2;
        case RowSourceKind::EntityGroup:
            return 3;
        case RowSourceKind::None:
            return 0;
    }
    return 0;
}

[[nodiscard]] RowSourceKind comboIndexToRowSourceKind(int const index) noexcept {
    switch (index) {
        case 1:
            return RowSourceKind::DataContainer;
        case 2:
            return RowSourceKind::TimeFrame;
        case 3:
            return RowSourceKind::EntityGroup;
        default:
            return RowSourceKind::None;
    }
}

[[nodiscard]] QString rowSourceDescription(int const combo_index) {
    switch (combo_index) {
        case 1:
            return QStringLiteral(
                    "One row per element or sample of a DataManager container "
                    "(intervals, events, points, lines, masks, analog series, or 2D tensor).");
        case 2:
            return QStringLiteral(
                    "One row per frame (0…N−1) of a registered TimeFrame clock.");
        case 3:
            return QStringLiteral(
                    "One row per live member of an EntityGroup (ContainerCohort or homogeneous discrete elements).");
        default:
            return QStringLiteral("Choose which workspace source seeds the table rows.");
    }
}

[[nodiscard]] QString toQString(std::string_view const sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] bool isValidRowDataContainerType(DM_DataType const type) noexcept {
    return type == DM_DataType::Analog || type == DM_DataType::DigitalEvent ||
           type == DM_DataType::DigitalInterval || type == DM_DataType::Mask ||
           type == DM_DataType::Line || type == DM_DataType::Points ||
           type == DM_DataType::Tensor;
}

template<typename Descriptor>
[[nodiscard]] QString presetParameterHint(Descriptor const & descriptor) {
    QStringList names;
    if constexpr (std::is_same_v<std::decay_t<Descriptor>,
                                 Neuralyzer::TensorDesign::DesignPresetDescriptor>) {
        for (auto const & field: descriptor.parameters.fields) {
            names << QString::fromStdString(field.name);
        }
    } else {
        for (auto const & field: descriptor.parameters().fields) {
            names << QString::fromStdString(field.name);
        }
    }
    return names.join(QStringLiteral(", "));
}

[[nodiscard]] std::vector<std::string> parseSourceKeys(QString const & text) {
    std::vector<std::string> keys;
    for (auto const & part: text.split(QStringLiteral(","), Qt::SkipEmptyParts)) {
        auto const trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            keys.push_back(trimmed.toStdString());
        }
    }
    return keys;
}

[[nodiscard]] QString describeColumnSpec(
        ColumnSpec const & col,
        DataManager const * const dm) {
    QString text = QString::fromStdString(col.name);
    if (!col.source_key.empty()) {
        text += QStringLiteral(" [src: %1]").arg(QString::fromStdString(col.source_key));
        if (dm != nullptr) {
            DM_DataType const src_type = dm->getType(col.source_key);
            if (src_type != DM_DataType::Unknown) {
                text += QStringLiteral(" (%1)").arg(toQString(dataTypeDisplayName(src_type)));
            }
        }
    }
    if (col.window_pipeline.has_value() && !col.window_pipeline->steps.empty()) {
        text += QStringLiteral(" [window: %1 step(s)]")
                        .arg(static_cast<int>(col.window_pipeline->steps.size()));
    }
    if (col.pipeline.range_reduction.has_value()) {
        text += QStringLiteral(" \u2192 %1")
                        .arg(QString::fromStdString(col.pipeline.range_reduction->reduction_name));
    } else if (!col.pipeline.steps.empty()) {
        text += QStringLiteral(" \u2192 %1")
                        .arg(QString::fromStdString(col.pipeline.steps.back().transform_name));
    }
    return text;
}

}// namespace

TensorDesigner::TensorDesigner(
        std::shared_ptr<DataManager> data_manager,
        QWidget * const parent)
    : QWidget(parent),
      _data_manager(std::move(data_manager)),
      _row_source(std::make_unique<RowSourceSpec>()) {
    _setupUi();
    _connectSignals();
}

TensorDesigner::~TensorDesigner() = default;

void TensorDesigner::setSelectionContext(SelectionContext * const context) {
    if (_selection_context != nullptr) {
        disconnect(_selection_context, nullptr, this, nullptr);
    }
    _selection_context = context;
    if (_selection_context != nullptr) {
        connect(_selection_context, &SelectionContext::dataFocusChanged,
                this, [this](auto const & key, auto const & type, auto const & /*source*/) {
                    _onDataFocusChanged(key.toString(), type);
                });
    }
}

void TensorDesigner::setOperationContext(EditorLib::OperationContext * const context) {
    _operation_context = context;
}

void TensorDesigner::setPipelineLibraryDir(QString const & library_dir) {
    _pipeline_library_dir = library_dir;
}

void TensorDesigner::setInspectorState(std::shared_ptr<DataInspectorState> state) {
    _inspector_state = std::move(state);
}

void TensorDesigner::setTensorKey(std::string const & key) {
    _tensor_key = key;
}

std::string TensorDesigner::toJson() const {
    DesignSpec spec;
    spec.tensor_key = _tensor_key;
    spec.row_source = *_row_source;
    spec.columns = _columns;
    return Neuralyzer::TensorDesign::serializeDesignSpecJson(spec);
}

bool TensorDesigner::fromJson(std::string const & json) {
    auto spec = Neuralyzer::TensorDesign::parseAndExpandDesignSpecJson(json);
    if (!spec.has_value()) {
        _updateStatus(QStringLiteral("Failed to load DesignSpec JSON"));
        return false;
    }

    *_row_source = spec->row_source;
    if (!spec->tensor_key.empty()) {
        _tensor_key = spec->tensor_key;
    }
    _columns = std::move(spec->columns);

    int const combo_idx = rowSourceKindToComboIndex(_row_source->kind);
    _row_type_combo->blockSignals(true);
    _row_type_combo->setCurrentIndex(combo_idx);
    _row_type_combo->blockSignals(false);
    _updateRowTypeDescription(combo_idx);

    RowSourceSpec const target_rs = *_row_source;
    _populateRowSourceKeys();
    *_row_source = target_rs;
    _selectCurrentRowSourceItem();

    _refreshColumnList();
    _updateStatus(QStringLiteral("Configuration loaded: %1 column(s)")
                          .arg(static_cast<int>(_columns.size())));
    return true;
}

void TensorDesigner::_onRowSourceTypeChanged(int const index) {
    RowSourceKind const kind = comboIndexToRowSourceKind(index);
    *_row_source = RowSourceSpec{.kind = kind};
    _updateRowTypeDescription(index);
    _populateRowSourceKeys();
}

void TensorDesigner::_updateRowTypeDescription(int const combo_index) {
    QString const description = rowSourceDescription(combo_index);
    if (_row_type_description_label != nullptr) {
        _row_type_description_label->setText(description);
    }
    if (_row_type_combo != nullptr) {
        _row_type_combo->setToolTip(description);
    }
}

void TensorDesigner::_onRowSourceKeyChanged(int const index) {
    if (index < 0 || !_data_manager) {
        _row_source->data_key.clear();
        _row_source->time_key.clear();
        _row_source->group_id = 0U;
        _row_info_label->setText(QStringLiteral("No row source selected"));
        return;
    }

    QVariant const data = _row_source_combo->itemData(index);
    switch (_row_source->kind) {
        case RowSourceKind::DataContainer: {
            _row_source->data_key = data.toString().toStdString();
            _row_source->time_key.clear();
            _row_source->group_id = 0U;
            auto const var = _data_manager->getDataVariant(_row_source->data_key);
            auto const count = var.has_value()
                                       ? Neuralyzer::TypeTraits::variantElementCount(*var)
                                       : std::nullopt;
            DM_DataType const dt = _data_manager->getType(_row_source->data_key);
            if (count.has_value()) {
                _row_info_label->setText(
                        QStringLiteral("Rows: %1 (%2)")
                                .arg(static_cast<qulonglong>(*count))
                                .arg(toQString(dataTypeDisplayName(dt))));
            } else {
                _row_info_label->setText(QStringLiteral("Container unavailable"));
            }
            break;
        }
        case RowSourceKind::TimeFrame: {
            _row_source->time_key = data.toString().toStdString();
            _row_source->data_key.clear();
            _row_source->group_id = 0U;
            auto const tf = _data_manager->getTime(TimeKey(_row_source->time_key));
            if (tf) {
                _row_info_label->setText(
                        QStringLiteral("Rows: %1 TimeFrame indices")
                                .arg(tf->getTotalFrameCount()));
            } else {
                _row_info_label->setText(QStringLiteral("TimeFrame unavailable"));
            }
            break;
        }
        case RowSourceKind::EntityGroup: {
            _row_source->group_id = data.toULongLong();
            _row_source->data_key.clear();
            _row_source->time_key.clear();
            auto const * groups = _data_manager->getEntityGroupManager();
            auto const desc = (groups != nullptr)
                                      ? groups->getGroupDescriptor(GroupId{_row_source->group_id})
                                      : std::nullopt;
            if (desc.has_value()) {
                QString const role_str =
                        (desc->role == GroupRole::ContainerCohort)
                                ? QStringLiteral("ContainerCohort")
                                : QStringLiteral("ElementGroup");
                _row_info_label->setText(
                        QStringLiteral("Rows: %1 members (%2)")
                                .arg(static_cast<qulonglong>(desc->entity_count))
                                .arg(role_str));
            } else {
                _row_info_label->setText(QStringLiteral("EntityGroup unavailable"));
            }
            break;
        }
        case RowSourceKind::None:
            _row_info_label->setText(QStringLiteral("No row source selected"));
            break;
    }
}

void TensorDesigner::_onAddColumnClicked() {
    if (_row_source->kind == RowSourceKind::None) {
        QMessageBox::warning(this, QStringLiteral("No Row Source"),
                             QStringLiteral("Please select a row source first."));
        return;
    }
    if (_active_dialog) {
        _active_dialog->raise();
        _active_dialog->activateWindow();
        return;
    }

    _pinInspectorForDialog();

    auto * dialog = new ColumnConfigDialog(
            _data_manager, *_row_source, _operation_context, _pipeline_library_dir, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::NonModal);
    _active_dialog = dialog;

    connect(dialog, &QDialog::accepted, this, &TensorDesigner::_onDialogAcceptedAdd);
    connect(dialog, &QDialog::finished, this, [this]() {
        _active_dialog = nullptr;
        _unpinInspectorAfterDialog();
    });
    dialog->show();
}

void TensorDesigner::_onApplyDesignPresetClicked() {
    auto const registry = Neuralyzer::TensorDesign::createBuiltInDesignPresetRegistry();
    auto const descriptors = registry.descriptors();
    if (descriptors.empty()) {
        _updateStatus(QStringLiteral("No design presets are registered."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Apply Table Preset"));
    auto * layout = new QVBoxLayout(&dialog);
    auto * form = new QFormLayout();

    auto * preset_combo = new QComboBox(&dialog);
    for (auto const * descriptor: descriptors) {
        preset_combo->addItem(
                QString::fromStdString(descriptor->display_name),
                QString::fromStdString(descriptor->id));
    }
    form->addRow(QStringLiteral("Preset"), preset_combo);

    auto * description_label = new QLabel(&dialog);
    description_label->setWordWrap(true);
    form->addRow(QStringLiteral("Description"), description_label);

    auto * row_source_key_edit = new QLineEdit(&dialog);
    auto * curvature_source_key_edit = new QLineEdit(&dialog);
    auto * spike_source_key_edit = new QLineEdit(&dialog);
    auto * angle_source_key_edit = new QLineEdit(&dialog);
    auto * keypoint_source_keys_edit = new QLineEdit(&dialog);
    auto * onset_pre_spin = new QSpinBox(&dialog);
    auto * onset_post_spin = new QSpinBox(&dialog);
    onset_pre_spin->setRange(0, 1'000'000'000);
    onset_post_spin->setRange(0, 1'000'000'000);

    form->addRow(QStringLiteral("Row source key"), row_source_key_edit);
    form->addRow(QStringLiteral("Curvature source key"), curvature_source_key_edit);
    form->addRow(QStringLiteral("Spike source key"), spike_source_key_edit);
    form->addRow(QStringLiteral("Angle source key"), angle_source_key_edit);
    form->addRow(QStringLiteral("Keypoint keys (comma-separated)"), keypoint_source_keys_edit);
    form->addRow(QStringLiteral("Onset pre (ClockTicks)"), onset_pre_spin);
    form->addRow(QStringLiteral("Onset post (ClockTicks)"), onset_post_spin);

    auto * hint_label = new QLabel(&dialog);
    hint_label->setWordWrap(true);
    form->addRow(QStringLiteral("Used fields"), hint_label);
    layout->addLayout(form);

    auto update_description = [&]() {
        auto const id = preset_combo->currentData().toString().toStdString();
        auto const * descriptor = registry.find(id);
        if (descriptor == nullptr) {
            description_label->clear();
            hint_label->clear();
            return;
        }
        description_label->setText(QString::fromStdString(descriptor->description));
        hint_label->setText(presetParameterHint(*descriptor));
    };
    update_description();
    connect(preset_combo, &QComboBox::currentIndexChanged, &dialog, update_description);

    auto * buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    if (_row_source->kind != RowSourceKind::None || !_columns.empty()) {
        auto const answer = QMessageBox::question(
                this,
                QStringLiteral("Replace Current Design?"),
                QStringLiteral("Applying a table preset replaces the current row source and columns. Continue?"));
        if (answer != QMessageBox::Yes) {
            return;
        }
    }

    Neuralyzer::TensorDesign::DesignPresetArgs args;
    args.row_source_key = row_source_key_edit->text().trimmed().toStdString();
    args.curvature_source_key = curvature_source_key_edit->text().trimmed().toStdString();
    args.spike_source_key = spike_source_key_edit->text().trimmed().toStdString();
    args.angle_source_key = angle_source_key_edit->text().trimmed().toStdString();
    args.keypoint_source_keys = parseSourceKeys(keypoint_source_keys_edit->text());
    args.onset_pre = onset_pre_spin->value();
    args.onset_post = onset_post_spin->value();

    auto const preset_id = preset_combo->currentData().toString().toStdString();
    auto spec = registry.expandToDesignSpec(preset_id, args);
    if (!spec.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Preset Expansion Failed"),
                             QStringLiteral("Required preset parameters are missing or invalid."));
        return;
    }

    *_row_source = spec->row_source;
    _columns = std::move(spec->columns);
    int const combo_idx = rowSourceKindToComboIndex(_row_source->kind);
    _row_type_combo->blockSignals(true);
    _row_type_combo->setCurrentIndex(combo_idx);
    _row_type_combo->blockSignals(false);
    _updateRowTypeDescription(combo_idx);
    RowSourceSpec const target_rs = *_row_source;
    _populateRowSourceKeys();
    *_row_source = target_rs;
    _selectCurrentRowSourceItem();
    _refreshColumnList();
    _updateStatus(QStringLiteral("Table preset applied: %1 columns")
                          .arg(static_cast<int>(_columns.size())));
}

void TensorDesigner::_onAddPresetClicked() {
    if (_row_source->kind == RowSourceKind::None) {
        QMessageBox::warning(this, QStringLiteral("No Row Source"),
                             QStringLiteral("Please select a row source first."));
        return;
    }

    auto const registry = Neuralyzer::TensorDesign::createBuiltInColumnRecipePresetRegistry();
    auto const descriptors = registry.descriptors();
    if (descriptors.empty()) {
        _updateStatus(QStringLiteral("No column presets are registered."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Add Column Preset"));
    auto * layout = new QVBoxLayout(&dialog);
    auto * form = new QFormLayout();

    auto * preset_combo = new QComboBox(&dialog);
    for (auto const * descriptor: descriptors) {
        if (descriptor->id() == "raster_events_relative") {
            continue;
        }
        preset_combo->addItem(
                QString::fromStdString(descriptor->display_name()),
                QString::fromStdString(descriptor->id()));
    }
    form->addRow(QStringLiteral("Preset"), preset_combo);

    auto * modifier_combo = new QComboBox(&dialog);
    modifier_combo->addItem(QStringLiteral("Full row / timestamp"), QString{});
    modifier_combo->addItem(QStringLiteral("Interval start (1-tick onset)"), QStringLiteral("interval_start"));
    modifier_combo->addItem(
            QStringLiteral("Window around interval start [-pre, +post]"),
            QStringLiteral("window_around_interval_start"));
    modifier_combo->addItem(
            QStringLiteral("Relative to interval start [window_start, window_end]"),
            QStringLiteral("bind_interval_start"));
    form->addRow(QStringLiteral("Row alignment"), modifier_combo);

    auto * description_label = new QLabel(&dialog);
    description_label->setWordWrap(true);
    form->addRow(QStringLiteral("Description"), description_label);

    auto * output_name_edit = new QLineEdit(&dialog);
    auto * source_key_edit = new QLineEdit(&dialog);
    auto * name_prefix_edit = new QLineEdit(&dialog);
    auto * source_keys_edit = new QLineEdit(&dialog);
    auto * pre_spin = new QSpinBox(&dialog);
    auto * post_spin = new QSpinBox(&dialog);
    auto * window_start_spin = new QDoubleSpinBox(&dialog);
    auto * window_end_spin = new QDoubleSpinBox(&dialog);

    pre_spin->setRange(0, 1'000'000'000);
    post_spin->setRange(0, 1'000'000'000);
    window_start_spin->setRange(-1'000'000'000.0, 1'000'000'000.0);
    window_end_spin->setRange(-1'000'000'000.0, 1'000'000'000.0);
    window_start_spin->setDecimals(3);
    window_end_spin->setDecimals(3);
    window_end_spin->setValue(15.0);

    form->addRow(QStringLiteral("Output name"), output_name_edit);
    form->addRow(QStringLiteral("Source key"), source_key_edit);
    form->addRow(QStringLiteral("Name prefix"), name_prefix_edit);
    form->addRow(QStringLiteral("Source keys (comma-separated)"), source_keys_edit);
    form->addRow(QStringLiteral("Pre (ClockTicks)"), pre_spin);
    form->addRow(QStringLiteral("Post (ClockTicks)"), post_spin);
    form->addRow(QStringLiteral("Window start"), window_start_spin);
    form->addRow(QStringLiteral("Window end"), window_end_spin);

    auto * hint_label = new QLabel(&dialog);
    hint_label->setWordWrap(true);
    form->addRow(QStringLiteral("Used fields"), hint_label);
    layout->addLayout(form);

    auto update_description = [&]() {
        auto const id = preset_combo->currentData().toString().toStdString();
        auto const * descriptor = registry.find(id);
        if (descriptor == nullptr) {
            description_label->clear();
            hint_label->clear();
            return;
        }
        description_label->setText(QString::fromStdString(descriptor->description()));
        hint_label->setText(presetParameterHint(*descriptor));
    };
    update_description();
    connect(preset_combo, &QComboBox::currentIndexChanged, &dialog, update_description);

    auto * buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    Neuralyzer::TensorDesign::ColumnRecipePresetArgs args;
    args.output_name = output_name_edit->text().trimmed().toStdString();
    args.source_key = source_key_edit->text().trimmed().toStdString();
    args.name_prefix = name_prefix_edit->text().trimmed().toStdString();
    args.source_keys = parseSourceKeys(source_keys_edit->text());
    args.pre = pre_spin->value();
    args.post = post_spin->value();
    args.window_start = window_start_spin->value();
    args.window_end = window_end_spin->value();

    auto const preset_id = preset_combo->currentData().toString().toStdString();
    auto const modifier_id = modifier_combo->currentData().toString().toStdString();
    auto lowered = Neuralyzer::TensorDesign::expandPresetToColumnSpecs(preset_id, args, modifier_id);
    if (!lowered.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Preset Expansion Failed"),
                             QStringLiteral("Required preset parameters or row alignment are invalid."));
        return;
    }

    std::size_t const added_count = lowered->size();
    for (auto & col: *lowered) {
        _columns.push_back(std::move(col));
    }
    _refreshColumnList();
    _updateStatus(QStringLiteral("Preset added: %1 columns total (+%2)")
                          .arg(static_cast<int>(_columns.size()))
                          .arg(static_cast<int>(added_count)));
}

void TensorDesigner::_onRemoveColumnClicked() {
    auto * item = _column_list->currentItem();
    if (item == nullptr) {
        return;
    }
    int const row = _column_list->row(item);
    if (row >= 0 && std::cmp_less(row, _columns.size())) {
        _columns.erase(_columns.begin() + row);
        _refreshColumnList();
        _updateStatus(QStringLiteral("Column removed: %1 columns remaining")
                              .arg(static_cast<int>(_columns.size())));
    }
}

void TensorDesigner::_onEditColumnClicked() {
    auto * item = _column_list->currentItem();
    if (item == nullptr) {
        return;
    }
    int const row = _column_list->row(item);
    if (row < 0 || std::cmp_greater_equal(row, _columns.size())) {
        return;
    }
    if (_active_dialog) {
        _active_dialog->raise();
        _active_dialog->activateWindow();
        return;
    }

    _pinInspectorForDialog();

    auto * dialog = new ColumnConfigDialog(
            _data_manager,
            *_row_source,
            _columns[static_cast<std::size_t>(row)],
            _operation_context,
            _pipeline_library_dir,
            this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::NonModal);
    _active_dialog = dialog;

    connect(dialog, &QDialog::accepted, this, [this, row]() {
        _onDialogAcceptedEdit(row);
    });
    connect(dialog, &QDialog::finished, this, [this]() {
        _active_dialog = nullptr;
        _unpinInspectorAfterDialog();
    });
    dialog->show();
}

void TensorDesigner::_onColumnDoubleClicked(QListWidgetItem * const item) {
    if (item != nullptr) {
        _onEditColumnClicked();
    }
}

void TensorDesigner::_onBuildClicked() {
    _buildTensor();
}

void TensorDesigner::_onSaveJsonClicked() {
    QString const file_path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Save Configuration"),
            QString(), QStringLiteral("JSON Files (*.json)"));
    if (file_path.isEmpty()) {
        return;
    }

    std::ofstream ofs(file_path.toStdString());
    if (ofs.is_open()) {
        ofs << toJson();
        _updateStatus(QStringLiteral("Configuration saved"));
    } else {
        _updateStatus(QStringLiteral("Failed to save configuration"));
    }
}

void TensorDesigner::_onLoadJsonClicked() {
    QString const file_path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Load Configuration"),
            QString(), QStringLiteral("JSON Files (*.json)"));
    if (file_path.isEmpty()) {
        return;
    }

    std::ifstream ifs(file_path.toStdString());
    if (ifs.is_open()) {
        std::string const content((std::istreambuf_iterator<char>(ifs)),
                                  std::istreambuf_iterator<char>());
        fromJson(content);
    } else {
        _updateStatus(QStringLiteral("Failed to open file"));
    }
}

void TensorDesigner::_onDataFocusChanged(
        QString const & data_key,
        QString const & /*data_type*/) {
    if (!data_key.isEmpty() && _data_manager) {
        DM_DataType const type = _data_manager->getType(data_key.toStdString());
        if (isValidRowDataContainerType(type)) {
            _updateStatus(QStringLiteral("Focused: %1 (%2) — use 'Add Column' to include")
                                  .arg(data_key, toQString(dataTypeDisplayName(type))));
        }
    }
}

void TensorDesigner::_setupUi() {
    _main_layout = new QVBoxLayout(this);
    _main_layout->setContentsMargins(4, 4, 4, 4);
    _main_layout->setSpacing(6);

    _row_section_label = new QLabel(QStringLiteral("<b>Row Source</b>"), this);
    _main_layout->addWidget(_row_section_label);

    auto * row_layout = new QHBoxLayout();
    row_layout->setSpacing(4);

    _row_type_combo = new QComboBox(this);
    _row_type_combo->addItem(QStringLiteral("(Select source...)"));
    _row_type_combo->addItem(QStringLiteral("Data Container"));
    _row_type_combo->addItem(QStringLiteral("TimeFrame"));
    _row_type_combo->addItem(QStringLiteral("Entity Group"));
    for (int i = 0; i < _row_type_combo->count(); ++i) {
        _row_type_combo->setItemData(i, rowSourceDescription(i), Qt::ToolTipRole);
    }
    _row_type_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row_layout->addWidget(_row_type_combo);

    _row_source_combo = new QComboBox(this);
    _row_source_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row_layout->addWidget(_row_source_combo);

    _main_layout->addLayout(row_layout);

    _row_type_description_label = new QLabel(this);
    _row_type_description_label->setWordWrap(true);
    _row_type_description_label->setStyleSheet(QStringLiteral("color: gray; font-size: 11px;"));
    _main_layout->addWidget(_row_type_description_label);

    _row_info_label = new QLabel(QStringLiteral("No row source selected"), this);
    _row_info_label->setStyleSheet(QStringLiteral("color: gray; font-size: 11px;"));
    _main_layout->addWidget(_row_info_label);

    _col_section_label = new QLabel(QStringLiteral("<b>Columns</b>"), this);
    _main_layout->addWidget(_col_section_label);

    _column_list = new QListWidget(this);
    _column_list->setAlternatingRowColors(true);
    _column_list->setMaximumHeight(200);
    _main_layout->addWidget(_column_list);

    _col_button_layout = new QHBoxLayout();
    _col_button_layout->setSpacing(4);

    _add_col_btn = new QPushButton(QStringLiteral("Add Column"), this);
    _apply_design_preset_btn = new QPushButton(QStringLiteral("Apply Table Preset..."), this);
    _add_preset_btn = new QPushButton(QStringLiteral("Add Preset..."), this);
    _edit_col_btn = new QPushButton(QStringLiteral("Edit"), this);
    _remove_col_btn = new QPushButton(QStringLiteral("Remove"), this);

    _col_button_layout->addWidget(_add_col_btn);
    _col_button_layout->addWidget(_apply_design_preset_btn);
    _col_button_layout->addWidget(_add_preset_btn);
    _col_button_layout->addWidget(_edit_col_btn);
    _col_button_layout->addWidget(_remove_col_btn);
    _col_button_layout->addStretch();
    _main_layout->addLayout(_col_button_layout);

    _action_layout = new QHBoxLayout();
    _action_layout->setSpacing(4);

    _build_btn = new QPushButton(QStringLiteral("Build Tensor"), this);
    _build_btn->setStyleSheet(QStringLiteral("font-weight: bold;"));
    _save_json_btn = new QPushButton(QStringLiteral("Save Config"), this);
    _load_json_btn = new QPushButton(QStringLiteral("Load Config"), this);

    _action_layout->addWidget(_build_btn);
    _action_layout->addWidget(_save_json_btn);
    _action_layout->addWidget(_load_json_btn);
    _main_layout->addLayout(_action_layout);

    _status_label = new QLabel(this);
    _status_label->setStyleSheet(QStringLiteral("color: gray; font-size: 11px;"));
    _status_label->setWordWrap(true);
    _main_layout->addWidget(_status_label);

    _main_layout->addStretch();

    _updateRowTypeDescription(_row_type_combo->currentIndex());
    _populateRowSourceKeys();
}

void TensorDesigner::_connectSignals() {
    connect(_row_type_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &TensorDesigner::_onRowSourceTypeChanged);
    connect(_row_source_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &TensorDesigner::_onRowSourceKeyChanged);
    connect(_add_col_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onAddColumnClicked);
    connect(_apply_design_preset_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onApplyDesignPresetClicked);
    connect(_add_preset_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onAddPresetClicked);
    connect(_edit_col_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onEditColumnClicked);
    connect(_remove_col_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onRemoveColumnClicked);
    connect(_column_list, &QListWidget::itemDoubleClicked,
            this, &TensorDesigner::_onColumnDoubleClicked);
    connect(_build_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onBuildClicked);
    connect(_save_json_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onSaveJsonClicked);
    connect(_load_json_btn, &QPushButton::clicked,
            this, &TensorDesigner::_onLoadJsonClicked);
}

void TensorDesigner::_populateRowSourceKeys() {
    _row_source_combo->blockSignals(true);
    _row_source_combo->clear();

    if (_data_manager) {
        if (_row_source->kind == RowSourceKind::DataContainer) {
            for (auto const & key: _data_manager->getAllKeys()) {
                DM_DataType const dt = _data_manager->getType(key);
                if (!isValidRowDataContainerType(dt)) {
                    continue;
                }
                QString const display = QString::fromStdString(key) +
                                        QStringLiteral(" [") + toQString(dataTypeDisplayName(dt)) +
                                        QStringLiteral("]");
                _row_source_combo->addItem(display, QString::fromStdString(key));
            }
        } else if (_row_source->kind == RowSourceKind::TimeFrame) {
            for (auto const & key: _data_manager->getTimeFrameKeys()) {
                QString const key_qstr = QString::fromStdString(key.str());
                _row_source_combo->addItem(key_qstr, key_qstr);
            }
        } else if (_row_source->kind == RowSourceKind::EntityGroup) {
            if (auto const * groups = _data_manager->getEntityGroupManager(); groups != nullptr) {
                for (auto const & desc: groups->getAllGroupDescriptors()) {
                    QString const display =
                            QStringLiteral("%1 (#%2, %3 members)")
                                    .arg(QString::fromStdString(desc.name))
                                    .arg(desc.id.id)
                                    .arg(static_cast<qulonglong>(desc.entity_count));
                    _row_source_combo->addItem(display, static_cast<qulonglong>(desc.id.id));
                }
            }
        }
    }

    _row_source_combo->blockSignals(false);
    _row_source_combo->setVisible(_row_source->kind != RowSourceKind::None);

    if (_row_source_combo->count() > 0) {
        _onRowSourceKeyChanged(0);
    } else {
        _row_info_label->setText(
                _row_source->kind == RowSourceKind::None
                        ? QStringLiteral("No row source selected")
                        : QStringLiteral("No compatible source found in workspace"));
    }
}

void TensorDesigner::_selectCurrentRowSourceItem() {
    for (int i = 0; i < _row_source_combo->count(); ++i) {
        QVariant const item = _row_source_combo->itemData(i);
        bool matches = false;
        if (_row_source->kind == RowSourceKind::DataContainer) {
            matches = (item.toString().toStdString() == _row_source->data_key);
        } else if (_row_source->kind == RowSourceKind::TimeFrame) {
            matches = (item.toString().toStdString() == _row_source->time_key);
        } else if (_row_source->kind == RowSourceKind::EntityGroup) {
            matches = (item.toULongLong() == _row_source->group_id);
        }
        if (matches) {
            _row_source_combo->blockSignals(true);
            _row_source_combo->setCurrentIndex(i);
            _row_source_combo->blockSignals(false);
            _onRowSourceKeyChanged(i);
            return;
        }
    }
}

void TensorDesigner::_refreshColumnList() {
    _column_list->clear();
    for (auto const & col: _columns) {
        _column_list->addItem(describeColumnSpec(col, _data_manager.get()));
    }
}

void TensorDesigner::_buildTensor() {
    if (_columns.empty()) {
        _updateStatus(QStringLiteral("No columns configured. Add at least one column."));
        return;
    }
    if (_row_source->kind == RowSourceKind::None || !_data_manager) {
        _updateStatus(QStringLiteral("Please select a row source."));
        return;
    }
    if (_tensor_key.empty()) {
        _tensor_key = "designed_tensor_" +
                      std::to_string(
                              std::chrono::steady_clock::now().time_since_epoch().count());
    }

    _pinInspectorForDialog();

    DesignSpec spec;
    spec.tensor_key = _tensor_key;
    spec.row_source = *_row_source;
    spec.columns = _columns;

    auto plan = CompiledTensorDesignPlan::compile(*_data_manager, spec);
    if (!plan.has_value()) {
        _unpinInspectorAfterDialog();
        _updateStatus(QStringLiteral("Compile failed: %1")
                              .arg(QString::fromStdString(plan.error().message)));
        return;
    }

    auto prev_tensor = _data_manager->getData<TensorData>(_tensor_key);
    auto built = prev_tensor ? plan->rebuildLazy(*_data_manager, *prev_tensor)
                             : plan->buildLazy(*_data_manager);
    if (!built.has_value()) {
        _unpinInspectorAfterDialog();
        _updateStatus(QStringLiteral("Build failed: %1")
                              .arg(QString::fromStdString(built.error().message)));
        return;
    }

    auto const output_time_key =
            Neuralyzer::TensorDesign::resolveOutputTimeKey(*_data_manager, spec);
    if (!output_time_key.has_value()) {
        _unpinInspectorAfterDialog();
        _updateStatus(QStringLiteral(
                "Build succeeded but registration failed: no valid output TimeKey."));
        return;
    }

    spec.output_time_key = output_time_key->str();

    std::size_t const num_rows = built->numRows();
    std::size_t const column_count = built->numColumns();
    std::string const tensor_key = _tensor_key;
    auto tensor_ptr = std::make_shared<TensorData>(std::move(*built));
    auto dm = _data_manager;
    TimeKey const & time_key = *output_time_key;

    QPointer<TensorDesigner> const guard(this);
    QTimer::singleShot(
            0,
            this,
            [guard, dm, spec, tensor_key, tensor_ptr, time_key, num_rows, column_count]() {
                if (!guard || !dm) {
                    return;
                }

                static_cast<void>(Neuralyzer::TensorDesign::registerDesignedTensor(
                        *dm, tensor_ptr, spec, time_key));

                auto const registered = dm->getData<TensorData>(tensor_key);
                if (!registered || dm->getTimeKey(tensor_key).empty()) {
                    guard->_unpinInspectorAfterDialog();
                    guard->_updateStatus(
                            QStringLiteral("Build succeeded but registration failed for '%1'.")
                                    .arg(QString::fromStdString(tensor_key)));
                    return;
                }

                guard->_updateStatus(
                        QStringLiteral("Tensor built: %1 rows × %2 columns → '%3'")
                                .arg(static_cast<int>(num_rows))
                                .arg(static_cast<int>(column_count))
                                .arg(QString::fromStdString(tensor_key)));

                emit guard->tensorCreated(QString::fromStdString(tensor_key));
                guard->_unpinInspectorAfterDialog();
            });
}

void TensorDesigner::_updateStatus(QString const & message) {
    _status_label->setText(message);
}

void TensorDesigner::_onDialogAcceptedAdd() {
    if (!_active_dialog) {
        return;
    }
    ColumnSpec col = _active_dialog->getColumnSpec();
    if (col.name.empty()) {
        col.name = "column_" + std::to_string(_columns.size());
    }
    _columns.push_back(std::move(col));
    _refreshColumnList();
    _updateStatus(QStringLiteral("Column added: %1 columns total")
                          .arg(static_cast<int>(_columns.size())));
}

void TensorDesigner::_onDialogAcceptedEdit(int const row) {
    if (!_active_dialog || row < 0 || std::cmp_greater_equal(row, _columns.size())) {
        return;
    }
    ColumnSpec col = _active_dialog->getColumnSpec();
    if (col.name.empty()) {
        col.name = _columns[static_cast<std::size_t>(row)].name;
    }
    _columns[static_cast<std::size_t>(row)] = std::move(col);
    _refreshColumnList();
}

void TensorDesigner::_pinInspectorForDialog() {
    if (_inspector_state) {
        _was_pinned_before_dialog = _inspector_state->isPinned();
        if (!_was_pinned_before_dialog) {
            _inspector_state->setPinned(true);
        }
    }
}

void TensorDesigner::_unpinInspectorAfterDialog() {
    if (_inspector_state && !_was_pinned_before_dialog) {
        _inspector_state->setPinned(false);
    }
}

/**
 * @file GenericDataSaver_Widget.cpp
 * @brief Implementation of the schema-driven GenericDataSaver_Widget.
 */
#include "GenericDataSaver_Widget.hpp"

#include "AutoParamWidget/AutoParamWidget.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/IO/SaveData.hpp"
#include "Commands/IO/SavePathResolver.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager/DataManager.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "StateManagement/AppFileDialog.hpp"

#include <rfl/json.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <filesystem>
#include <utility>

namespace {

std::string defaultStemForType(DM_DataType type) {
    switch (type) {
        case DM_DataType::Analog:
            return "analog_output";
        case DM_DataType::DigitalEvent:
            return "events_output";
        case DM_DataType::DigitalInterval:
            return "intervals_output";
        case DM_DataType::Line:
            return "lines_output";
        case DM_DataType::Mask:
            return "masks_output";
        case DM_DataType::Points:
            return "points_output";
        case DM_DataType::Tensor:
            return "tensor_output";
        default:
            return "data_output";
    }
}

std::string defaultExtensionForFormat(std::string const & format) {
    if (format == "csv") {
        return ".csv";
    }
    if (format == "capnp" || format == "capnproto") {
        return ".capnp";
    }
    if (format == "hdf5" || format == "h5") {
        return ".h5";
    }
    if (format == "numpy" || format == "npy") {
        return ".npy";
    }
    if (format == "parquet") {
        return ".parquet";
    }
    return ".dat";
}

}// namespace

GenericDataSaver_Widget::GenericDataSaver_Widget(DM_DataType dm_data_type,
                                                 std::shared_ptr<DataManager> data_manager,
                                                 commands::CommandDispatcher * dispatcher,
                                                 QWidget * parent)
    : QWidget(parent),
      _dm_data_type(dm_data_type),
      _data_manager(std::move(data_manager)),
      _command_dispatcher(dispatcher) {
    _buildUi();
    refreshFormats();
}

void GenericDataSaver_Widget::_buildUi() {
    auto * root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(0, 0, 0, 0);
    root_layout->setSpacing(6);

    // === Header Form ===
    _header_form = new QFormLayout();
    _header_form->setContentsMargins(0, 0, 0, 0);
    _header_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    _format_combo = new QComboBox(this);
    _format_combo->setObjectName(QStringLiteral("export_type_combo"));
    _format_combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    _format_combo->setMinimumContentsLength(14);
    _format_combo->setToolTip(tr("Export format registered in LoaderRegistry"));
    _header_form->addRow(tr("Format:"), _format_combo);

    _path_label = new QLabel(tr("Path:"), this);
    auto * path_row = new QWidget(this);
    auto * path_layout = new QHBoxLayout(path_row);
    path_layout->setContentsMargins(0, 0, 0, 0);
    path_layout->setSpacing(4);

    _path_edit = new QLineEdit(path_row);
    _path_edit->setObjectName(QStringLiteral("save_path_edit"));
    _path_edit->setPlaceholderText(tr("Output filename or full path..."));
    _browse_btn = new QPushButton(tr("Browse..."), path_row);
    _browse_btn->setObjectName(QStringLiteral("browse_save_path_button"));
    path_layout->addWidget(_path_edit, 1);
    path_layout->addWidget(_browse_btn, 0);
    _header_form->addRow(_path_label, path_row);

    root_layout->addLayout(_header_form);

    // === Backup / Overwrite Controls ===
    auto * flags_layout = new QHBoxLayout();
    flags_layout->setContentsMargins(0, 0, 0, 0);
    flags_layout->setSpacing(8);

    _overwrite_checkbox = new QCheckBox(tr("Overwrite existing"), this);
    _overwrite_checkbox->setObjectName(QStringLiteral("overwrite_existing_checkbox"));
    _overwrite_checkbox->setChecked(true);
    _overwrite_checkbox->setToolTip(tr("Allow overwriting an existing destination file"));
    flags_layout->addWidget(_overwrite_checkbox);

    _backup_checkbox = new QCheckBox(tr("Backup before overwrite"), this);
    _backup_checkbox->setObjectName(QStringLiteral("backup_existing_checkbox"));
    _backup_checkbox->setChecked(false);
    _backup_checkbox->setToolTip(
            tr("Create a .bak copy before overwriting (automatically enabled when saving back to source file)"));
    flags_layout->addWidget(_backup_checkbox);
    flags_layout->addStretch(1);

    root_layout->addLayout(flags_layout);

    // === Format Options (AutoParamWidget) ===
    _options_group = new QGroupBox(tr("Format Options"), this);
    auto * options_layout = new QVBoxLayout(_options_group);
    options_layout->setContentsMargins(6, 6, 6, 6);
    _param_widget = new AutoParamWidget(_options_group);
    options_layout->addWidget(_param_widget);
    root_layout->addWidget(_options_group);

    // === Action Footer ===
    _save_btn = new QPushButton(tr("Save Data"), this);
    _save_btn->setObjectName(QStringLiteral("save_action_button"));
    _save_btn->setToolTip(tr("Save active data using commands::SaveData"));
    root_layout->addWidget(_save_btn);

    _status_label = new QLabel(this);
    _status_label->setWordWrap(true);
    _status_label->setVisible(false);
    root_layout->addWidget(_status_label);

    connect(_format_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &GenericDataSaver_Widget::_onFormatComboChanged);
    connect(_browse_btn, &QPushButton::clicked,
            this, &GenericDataSaver_Widget::_onBrowseClicked);
    connect(_save_btn, &QPushButton::clicked,
            this, &GenericDataSaver_Widget::_onSaveClicked);
}

void GenericDataSaver_Widget::setActiveKey(std::string const & key) {
    _active_key = key;
    refreshDefaultPath();
    emit layoutChanged();
}

void GenericDataSaver_Widget::refreshFormats() {
    std::string previous_format;
    if (_active_saver_index >= 0 &&
        static_cast<std::size_t>(_active_saver_index) < _savers.size()) {
        previous_format = _savers[static_cast<std::size_t>(_active_saver_index)].format;
        _format_json_cache[previous_format] = _param_widget->toJson();
    }

    _savers = LoaderRegistry::getInstance().getSupportedSaveFormats(_dm_data_type);

    _format_combo->blockSignals(true);
    _format_combo->clear();
    for (auto const & info: _savers) {
        QString const label = info.description.empty()
                                      ? QString::fromStdString(info.format)
                                      : QString::fromStdString(info.description);
        _format_combo->addItem(label, QString::fromStdString(info.format));
        int const idx = _format_combo->count() - 1;
        _format_combo->setItemData(
                idx,
                QStringLiteral("Format ID: %1").arg(QString::fromStdString(info.format)),
                Qt::ToolTipRole);
    }
    _format_combo->blockSignals(false);

    _active_saver_index = -1;
    if (_savers.empty()) {
        _param_widget->clear();
        _options_group->setVisible(false);
        _save_btn->setEnabled(false);
        return;
    }

    _save_btn->setEnabled(true);

    int target_index = 0;
    if (!previous_format.empty()) {
        int const found = _format_combo->findData(QString::fromStdString(previous_format));
        if (found >= 0) {
            target_index = found;
        }
    }

    _format_combo->blockSignals(true);
    _format_combo->setCurrentIndex(target_index);
    _format_combo->blockSignals(false);
    _applySelectedFormat(target_index);
}

std::string sanitizeFilenameStem(std::string const & raw, DM_DataType fallback_type) {
    if (raw.empty()) {
        return defaultStemForType(fallback_type);
    }
    std::string sanitized = raw;
    for (char & c: sanitized) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') {
            c = '_';
        }
    }
    auto const start = sanitized.find_first_not_of(" \t\n\r\f\v.");
    auto const end = sanitized.find_last_not_of(" \t\n\r\f\v.");
    if (start == std::string::npos) {
        return defaultStemForType(fallback_type);
    }
    return sanitized.substr(start, end - start + 1);
}

std::string GenericDataSaver_Widget::_defaultFallbackName(SaverInfo const & info) const {
    std::string stem = sanitizeFilenameStem(_active_key, _dm_data_type);
    if (info.is_directory) {
        return stem;
    }
    return stem + defaultExtensionForFormat(info.format);
}

void GenericDataSaver_Widget::refreshDefaultPath() {
    if (_active_saver_index < 0 ||
        static_cast<std::size_t>(_active_saver_index) >= _savers.size()) {
        return;
    }

    auto const & info = _savers[static_cast<std::size_t>(_active_saver_index)];
    std::string const fallback = _defaultFallbackName(info);

    if (!_data_manager || _active_key.empty()) {
        _path_edit->setText(QString::fromStdString(fallback));
        _backup_checkbox->setChecked(false);
        return;
    }

    if (info.is_directory) {
        auto const res = commands::resolveDefaultMultiFileSaveDir(
                *_data_manager, _active_key, info.format, fallback);
        if (res.m_using_file_origin || !_data_manager->getOutputPath().empty()) {
            _path_edit->setText(QString::fromStdString(res.m_parent_dir));
        } else {
            _path_edit->setText(QString::fromStdString(fallback));
        }
        _backup_checkbox->setChecked(false);
        _path_edit->setToolTip(
                res.m_using_file_origin
                        ? tr("Resolved from original source directory")
                        : tr("Destination directory for exported files"));
    } else {
        auto const res = commands::resolveDefaultSavePath(
                *_data_manager, _active_key, info.format, fallback);
        if (res.m_using_file_origin || !_data_manager->getOutputPath().empty()) {
            _path_edit->setText(QString::fromStdString(res.m_path));
        } else {
            _path_edit->setText(QString::fromStdString(res.m_filename));
        }
        _backup_checkbox->setChecked(res.m_using_file_origin);
        _path_edit->setToolTip(
                res.m_using_file_origin
                        ? tr("Resolved from original source file (backup enabled by default)")
                        : tr("Destination file path (relative paths resolve against Data Manager output directory)"));
    }
}

bool GenericDataSaver_Widget::selectFormat(QString const & format_id) {
    int const idx = _format_combo->findData(format_id);
    if (idx < 0) {
        return false;
    }
    if (_format_combo->currentIndex() != idx) {
        _format_combo->setCurrentIndex(idx);
    } else if (_active_saver_index != idx) {
        _applySelectedFormat(idx);
    }
    return true;
}

QString GenericDataSaver_Widget::selectedFormat() const {
    if (_active_saver_index < 0 ||
        static_cast<std::size_t>(_active_saver_index) >= _savers.size()) {
        return {};
    }
    return QString::fromStdString(_savers[static_cast<std::size_t>(_active_saver_index)].format);
}

int GenericDataSaver_Widget::formatCount() const {
    return static_cast<int>(_savers.size());
}

void GenericDataSaver_Widget::setPath(QString const & path) {
    _path_edit->setText(path);
}

QString GenericDataSaver_Widget::path() const {
    return _path_edit->text().trimmed();
}

void GenericDataSaver_Widget::setBackupExisting(bool enabled) {
    _backup_checkbox->setChecked(enabled);
}

bool GenericDataSaver_Widget::backupExisting() const {
    return _backup_checkbox->isChecked();
}

void GenericDataSaver_Widget::setOverwriteExisting(bool enabled) {
    _overwrite_checkbox->setChecked(enabled);
}

bool GenericDataSaver_Widget::overwriteExisting() const {
    return _overwrite_checkbox->isChecked();
}

QString GenericDataSaver_Widget::statusText() const {
    return _status_label ? _status_label->text() : QString{};
}

void GenericDataSaver_Widget::_onFormatComboChanged(int index) {
    _applySelectedFormat(index);
}

void GenericDataSaver_Widget::_applySelectedFormat(int index) {
    if (_active_saver_index >= 0 &&
        static_cast<std::size_t>(_active_saver_index) < _savers.size()) {
        auto const & prev = _savers[static_cast<std::size_t>(_active_saver_index)];
        _format_json_cache[prev.format] = _param_widget->toJson();
    }

    if (index < 0 || static_cast<std::size_t>(index) >= _savers.size()) {
        _active_saver_index = -1;
        _param_widget->clear();
        _options_group->setVisible(false);
        return;
    }

    _active_saver_index = index;
    auto const & info = _savers[static_cast<std::size_t>(index)];

    if (info.is_directory) {
        _path_label->setText(tr("Directory:"));
        _path_edit->setPlaceholderText(tr("Select output directory..."));
        _backup_checkbox->setVisible(false);
    } else {
        _path_label->setText(tr("File:"));
        _path_edit->setPlaceholderText(tr("Output filename or full path..."));
        _backup_checkbox->setVisible(true);
    }

    if (info.schema.fields.empty()) {
        _param_widget->clear();
        _options_group->setVisible(false);
    } else {
        _options_group->setVisible(true);
        _param_widget->setSchema(info.schema);
        auto const cached = _format_json_cache.find(info.format);
        if (cached != _format_json_cache.end() && !cached->second.empty()) {
            _param_widget->fromJson(cached->second);
        }
    }

    refreshDefaultPath();
    emit layoutChanged();
}

void GenericDataSaver_Widget::_onBrowseClicked() {
    if (_active_saver_index < 0 ||
        static_cast<std::size_t>(_active_saver_index) >= _savers.size()) {
        return;
    }

    auto const & info = _savers[static_cast<std::size_t>(_active_saver_index)];
    QString const dialog_id = QStringLiteral("export_%1").arg(QString::fromStdString(info.format));

    QString fallback_dir;
    QString suggested_name;
    std::filesystem::path const current_path(path().toStdString());
    if (current_path.is_absolute()) {
        fallback_dir = QString::fromStdString(
                info.is_directory ? current_path.string() : current_path.parent_path().string());
        if (!info.is_directory) {
            suggested_name = QString::fromStdString(current_path.filename().string());
        }
    } else {
        if (_data_manager && !_data_manager->getOutputPath().empty()) {
            fallback_dir = QString::fromStdString(_data_manager->getOutputPath());
        }
        if (!info.is_directory) {
            suggested_name = current_path.empty()
                                     ? QString::fromStdString(_defaultFallbackName(info))
                                     : QString::fromStdString(current_path.filename().string());
        }
    }

    QString selected;
    if (info.is_directory) {
        selected = AppFileDialog::getExistingDirectory(
                this,
                dialog_id,
                tr("Select Export Directory"),
                fallback_dir);
    } else {
        QString const filter = info.file_filter.empty()
                                       ? tr("All Files (*)")
                                       : QString::fromStdString(info.file_filter);
        selected = AppFileDialog::getSaveFileName(
                this,
                dialog_id,
                tr("Save Data File"),
                filter,
                fallback_dir,
                suggested_name);
    }

    if (!selected.isEmpty()) {
        _path_edit->setText(selected);
    }
}

void GenericDataSaver_Widget::_onSaveClicked() {
    executeSave(/*show_error_dialog=*/true);
}

bool GenericDataSaver_Widget::executeSave(bool show_error_dialog) {
    auto reportError = [&](QString const & message) {
        _status_label->setText(message);
        _status_label->setVisible(true);
        emit layoutChanged();
        if (show_error_dialog) {
            QMessageBox::warning(this, tr("Save Error"), message);
        }
        return false;
    };

    if (!_data_manager) {
        return reportError(tr("No DataManager is connected."));
    }

    if (_active_key.empty()) {
        return reportError(tr("No active data item is selected to save."));
    }

    if (_active_saver_index < 0 ||
        static_cast<std::size_t>(_active_saver_index) >= _savers.size()) {
        return reportError(tr("No export format is selected."));
    }

    auto const & info = _savers[static_cast<std::size_t>(_active_saver_index)];
    std::string const raw_path = path().toStdString();
    if (raw_path.empty()) {
        return reportError(tr("Please enter or browse for a destination path."));
    }

    std::string final_path;
    std::string parent_dir;
    std::filesystem::path const fs_raw(raw_path);
    if (fs_raw.is_absolute()) {
        final_path = fs_raw.lexically_normal().string();
        parent_dir = info.is_directory ? final_path : fs_raw.parent_path().string();
    } else if (info.is_directory) {
        auto const res = commands::resolveDefaultMultiFileSaveDir(
                *_data_manager, _active_key, info.format, raw_path);
        if (!res.m_using_file_origin && _data_manager->getOutputPath().empty()) {
            return reportError(
                    tr("Please browse for a full output directory or set an output directory in Data Manager settings."));
        }
        final_path = res.m_parent_dir;
        parent_dir = res.m_parent_dir;
    } else {
        auto const res = commands::resolveDefaultSavePath(
                *_data_manager, _active_key, info.format, raw_path);
        if (!res.m_using_file_origin && _data_manager->getOutputPath().empty()) {
            return reportError(
                    tr("Please browse for a full destination path or set an output directory in Data Manager settings."));
        }
        final_path = res.m_path;
        parent_dir = res.m_parent_dir;
    }

    if (!info.is_directory && !_overwrite_checkbox->isChecked() &&
        std::filesystem::exists(final_path)) {
        return reportError(
                tr("File already exists and overwrite is disabled:\n%1")
                        .arg(QString::fromStdString(final_path)));
    }

    commands::SaveDataParams params;
    params.data_key = _active_key;
    params.format = info.format;
    params.path = final_path;
    params.backup_existing = (!info.is_directory) && _backup_checkbox->isChecked();

    if (!info.schema.fields.empty()) {
        auto const opts_json = _param_widget->toJson();
        auto parsed_opts = rfl::json::read<rfl::Generic>(opts_json);
        if (!parsed_opts) {
            return reportError(
                    tr("Failed to serialize format options: %1")
                            .arg(QString::fromStdString(parsed_opts.error().what())));
        }
        params.format_options = std::move(parsed_opts.value());
    }

    commands::register_core_commands();

    auto const params_json = rfl::json::write(params);
    commands::CommandResult result;
    if (_command_dispatcher != nullptr) {
        result = _command_dispatcher->dispatchSingle("SaveData", params_json);
    } else {
        commands::CommandContext ctx;
        ctx.data_manager = _data_manager;
        result = commands::executeSingleCommand("SaveData", params_json, ctx);
    }
    if (!result.success) {
        return reportError(
                tr("Failed to save '%1': %2")
                        .arg(QString::fromStdString(_active_key),
                             QString::fromStdString(result.error_message)));
    }

    _status_label->setText(tr("Saved '%1' to %2.")
                                   .arg(QString::fromStdString(_active_key),
                                        QString::fromStdString(final_path)));
    _status_label->setVisible(true);
    emit layoutChanged();

    emit saveCompleted(
            QString::fromStdString(final_path),
            QString::fromStdString(parent_dir),
            QString::fromStdString(info.format));
    return true;
}

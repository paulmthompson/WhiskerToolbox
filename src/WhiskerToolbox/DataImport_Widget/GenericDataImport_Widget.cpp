/**
 * @file GenericDataImport_Widget.cpp
 * @brief Implementation of the schema-driven GenericDataImport_Widget.
 */
#include "GenericDataImport_Widget.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AutoParamWidget/AutoParamWidget.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/DataObjects/ChangeImageSize.hpp"
#include "Commands/IO/LoadData.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "ImportPreview/IImportPreviewPanel.hpp"
#include "ImportPreview/ImportPreviewRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Scaling_Widget/Scaling_Widget.hpp"
#include "StateManagement/AppFileDialog.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <filesystem>
#include <utility>
#include <variant>

namespace {

QString defaultKeyForType(DM_DataType type) {
    switch (type) {
        case DM_DataType::Time:
            return QStringLiteral("time");
        case DM_DataType::Analog:
            return QStringLiteral("analog");
        case DM_DataType::DigitalEvent:
            return QStringLiteral("events");
        case DM_DataType::DigitalInterval:
            return QStringLiteral("intervals");
        case DM_DataType::Line:
            return QStringLiteral("lines");
        case DM_DataType::Mask:
            return QStringLiteral("masks");
        case DM_DataType::Points:
            return QStringLiteral("points");
        case DM_DataType::Tensor:
            return QStringLiteral("tensor");
        default:
            return QStringLiteral("data");
    }
}

constexpr int kPreviewDebounceMs = 200;

QString summarizeLoadedVariant(LoadedDataVariant const & loaded) {
    return std::visit(
            []<typename T>(std::shared_ptr<T> const & ptr) -> QString {
                if (!ptr) {
                    return QStringLiteral("empty result");
                }
                if constexpr (std::is_same_v<T, PointData>) {
                    return QStringLiteral("%1 point(s) across %2 frame(s)")
                            .arg(ptr->getTotalEntryCount())
                            .arg(ptr->getTimeCount());
                } else if constexpr (std::is_same_v<T, LineData>) {
                    return QStringLiteral("%1 line(s) across %2 frame(s)")
                            .arg(ptr->getTotalEntryCount())
                            .arg(ptr->getTimeCount());
                } else if constexpr (std::is_same_v<T, MaskData>) {
                    return QStringLiteral("%1 mask(s) across %2 frame(s)")
                            .arg(ptr->getTotalEntryCount())
                            .arg(ptr->getTimeCount());
                } else if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    return QStringLiteral("%1 sample(s)").arg(ptr->getNumSamples());
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    return QStringLiteral("%1 event(s)").arg(ptr->size());
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    return QStringLiteral("%1 interval(s)").arg(ptr->size());
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    auto const dims = ptr->shape();
                    QStringList dim_strs;
                    for (auto const d: dims) {
                        dim_strs.push_back(QString::number(d));
                    }
                    return QStringLiteral("tensor shape (%1)").arg(dim_strs.join(QStringLiteral(" x ")));
                } else if constexpr (std::is_same_v<T, TimeFrame>) {
                    return QStringLiteral("%1 timestamp(s)").arg(ptr->getTotalFrameCount());
                } else {
                    return QStringLiteral("1 object");
                }
            },
            loaded);
}

QString summarizeBatchResults(std::vector<LoadResult> const & results) {
    if (results.empty()) {
        return QStringLiteral("0 objects");
    }
    if (results.size() == 1) {
        return summarizeLoadedVariant(results[0].data);
    }

    int analog_channels = 0;
    std::size_t analog_samples = 0;
    bool has_tensor = false;
    for (auto const & item: results) {
        if (std::holds_alternative<std::shared_ptr<TensorData>>(item.data)) {
            has_tensor = true;
        } else if (auto const * a = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&item.data);
                   a != nullptr && *a) {
            ++analog_channels;
            analog_samples = (*a)->getNumSamples();
        }
    }

    if (analog_channels > 0) {
        return QStringLiteral("%1 channel(s) x %2 sample(s)%3")
                .arg(analog_channels)
                .arg(analog_samples)
                .arg(has_tensor ? QStringLiteral(" (tensor-backed)") : QString());
    }

    return QStringLiteral("%1 series/objects (%2)")
            .arg(results.size())
            .arg(summarizeLoadedVariant(results.front().data));
}

}// namespace

GenericDataImport_Widget::GenericDataImport_Widget(DM_DataType dm_data_type,
                                                   QString data_type_name,
                                                   std::shared_ptr<DataManager> data_manager,
                                                   commands::CommandRecorder * recorder,
                                                   QWidget * parent)
    : QWidget(parent),
      _dm_data_type(dm_data_type),
      _data_type_name(std::move(data_type_name)),
      _data_manager(std::move(data_manager)),
      _command_recorder(recorder) {
    _buildUi();
    refreshTimeKeys();
    refreshFormats();

    if (_data_manager && _dm_data_type != DM_DataType::Time) {
        _dm_observer_id = _data_manager->addObserver(
                [this]() { refreshTimeKeys(); },
                "GenericDataImport_Widget");
    }
}

GenericDataImport_Widget::~GenericDataImport_Widget() {
    if (_data_manager && _dm_observer_id >= 0) {
        _data_manager->removeObserver(_dm_observer_id);
        _dm_observer_id = -1;
    }
}

bool GenericDataImport_Widget::_isSpatialType(DM_DataType type) {
    return type == DM_DataType::Points ||
           type == DM_DataType::Line ||
           type == DM_DataType::Mask;
}

void GenericDataImport_Widget::_buildUi() {
    auto * root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(4, 4, 4, 4);
    root_layout->setSpacing(6);

    // === Shell Header ===
    _header_form = new QFormLayout();
    _header_form->setContentsMargins(0, 0, 0, 0);
    _header_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    _data_key_edit = new QLineEdit(this);
    _data_key_edit->setText(defaultKeyForType(_dm_data_type));
    _data_key_edit->setPlaceholderText(
            _dm_data_type == DM_DataType::Time
                    ? tr("TimeFrame key (e.g., master)")
                    : tr("Data key in DataManager"));
    _header_form->addRow(
            _dm_data_type == DM_DataType::Time ? tr("Time Key:") : tr("Data Key:"),
            _data_key_edit);

    _time_key_label = new QLabel(tr("Time Frame:"), this);
    _time_key_combo = new QComboBox(this);
    _time_key_combo->setToolTip(tr("TimeFrame clock to associate with the imported data"));
    _header_form->addRow(_time_key_label, _time_key_combo);
    if (_dm_data_type == DM_DataType::Time) {
        _header_form->setRowVisible(_time_key_combo, false);
    }

    _format_combo = new QComboBox(this);
    _format_combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    _format_combo->setMinimumContentsLength(16);
    _format_combo->setToolTip(tr("File format registered in LoaderRegistry"));
    _header_form->addRow(tr("Format:"), _format_combo);

    _path_label = new QLabel(tr("File:"), this);
    auto * path_row = new QWidget(this);
    auto * path_layout = new QHBoxLayout(path_row);
    path_layout->setContentsMargins(0, 0, 0, 0);
    path_layout->setSpacing(4);

    _path_edit = new QLineEdit(path_row);
    _path_edit->setPlaceholderText(tr("Select file..."));
    _browse_btn = new QPushButton(tr("Browse..."), path_row);
    path_layout->addWidget(_path_edit, 1);
    path_layout->addWidget(_browse_btn, 0);
    _header_form->addRow(_path_label, path_row);

    root_layout->addLayout(_header_form);

    // === Vertical Splitter: Options (top) + Live Preview (bottom) ===
    _body_splitter = new QSplitter(Qt::Vertical, this);

    auto * scroll_area = new QScrollArea(_body_splitter);
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);

    auto * scroll_content = new QWidget(scroll_area);
    auto * scroll_layout = new QVBoxLayout(scroll_content);
    scroll_layout->setContentsMargins(0, 0, 0, 0);
    scroll_layout->setSpacing(6);

    _options_group = new QGroupBox(tr("Format Options"), scroll_content);
    auto * options_layout = new QVBoxLayout(_options_group);
    options_layout->setContentsMargins(6, 6, 6, 6);
    _param_widget = new AutoParamWidget(_options_group);
    options_layout->addWidget(_param_widget);
    scroll_layout->addWidget(_options_group);

    // === Optional Spatial Footer ===
    if (_isSpatialType(_dm_data_type)) {
        _scaling_widget = new Scaling_Widget(scroll_content);
        scroll_layout->addWidget(_scaling_widget);
    }

    scroll_layout->addStretch(1);
    scroll_area->setWidget(scroll_content);
    _body_splitter->addWidget(scroll_area);

    _preview_group = new QGroupBox(tr("File Preview"), _body_splitter);
    auto * preview_layout = new QVBoxLayout(_preview_group);
    preview_layout->setContentsMargins(4, 4, 4, 4);
    _preview_stack = new QStackedWidget(_preview_group);
    preview_layout->addWidget(_preview_stack);
    _preview_group->setVisible(false);
    _body_splitter->addWidget(_preview_group);
    _body_splitter->setStretchFactor(0, 1);
    _body_splitter->setStretchFactor(1, 1);

    root_layout->addWidget(_body_splitter, 1);

    // === Action Footer ===
    auto * action_layout = new QHBoxLayout();
    action_layout->setContentsMargins(0, 0, 0, 0);
    action_layout->setSpacing(6);

    _test_btn = new QPushButton(tr("Test Parameters"), this);
    _test_btn->setToolTip(
            tr("Run a dry-run parse with the current options without modifying DataManager"));
    _load_btn = new QPushButton(tr("Load Data"), this);
    _load_btn->setToolTip(tr("Import data using the selected format and options"));

    action_layout->addWidget(_test_btn, 0);
    action_layout->addWidget(_load_btn, 1);
    root_layout->addLayout(action_layout);

    _status_label = new QLabel(this);
    _status_label->setWordWrap(true);
    _status_label->setVisible(false);
    root_layout->addWidget(_status_label);

    _preview_timer = new QTimer(this);
    _preview_timer->setSingleShot(true);
    _preview_timer->setInterval(kPreviewDebounceMs);

    connect(_format_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &GenericDataImport_Widget::_onFormatComboChanged);
    connect(_browse_btn, &QPushButton::clicked,
            this, &GenericDataImport_Widget::_onBrowseClicked);
    connect(_test_btn, &QPushButton::clicked,
            this, &GenericDataImport_Widget::_onTestClicked);
    connect(_load_btn, &QPushButton::clicked,
            this, &GenericDataImport_Widget::_onLoadClicked);
    connect(_path_edit, &QLineEdit::textChanged,
            this, &GenericDataImport_Widget::_schedulePreviewUpdate);
    connect(_param_widget, &AutoParamWidget::parametersChanged,
            this, &GenericDataImport_Widget::_schedulePreviewUpdate);
    connect(_preview_timer, &QTimer::timeout,
            this, &GenericDataImport_Widget::_refreshPreview);
}

void GenericDataImport_Widget::refreshFormats() {
    std::string previous_format;
    if (_active_loader_index >= 0 &&
        static_cast<std::size_t>(_active_loader_index) < _loaders.size()) {
        previous_format = _loaders[static_cast<std::size_t>(_active_loader_index)].format;
        _format_json_cache[previous_format] = _param_widget->toJson();
    }

    _loaders = LoaderRegistry::getInstance().getSupportedLoadFormats(_dm_data_type);

    _format_combo->blockSignals(true);
    _format_combo->clear();
    for (auto const & info: _loaders) {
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

    _active_loader_index = -1;
    if (_loaders.empty()) {
        _param_widget->clear();
        _options_group->setVisible(false);
        _test_btn->setEnabled(false);
        _load_btn->setEnabled(false);
        _refreshPreview();
        return;
    }

    _test_btn->setEnabled(true);
    _load_btn->setEnabled(true);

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

void GenericDataImport_Widget::refreshTimeKeys() {
    if (_dm_data_type == DM_DataType::Time || !_time_key_combo) {
        return;
    }

    QString const previous = _time_key_combo->currentText();

    _time_key_combo->blockSignals(true);
    _time_key_combo->clear();
    if (_data_manager) {
        auto const keys = _data_manager->getTimeFrameKeys();
        for (auto const & key: keys) {
            _time_key_combo->addItem(QString::fromStdString(key.str()));
        }
    }
    if (_time_key_combo->count() == 0) {
        _time_key_combo->addItem(QStringLiteral("time"));
    }

    if (!previous.isEmpty()) {
        int const idx = _time_key_combo->findText(previous);
        if (idx >= 0) {
            _time_key_combo->setCurrentIndex(idx);
        }
    } else {
        int const default_idx = _time_key_combo->findText(QStringLiteral("time"));
        if (default_idx >= 0) {
            _time_key_combo->setCurrentIndex(default_idx);
        }
    }
    _time_key_combo->blockSignals(false);
}

void GenericDataImport_Widget::setDataKey(QString const & key) {
    _data_key_edit->setText(key);
}

QString GenericDataImport_Widget::dataKey() const {
    return _data_key_edit->text().trimmed();
}

void GenericDataImport_Widget::setFilePath(QString const & path) {
    _path_edit->setText(path);
}

QString GenericDataImport_Widget::filePath() const {
    return _path_edit->text().trimmed();
}

bool GenericDataImport_Widget::selectFormat(QString const & format_id) {
    int const idx = _format_combo->findData(format_id);
    if (idx < 0) {
        return false;
    }
    if (_format_combo->currentIndex() != idx) {
        _format_combo->setCurrentIndex(idx);
    } else if (_active_loader_index != idx) {
        _applySelectedFormat(idx);
    }
    return true;
}

QString GenericDataImport_Widget::selectedFormat() const {
    if (_active_loader_index < 0 ||
        static_cast<std::size_t>(_active_loader_index) >= _loaders.size()) {
        return {};
    }
    return QString::fromStdString(_loaders[static_cast<std::size_t>(_active_loader_index)].format);
}

int GenericDataImport_Widget::formatCount() const {
    return static_cast<int>(_loaders.size());
}

bool GenericDataImport_Widget::setTimeKey(QString const & time_key) {
    if (_dm_data_type == DM_DataType::Time || !_time_key_combo) {
        return false;
    }
    int const idx = _time_key_combo->findText(time_key);
    if (idx < 0) {
        return false;
    }
    _time_key_combo->setCurrentIndex(idx);
    return true;
}

QString GenericDataImport_Widget::selectedTimeKey() const {
    if (_dm_data_type == DM_DataType::Time || !_time_key_combo) {
        return {};
    }
    return _time_key_combo->currentText();
}

bool GenericDataImport_Widget::isTimeKeySelectorVisible() const {
    if (!_time_key_combo || !_header_form) {
        return false;
    }
    return !_time_key_combo->isHidden();
}

QString GenericDataImport_Widget::statusText() const {
    return _status_label ? _status_label->text() : QString{};
}

ImportPreview::IImportPreviewPanel * GenericDataImport_Widget::activePreviewPanel() const {
    return _active_preview_panel;
}

bool GenericDataImport_Widget::isPreviewVisible() const {
    return _preview_group != nullptr && !_preview_group->isHidden();
}

void GenericDataImport_Widget::refreshPreviewNow() {
    if (_preview_timer != nullptr) {
        _preview_timer->stop();
    }
    _refreshPreview();
}

void GenericDataImport_Widget::_onFormatComboChanged(int index) {
    _applySelectedFormat(index);
}

void GenericDataImport_Widget::_applySelectedFormat(int index) {
    // Save current AutoParamWidget values before switching format
    if (_active_loader_index >= 0 &&
        static_cast<std::size_t>(_active_loader_index) < _loaders.size()) {
        auto const & prev = _loaders[static_cast<std::size_t>(_active_loader_index)];
        _format_json_cache[prev.format] = _param_widget->toJson();
    }

    if (index < 0 || static_cast<std::size_t>(index) >= _loaders.size()) {
        _active_loader_index = -1;
        _param_widget->clear();
        _options_group->setVisible(false);
        _refreshPreview();
        return;
    }

    _active_loader_index = index;
    auto const & info = _loaders[static_cast<std::size_t>(index)];

    if (info.is_directory) {
        _path_label->setText(tr("Directory:"));
        _path_edit->setPlaceholderText(tr("Select directory..."));
    } else {
        _path_label->setText(tr("File:"));
        _path_edit->setPlaceholderText(tr("Select file..."));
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

    _refreshPreview();
}

void GenericDataImport_Widget::_onBrowseClicked() {
    if (_active_loader_index < 0 ||
        static_cast<std::size_t>(_active_loader_index) >= _loaders.size()) {
        return;
    }

    auto const & info = _loaders[static_cast<std::size_t>(_active_loader_index)];
    QString const dialog_id = QStringLiteral("import_%1").arg(QString::fromStdString(info.format));
    QString selected;

    if (info.is_directory) {
        selected = AppFileDialog::getExistingDirectory(
                this,
                dialog_id,
                tr("Select Directory for %1").arg(_data_type_name));
    } else {
        QString const filter = info.file_filter.empty()
                                       ? tr("All Files (*)")
                                       : QString::fromStdString(info.file_filter);
        selected = AppFileDialog::getOpenFileName(
                this,
                dialog_id,
                tr("Select File for %1").arg(_data_type_name),
                filter);
    }

    if (selected.isEmpty()) {
        return;
    }

    _path_edit->setText(selected);

    // Auto-populate key from filename stem if user kept the default placeholder
    QString const current_key = _data_key_edit->text().trimmed();
    if (current_key.isEmpty() || current_key == defaultKeyForType(_dm_data_type)) {
        std::filesystem::path const p(selected.toStdString());
        auto const stem = p.stem().string();
        if (!stem.empty()) {
            _data_key_edit->setText(QString::fromStdString(stem));
        }
    }
}

void GenericDataImport_Widget::_onTestClicked() {
    testParameters();
}

void GenericDataImport_Widget::_onLoadClicked() {
    executeImport(/*show_error_dialog=*/true);
}

void GenericDataImport_Widget::_schedulePreviewUpdate() {
    if (_applying_suggestion) {
        return;
    }
    if (_preview_timer != nullptr) {
        _preview_timer->start();
    }
}

void GenericDataImport_Widget::_refreshPreview() {
    if (_active_loader_index < 0 ||
        static_cast<std::size_t>(_active_loader_index) >= _loaders.size()) {
        if (_active_preview_panel != nullptr) {
            _active_preview_panel->clearPreview();
        }
        _active_preview_panel = nullptr;
        _preview_group->setVisible(false);
        return;
    }

    auto const & info = _loaders[static_cast<std::size_t>(_active_loader_index)];
    auto const & preview_registry = ImportPreview::ImportPreviewRegistry::instance();
    auto const panel_id = preview_registry.panelIdFor(info.format);

    if (!panel_id.has_value()) {
        if (_active_preview_panel != nullptr) {
            _active_preview_panel->clearPreview();
        }
        _active_preview_panel = nullptr;
        _preview_group->setVisible(false);
        return;
    }

    // Retrieve or lazily construct cached preview panel for this logical panel_id
    auto it = _preview_panels.find(*panel_id);
    if (it == _preview_panels.end()) {
        auto * created = preview_registry.createPreviewFor(info.format, _preview_stack);
        if (created == nullptr) {
            _active_preview_panel = nullptr;
            _preview_group->setVisible(false);
            return;
        }
        _preview_stack->addWidget(created);
        connect(created, &ImportPreview::IImportPreviewPanel::suggestedParametersChanged,
                this, &GenericDataImport_Widget::_applyPreviewSuggestion);
        it = _preview_panels.emplace(*panel_id, created).first;
    }

    _active_preview_panel = it->second;
    _preview_stack->setCurrentWidget(_active_preview_panel);

    QString const path = filePath();
    if (path.isEmpty()) {
        _active_preview_panel->clearPreview();
        _preview_group->setVisible(false);
        return;
    }

    nlohmann::json opts = nlohmann::json::object();
    if (!info.schema.fields.empty()) {
        auto parsed = nlohmann::json::parse(_param_widget->toJson(), nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            opts = std::move(parsed);
        }
    }

    _preview_group->setVisible(true);
    _active_preview_panel->updatePreview(path.toStdString(), _dm_data_type, info.format, opts);
}

void GenericDataImport_Widget::_applyPreviewSuggestion(nlohmann::json const & patch) {
    if (_applying_suggestion || !patch.is_object() || patch.empty() || _param_widget == nullptr) {
        return;
    }
    if (_active_loader_index < 0 ||
        static_cast<std::size_t>(_active_loader_index) >= _loaders.size()) {
        return;
    }
    if (_loaders[static_cast<std::size_t>(_active_loader_index)].schema.fields.empty()) {
        return;
    }

    auto current = nlohmann::json::parse(_param_widget->toJson(), nullptr, false);
    if (current.is_discarded() || !current.is_object()) {
        current = nlohmann::json::object();
    }
    current.merge_patch(patch);

    _applying_suggestion = true;
    _param_widget->fromJson(current.dump());
    _applying_suggestion = false;

    refreshPreviewNow();
}

bool GenericDataImport_Widget::testParameters() {
    auto reportTestError = [&](QString const & message) {
        _status_label->setText(QStringLiteral("\u2717 ") + message);
        _status_label->setVisible(true);
        return false;
    };

    if (_active_loader_index < 0 ||
        static_cast<std::size_t>(_active_loader_index) >= _loaders.size()) {
        return reportTestError(tr("No loader format is selected."));
    }

    QString const path = filePath();
    if (path.isEmpty()) {
        return reportTestError(tr("Please select an input file or directory."));
    }

    std::string const filepath_str = path.toStdString();
    std::error_code ec;
    if (!std::filesystem::exists(filepath_str, ec)) {
        return reportTestError(tr("Path does not exist: %1").arg(path));
    }

    auto const & info = _loaders[static_cast<std::size_t>(_active_loader_index)];

    nlohmann::json config = nlohmann::json::object();
    if (!info.schema.fields.empty()) {
        config = nlohmann::json::parse(_param_widget->toJson(), nullptr, false);
        if (config.is_discarded() || !config.is_object()) {
            return reportTestError(tr("Failed to parse format options as JSON."));
        }
    }
    if (!config.contains("format")) {
        config["format"] = info.format;
    }

    auto & registry = LoaderRegistry::getInstance();

    if (_dm_data_type != DM_DataType::Time &&
        registry.isBatchLoadingSupported(info.format, _dm_data_type)) {
        auto const batch = registry.tryLoadBatch(info.format, _dm_data_type, filepath_str, config);
        if (!batch.success) {
            return reportTestError(QString::fromStdString(batch.error_message));
        }
        if (batch.results.empty()) {
            return reportTestError(tr("Loader returned 0 objects."));
        }
        _status_label->setText(
                QStringLiteral("\u2713 Test OK: %1").arg(summarizeBatchResults(batch.results)));
        _status_label->setVisible(true);
        return true;
    }

    auto const result = registry.tryLoad(info.format, _dm_data_type, filepath_str, config);
    if (!result.success) {
        return reportTestError(QString::fromStdString(result.error_message));
    }

    _status_label->setText(
            QStringLiteral("\u2713 Test OK: %1").arg(summarizeLoadedVariant(result.data)));
    _status_label->setVisible(true);
    return true;
}

bool GenericDataImport_Widget::executeImport(bool show_error_dialog) {
    auto reportError = [&](QString const & message) {
        _status_label->setText(message);
        _status_label->setVisible(true);
        if (show_error_dialog) {
            QMessageBox::warning(this, tr("Import Error"), message);
        }
        return false;
    };

    if (!_data_manager) {
        return reportError(tr("No DataManager is connected."));
    }

    if (_active_loader_index < 0 ||
        static_cast<std::size_t>(_active_loader_index) >= _loaders.size()) {
        return reportError(tr("No loader format is selected."));
    }

    QString const key = dataKey();
    if (key.isEmpty()) {
        return reportError(tr("Data key cannot be empty."));
    }

    QString const path = filePath();
    if (path.isEmpty()) {
        return reportError(tr("Please select an input file or directory."));
    }

    auto const & info = _loaders[static_cast<std::size_t>(_active_loader_index)];

    commands::LoadDataParams load_params;
    load_params.data_key = key.toStdString();
    load_params.data_type = _data_type_name.toStdString();
    load_params.filepath = path.toStdString();
    load_params.format = info.format;

    if (_dm_data_type != DM_DataType::Time) {
        QString const tk = selectedTimeKey();
        if (!tk.isEmpty()) {
            load_params.time_key = tk.toStdString();
        }
    }

    if (!info.schema.fields.empty()) {
        auto const opts_json = _param_widget->toJson();
        auto parsed_opts = rfl::json::read<rfl::Generic>(opts_json);
        if (!parsed_opts) {
            return reportError(
                    tr("Failed to serialize format options: %1")
                            .arg(QString::fromStdString(parsed_opts.error().what())));
        }
        load_params.format_options = std::move(parsed_opts.value());
    }

    commands::register_core_commands();

    commands::CommandContext ctx;
    ctx.data_manager = _data_manager;
    ctx.recorder = _command_recorder;

    auto const load_result = commands::executeSingleCommand(
            "LoadData", rfl::json::write(load_params), ctx);

    if (!load_result.success) {
        return reportError(
                tr("Failed to load '%1': %2")
                        .arg(key, QString::fromStdString(load_result.error_message)));
    }

    // Optional spatial scaling via composable ChangeImageSize command
    if (_scaling_widget && _scaling_widget->isScalingEnabled()) {
        ImageSize const scaled = _scaling_widget->getScaledImageSize();
        ImageSize const orig = _scaling_widget->getOriginalImageSize();
        if (scaled.width > 0 && scaled.height > 0) {
            auto const keys_to_scale =
                    load_result.affected_keys.empty()
                            ? std::vector<std::string>{load_params.data_key}
                            : load_result.affected_keys;
            for (auto const & affected_key: keys_to_scale) {
                commands::ChangeImageSizeParams scale_params;
                scale_params.data_key = affected_key;
                scale_params.width = scaled.width;
                scale_params.height = scaled.height;
                if (orig.width > 0 && orig.height > 0) {
                    scale_params.original_width = orig.width;
                    scale_params.original_height = orig.height;
                }

                auto const scale_result = commands::executeSingleCommand(
                        "ChangeImageSize", rfl::json::write(scale_params), ctx);
                if (!scale_result.success) {
                    return reportError(
                            tr("Loaded '%1', but image scaling failed: %2")
                                    .arg(QString::fromStdString(affected_key),
                                         QString::fromStdString(scale_result.error_message)));
                }
            }
        }
    }

    if (load_result.affected_keys.size() > 1) {
        _status_label->setText(
                tr("Loaded %1 items for '%2'.").arg(load_result.affected_keys.size()).arg(key));
    } else {
        _status_label->setText(tr("Loaded '%1' successfully.").arg(key));
    }
    _status_label->setVisible(true);

    emit importCompleted(key, _data_type_name);
    return true;
}

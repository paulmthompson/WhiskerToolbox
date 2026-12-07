/**
 * @file ExportLoadConfigDialog.cpp
 * @brief Implementation of ExportLoadConfigDialog for saving portable session load JSON files.
 */

#include "ExportLoadConfigDialog.hpp"

#include "Commands/Core/CommandRecorder.hpp"
#include "StateManagement/AppFileDialog.hpp"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <filesystem>
#include <utility>

namespace {

constexpr int kColKey = 0;
constexpr int kColType = 1;
constexpr int kColFormat = 2;
constexpr int kColClock = 3;
constexpr int kColSource = 4;
constexpr int kColumnCount = 5;

QString shortSourceLabel(commands::LoadConfigItem const & item) {
    if (item.filepath.empty()) {
        return item.format == "upsample" ? QStringLiteral("(derived clock)") : QStringLiteral("—");
    }
    std::filesystem::path const p(item.filepath);
    auto const fname = p.filename().string();
    return QString::fromStdString(fname.empty() ? item.filepath : fname);
}

}// namespace

ExportLoadConfigDialog::ExportLoadConfigDialog(
        commands::CommandRecorder const * recorder,
        DataManager * data_manager,
        QWidget * parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Export Load Configuration"));
    setMinimumSize(540, 460);
    resize(700, 580);

    if (recorder != nullptr) {
        _items = commands::extractLoadConfigItems(*recorder, data_manager);
    }

    _setupUi();
    _populateTable();

    // Default output path to <common_dir>/session_load.json when a common directory exists
    if (auto const common = commands::findCommonParentDir(_items)) {
        auto const default_file = (*common / "session_load.json").lexically_normal();
        _output_path_edit->setText(QString::fromStdString(default_file.generic_string()));
    }

    _onPathModeChanged(_path_mode_combo->currentIndex());
    _refreshPreview();
}

void ExportLoadConfigDialog::_setupUi() {
    auto * main_layout = new QVBoxLayout(this);
    main_layout->setSpacing(8);

    auto * intro_label = new QLabel(
            QStringLiteral("Select the loaded items to include in a reusable JSON load configuration. "
                           "You can replay this file later via File \u2192 Load Data \u2192 Load JSON Config "
                           "or headless DataManagerPipelineRunner."),
            this);
    intro_label->setWordWrap(true);
    main_layout->addWidget(intro_label);

    _empty_state_label = new QLabel(
            QStringLiteral("No datasets have been loaded via Data Import in this session yet. "
                           "Import files first, then return here to export a load configuration."),
            this);
    _empty_state_label->setWordWrap(true);
    _empty_state_label->setStyleSheet(QStringLiteral("QLabel { color: #888888; font-style: italic; }"));
    main_layout->addWidget(_empty_state_label);

    auto * splitter = new QSplitter(Qt::Vertical, this);

    // --- Top pane: Checklist ---
    auto * top_pane = new QWidget(splitter);
    auto * top_layout = new QVBoxLayout(top_pane);
    top_layout->setContentsMargins(0, 0, 0, 0);
    top_layout->setSpacing(4);

    auto * toolbar_layout = new QHBoxLayout();
    _select_all_button = new QPushButton(QStringLiteral("Select All"), top_pane);
    _select_none_button = new QPushButton(QStringLiteral("Select None"), top_pane);
    _summary_label = new QLabel(top_pane);
    toolbar_layout->addWidget(_select_all_button);
    toolbar_layout->addWidget(_select_none_button);
    toolbar_layout->addStretch();
    toolbar_layout->addWidget(_summary_label);
    top_layout->addLayout(toolbar_layout);

    _items_table = new QTableWidget(0, kColumnCount, top_pane);
    _items_table->setHorizontalHeaderLabels({
            QStringLiteral("Key"),
            QStringLiteral("Type"),
            QStringLiteral("Format"),
            QStringLiteral("Clock"),
            QStringLiteral("Source"),
    });
    _items_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _items_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    _items_table->setAlternatingRowColors(true);
    _items_table->verticalHeader()->setVisible(false);
    _items_table->horizontalHeader()->setStretchLastSection(true);
    _items_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    _items_table->setMinimumHeight(130);
    top_layout->addWidget(_items_table);

    splitter->addWidget(top_pane);

    // --- Bottom pane of splitter: Options + JSON Preview ---
    auto * bottom_pane = new QWidget(splitter);
    auto * bottom_layout = new QVBoxLayout(bottom_pane);
    bottom_layout->setContentsMargins(0, 0, 0, 0);
    bottom_layout->setSpacing(4);

    auto * options_widget = new QWidget(bottom_pane);
    auto * form = new QFormLayout(options_widget);
    form->setContentsMargins(0, 4, 0, 4);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    _sequence_name_edit = new QLineEdit(options_widget);
    _sequence_name_edit->setPlaceholderText(QStringLiteral("Optional configuration name (e.g. Session 01 Load)"));
    form->addRow(QStringLiteral("Name:"), _sequence_name_edit);

    _path_mode_combo = new QComboBox(options_widget);
    _path_mode_combo->addItem(
            QStringLiteral("Relative to saved JSON file"),
            static_cast<int>(commands::LoadConfigPathMode::RelativeToOutputFile));
    _path_mode_combo->addItem(
            QStringLiteral("Template variable (${session_dir})"),
            static_cast<int>(commands::LoadConfigPathMode::ParameterizeCommonRoot));
    _path_mode_combo->addItem(
            QStringLiteral("Absolute paths"),
            static_cast<int>(commands::LoadConfigPathMode::Absolute));
    form->addRow(QStringLiteral("Path Mode:"), _path_mode_combo);

    _variable_row_widget = new QWidget(options_widget);
    auto * var_layout = new QHBoxLayout(_variable_row_widget);
    var_layout->setContentsMargins(0, 0, 0, 0);
    var_layout->setSpacing(8);
    _root_var_edit = new QLineEdit(QStringLiteral("session_dir"), _variable_row_widget);
    _root_var_edit->setMaximumWidth(160);
    _detected_root_label = new QLabel(_variable_row_widget);
    _detected_root_label->setWordWrap(true);
    var_layout->addWidget(_root_var_edit);
    var_layout->addWidget(_detected_root_label, 1);

    _variable_row_label = new QLabel(QStringLiteral("Root Variable:"), options_widget);
    form->addRow(_variable_row_label, _variable_row_widget);

    auto * output_row = new QWidget(options_widget);
    auto * output_layout = new QHBoxLayout(output_row);
    output_layout->setContentsMargins(0, 0, 0, 0);
    output_layout->setSpacing(6);
    _output_path_edit = new QLineEdit(output_row);
    _output_path_edit->setPlaceholderText(QStringLiteral("Destination .json file path..."));
    _browse_button = new QPushButton(QStringLiteral("Browse..."), output_row);
    output_layout->addWidget(_output_path_edit, 1);
    output_layout->addWidget(_browse_button);
    form->addRow(QStringLiteral("Output File:"), output_row);

    bottom_layout->addWidget(options_widget);

    auto * preview_header = new QLabel(QStringLiteral("JSON Preview:"), bottom_pane);
    bottom_layout->addWidget(preview_header);

    _preview_edit = new QPlainTextEdit(bottom_pane);
    _preview_edit->setReadOnly(true);
    _preview_edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    _preview_edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    _preview_edit->setMinimumHeight(130);
    bottom_layout->addWidget(_preview_edit, 1);

    splitter->addWidget(bottom_pane);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 2);
    main_layout->addWidget(splitter, 1);

    // --- Footer buttons ---
    auto * button_layout = new QHBoxLayout();
    _copy_button = new QPushButton(QStringLiteral("Copy JSON"), this);
    _cancel_button = new QPushButton(QStringLiteral("Cancel"), this);
    _save_button = new QPushButton(QStringLiteral("Save JSON"), this);
    _save_button->setDefault(true);

    button_layout->addWidget(_copy_button);
    button_layout->addStretch();
    button_layout->addWidget(_cancel_button);
    button_layout->addWidget(_save_button);
    main_layout->addLayout(button_layout);

    // --- Signal connections ---
    connect(_items_table, &QTableWidget::itemChanged, this, &ExportLoadConfigDialog::_onTableItemChanged);
    connect(_select_all_button, &QPushButton::clicked, this, &ExportLoadConfigDialog::_onSelectAll);
    connect(_select_none_button, &QPushButton::clicked, this, &ExportLoadConfigDialog::_onSelectNone);
    connect(_path_mode_combo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &ExportLoadConfigDialog::_onPathModeChanged);
    connect(_sequence_name_edit, &QLineEdit::textChanged, this, &ExportLoadConfigDialog::_refreshPreview);
    connect(_root_var_edit, &QLineEdit::textChanged, this, &ExportLoadConfigDialog::_refreshPreview);
    connect(_output_path_edit, &QLineEdit::textChanged, this, &ExportLoadConfigDialog::_refreshPreview);
    connect(_browse_button, &QPushButton::clicked, this, &ExportLoadConfigDialog::_onBrowseOutputFile);
    connect(_copy_button, &QPushButton::clicked, this, &ExportLoadConfigDialog::_onCopyJson);
    connect(_save_button, &QPushButton::clicked, this, &ExportLoadConfigDialog::_onSaveClicked);
    connect(_cancel_button, &QPushButton::clicked, this, &QDialog::reject);
}

void ExportLoadConfigDialog::_populateTable() {
    _updating_table = true;
    _items_table->setRowCount(static_cast<int>(_items.size()));

    for (std::size_t i = 0; i < _items.size(); ++i) {
        auto const & item = _items[i];
        int const row = static_cast<int>(i);

        QString key_label = QString::fromStdString(item.data_key);
        if (item.is_batch) {
            key_label += QStringLiteral(" [batch]");
        }
        if (item.resize_command.has_value()) {
            key_label += QStringLiteral(" [scaled]");
        }

        auto * key_cell = new QTableWidgetItem(key_label);
        key_cell->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        key_cell->setCheckState(item.selected ? Qt::Checked : Qt::Unchecked);
        _items_table->setItem(row, kColKey, key_cell);

        auto * type_cell = new QTableWidgetItem(QString::fromStdString(item.data_type));
        _items_table->setItem(row, kColType, type_cell);

        auto * fmt_cell = new QTableWidgetItem(QString::fromStdString(item.format));
        _items_table->setItem(row, kColFormat, fmt_cell);

        QString clock_label = QStringLiteral("\u2014");
        if (item.format == "upsample" && item.time_key.has_value()) {
            clock_label = QStringLiteral("from %1").arg(QString::fromStdString(*item.time_key));
        } else if (item.data_type != "TimeFrame") {
            clock_label = QString::fromStdString(item.time_key.value_or("time"));
        }
        auto * clock_cell = new QTableWidgetItem(clock_label);
        _items_table->setItem(row, kColClock, clock_cell);

        auto * src_cell = new QTableWidgetItem(shortSourceLabel(item));
        if (!item.filepath.empty()) {
            src_cell->setToolTip(QString::fromStdString(item.filepath));
        }
        _items_table->setItem(row, kColSource, src_cell);
    }

    _updating_table = false;
    _empty_state_label->setVisible(_items.empty());
}

int ExportLoadConfigDialog::itemCount() const {
    return static_cast<int>(_items.size());
}

int ExportLoadConfigDialog::selectedItemCount() const {
    int count = 0;
    for (auto const & item: _items) {
        if (item.selected) {
            ++count;
        }
    }
    return count;
}

void ExportLoadConfigDialog::setItemSelected(int row, bool selected) {
    if (row < 0 || std::cmp_greater_equal(row, _items.size())) {
        return;
    }
    _items[static_cast<std::size_t>(row)].selected = selected;
    if (auto * cell = _items_table->item(row, kColKey)) {
        _updating_table = true;
        cell->setCheckState(selected ? Qt::Checked : Qt::Unchecked);
        _updating_table = false;
    }
    _refreshPreview();
}

void ExportLoadConfigDialog::setPathMode(commands::LoadConfigPathMode mode) {
    int const idx = _path_mode_combo->findData(static_cast<int>(mode));
    if (idx >= 0) {
        _path_mode_combo->setCurrentIndex(idx);
    }
}

void ExportLoadConfigDialog::setRootVariableName(QString const & name) {
    _root_var_edit->setText(name);
}

void ExportLoadConfigDialog::setSequenceName(QString const & name) {
    _sequence_name_edit->setText(name);
}

void ExportLoadConfigDialog::setOutputFilePath(QString const & path) {
    _output_path_edit->setText(path);
}

QString ExportLoadConfigDialog::outputFilePath() const {
    return _output_path_edit->text().trimmed();
}

QString ExportLoadConfigDialog::previewJson() const {
    return _preview_edit->toPlainText();
}

commands::LoadConfigPathMode ExportLoadConfigDialog::_currentPathMode() const {
    return static_cast<commands::LoadConfigPathMode>(_path_mode_combo->currentData().toInt());
}

commands::LoadConfigBuildOptions ExportLoadConfigDialog::_currentBuildOptions(
        QString const & effective_output_path) const {
    commands::LoadConfigBuildOptions opts;
    opts.path_mode = _currentPathMode();
    opts.sequence_name = _sequence_name_edit->text().trimmed().toStdString();
    opts.root_variable_name = _root_var_edit->text().trimmed().toStdString();
    if (opts.root_variable_name.empty()) {
        opts.root_variable_name = "session_dir";
    }

    if (opts.path_mode == commands::LoadConfigPathMode::RelativeToOutputFile &&
        !effective_output_path.trimmed().isEmpty()) {
        std::filesystem::path const out_path(effective_output_path.trimmed().toStdString());
        if (!out_path.parent_path().empty()) {
            opts.output_json_dir = out_path.parent_path();
        }
    }
    return opts;
}

bool ExportLoadConfigDialog::saveToFile(QString const & filepath, QString * error_message) {
    if (selectedItemCount() == 0) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No items are selected to export.");
        }
        return false;
    }

    QString const trimmed = filepath.trimmed();
    if (trimmed.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Output file path must not be empty.");
        }
        return false;
    }

    QFileInfo const info(trimmed);
    QDir const parent_dir = info.absoluteDir();
    if (!parent_dir.exists() && !parent_dir.mkpath(QStringLiteral("."))) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Failed to create output directory: %1")
                                     .arg(parent_dir.absolutePath());
        }
        return false;
    }

    auto const opts = _currentBuildOptions(trimmed);
    auto const seq = commands::buildLoadConfigSequence(_items, opts);
    auto const json_str = commands::serializeLoadConfigJson(seq);

    QSaveFile out_file(trimmed);
    if (!out_file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Failed to open file for writing: %1")
                                     .arg(out_file.errorString());
        }
        return false;
    }

    QByteArray const bytes = QByteArray::fromStdString(json_str + "\n");
    if (out_file.write(bytes) != bytes.size() || !out_file.commit()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Failed to write JSON configuration: %1")
                                     .arg(out_file.errorString());
        }
        return false;
    }

    return true;
}

void ExportLoadConfigDialog::_onTableItemChanged(QTableWidgetItem * item) {
    if (_updating_table || item == nullptr || item->column() != kColKey) {
        return;
    }
    int const row = item->row();
    if (row >= 0 && std::cmp_less(row, _items.size())) {
        _items[static_cast<std::size_t>(row)].selected = (item->checkState() == Qt::Checked);
        _refreshPreview();
    }
}

void ExportLoadConfigDialog::_onSelectAll() {
    _updating_table = true;
    for (std::size_t i = 0; i < _items.size(); ++i) {
        _items[i].selected = true;
        if (auto * cell = _items_table->item(static_cast<int>(i), kColKey)) {
            cell->setCheckState(Qt::Checked);
        }
    }
    _updating_table = false;
    _refreshPreview();
}

void ExportLoadConfigDialog::_onSelectNone() {
    _updating_table = true;
    for (std::size_t i = 0; i < _items.size(); ++i) {
        _items[i].selected = false;
        if (auto * cell = _items_table->item(static_cast<int>(i), kColKey)) {
            cell->setCheckState(Qt::Unchecked);
        }
    }
    _updating_table = false;
    _refreshPreview();
}

void ExportLoadConfigDialog::_onPathModeChanged(int /*index*/) {
    bool const is_template =
            (_currentPathMode() == commands::LoadConfigPathMode::ParameterizeCommonRoot);
    _variable_row_label->setVisible(is_template);
    _variable_row_widget->setVisible(is_template);
    _refreshPreview();
}

void ExportLoadConfigDialog::_onBrowseOutputFile() {
    QString fallback_dir;
    if (auto const common = commands::findCommonParentDir(_items)) {
        fallback_dir = QString::fromStdString(common->generic_string());
    }

    QString const chosen = AppFileDialog::getSaveFileName(
            this,
            QStringLiteral("export_load_config"),
            QStringLiteral("Export Load Configuration"),
            QStringLiteral("JSON Files (*.json);;All Files (*)"),
            fallback_dir,
            QStringLiteral("session_load.json"));
    if (!chosen.isEmpty()) {
        _output_path_edit->setText(chosen);
    }
}

void ExportLoadConfigDialog::_onCopyJson() {
    if (auto * clipboard = QApplication::clipboard()) {
        clipboard->setText(_preview_edit->toPlainText());
    }
}

void ExportLoadConfigDialog::_onSaveClicked() {
    QString target = outputFilePath();
    if (target.isEmpty()) {
        _onBrowseOutputFile();
        target = outputFilePath();
        if (target.isEmpty()) {
            return;
        }
    }

    QString err;
    if (!saveToFile(target, &err)) {
        QMessageBox::critical(this, QStringLiteral("Export Load Configuration"), err);
        return;
    }

    accept();
}

void ExportLoadConfigDialog::_updateRootInfoLabel() {
    auto const common = commands::findCommonParentDir(_items);
    if (common.has_value()) {
        QString const root_str = QString::fromStdString(common->generic_string());
        _detected_root_label->setText(QStringLiteral("Detected root: %1").arg(root_str));
        _detected_root_label->setToolTip(root_str);
    } else {
        _detected_root_label->setText(
                QStringLiteral("No common directory \u2014 paths stay absolute"));
        _detected_root_label->setToolTip(QString());
    }
}

void ExportLoadConfigDialog::_updateActionButtons() {
    int const total = itemCount();
    int const selected = selectedItemCount();

    _summary_label->setText(QStringLiteral("%1 of %2 items selected").arg(selected).arg(total));
    _select_all_button->setEnabled(total > 0 && selected < total);
    _select_none_button->setEnabled(selected > 0);
    _copy_button->setEnabled(selected > 0);
    _save_button->setEnabled(selected > 0);
}

void ExportLoadConfigDialog::_refreshPreview() {
    _updateRootInfoLabel();
    _updateActionButtons();

    if (selectedItemCount() == 0) {
        _preview_edit->setPlainText(QStringLiteral("{\n  \"commands\": []\n}"));
        return;
    }

    auto const opts = _currentBuildOptions(outputFilePath());
    auto const seq = commands::buildLoadConfigSequence(_items, opts);
    auto const json_str = commands::serializeLoadConfigJson(seq);
    _preview_edit->setPlainText(QString::fromStdString(json_str));
}

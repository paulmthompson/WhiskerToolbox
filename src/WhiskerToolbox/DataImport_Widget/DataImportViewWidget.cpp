/**
 * @file DataImportViewWidget.cpp
 * @brief Implementation of the Center-zone two-tab preview workspace for DataImportWidget.
 */

#include "DataImportViewWidget.hpp"

#include "DataInspector_Widget/Inspectors/BaseDataView.hpp"
#include "DataInspector_Widget/Inspectors/ViewFactory.hpp"
#include "ImportPreview/IImportPreviewPanel.hpp"
#include "ImportPreview/ImportPreviewRegistry.hpp"
#include "ImportPreviewContext.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <type_traits>
#include <utility>
#include <variant>

namespace {

[[nodiscard]] DM_DataType dmTypeForLoadedVariant(LoadedDataVariant const & data) {
    return std::visit(
            [](auto const & ptr) -> DM_DataType {
                using T = std::decay_t<decltype(ptr)>;
                if constexpr (std::is_same_v<T, std::shared_ptr<LineData>>) {
                    return DM_DataType::Line;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<PointData>>) {
                    return DM_DataType::Points;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<MaskData>>) {
                    return DM_DataType::Mask;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<ImageData>>) {
                    return DM_DataType::Images;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<AnalogTimeSeries>>) {
                    return DM_DataType::Analog;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<DigitalEventSeries>>) {
                    return DM_DataType::DigitalEvent;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<DigitalIntervalSeries>>) {
                    return DM_DataType::DigitalInterval;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<TensorData>>) {
                    return DM_DataType::Tensor;
                } else if constexpr (std::is_same_v<T, std::shared_ptr<TimeFrame>>) {
                    return DM_DataType::Time;
                } else {
                    return DM_DataType::Unknown;
                }
            },
            data);
}

}// namespace

DataImportViewWidget::DataImportViewWidget(QWidget * parent)
    : QWidget(parent) {
    setWindowTitle(tr("Import Preview"));
    _buildUi();
}

DataImportViewWidget::~DataImportViewWidget() {
    _clearDataView();
}

void DataImportViewWidget::_buildUi() {
    auto * root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(0, 0, 0, 0);
    root_layout->setSpacing(0);

    _tabs = new QTabWidget(this);
    _tabs->setObjectName(QStringLiteral("importPreviewTabs"));
    root_layout->addWidget(_tabs);

    // --- Tab 0 (Primary): Data Preview (DataObject-owned, O(N) via DataViews) ---
    _data_tab = new QWidget(_tabs);
    auto * data_layout = new QVBoxLayout(_data_tab);
    data_layout->setContentsMargins(6, 6, 6, 6);
    data_layout->setSpacing(6);

    _data_status_label = new QLabel(
            tr("Click \"Test Parameters\" in Data Import to preview the parsed data object."),
            _data_tab);
    _data_status_label->setObjectName(QStringLiteral("dataPreviewStatusLabel"));
    _data_status_label->setWordWrap(true);
    data_layout->addWidget(_data_status_label);

    _batch_bar = new QWidget(_data_tab);
    auto * batch_layout = new QHBoxLayout(_batch_bar);
    batch_layout->setContentsMargins(0, 0, 0, 0);
    batch_layout->setSpacing(6);
    batch_layout->addWidget(new QLabel(tr("Series / Object:"), _batch_bar));
    _batch_combo = new QComboBox(_batch_bar);
    _batch_combo->setObjectName(QStringLiteral("batchObjectCombo"));
    batch_layout->addWidget(_batch_combo, /*stretch=*/1);
    _batch_bar->setVisible(false);
    data_layout->addWidget(_batch_bar);

    connect(_batch_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &DataImportViewWidget::_onBatchSelectionChanged);

    _data_view_container = new QVBoxLayout();
    _data_view_container->setContentsMargins(0, 0, 0, 0);
    _data_view_container->setSpacing(0);

    _data_placeholder = new QLabel(
            tr("No parsed data object yet."),
            _data_tab);
    _data_placeholder->setAlignment(Qt::AlignCenter);
    _data_placeholder->setWordWrap(true);
    _data_view_container->addWidget(_data_placeholder);

    data_layout->addLayout(_data_view_container, /*stretch=*/1);
    _tabs->addTab(_data_tab, tr("Data Preview"));

    // --- Tab 1 (Conditional): Source Structure (only shown for formats with a discovery panel) ---
    auto * source_tab = new QWidget(_tabs);
    auto * source_layout = new QVBoxLayout(source_tab);
    source_layout->setContentsMargins(4, 4, 4, 4);
    source_layout->setSpacing(0);

    _source_stack = new QStackedWidget(source_tab);
    _source_placeholder = new QLabel(
            tr("Select a file or directory in Data Import to inspect its structure."),
            _source_stack);
    _source_placeholder->setAlignment(Qt::AlignCenter);
    _source_placeholder->setWordWrap(true);
    _source_stack->addWidget(_source_placeholder);
    _source_stack->setCurrentWidget(_source_placeholder);

    source_layout->addWidget(_source_stack);
    _tabs->addTab(source_tab, tr("Source Structure"));
    _tabs->setTabVisible(kSourcePreviewTabIndex, false);
    _tabs->setCurrentIndex(kDataPreviewTabIndex);
}

bool DataImportViewWidget::isSourceTabVisible() const {
    return _tabs != nullptr && _tabs->isTabVisible(kSourcePreviewTabIndex);
}

bool DataImportViewWidget::isSourcePreviewActive() const {
    return isSourceTabVisible() &&
           _active_preview_panel != nullptr &&
           _source_stack != nullptr &&
           _source_stack->currentWidget() == _active_preview_panel;
}

int DataImportViewWidget::batchObjectCount() const {
    return static_cast<int>(_last_batch_result.results.size());
}

void DataImportViewWidget::selectBatchObject(int index) {
    if (index < 0 || std::cmp_greater_equal(index, _last_batch_result.results.size())) {
        return;
    }
    if (_batch_combo->currentIndex() != index) {
        _batch_combo->setCurrentIndex(index);
    } else {
        _displayBatchItem(index);
    }
}

QString DataImportViewWidget::dataPreviewStatusText() const {
    return _data_status_label ? _data_status_label->text() : QString{};
}

QString DataImportViewWidget::sourcePlaceholderText() const {
    return _source_placeholder ? _source_placeholder->text() : QString{};
}

void DataImportViewWidget::updateSourcePreview(ImportPreviewContext const & context) {
    bool const source_changed = (context.filepath != _last_source_filepath ||
                                 context.format != _last_source_format);
    _last_source_filepath = context.filepath;
    _last_source_format = context.format;

    if (context.format.empty()) {
        if (_active_preview_panel != nullptr) {
            _active_preview_panel->clearPreview();
        }
        _active_preview_panel = nullptr;
        _tabs->setTabVisible(kSourcePreviewTabIndex, false);
        _tabs->setCurrentIndex(kDataPreviewTabIndex);
        return;
    }

    auto const & registry = ImportPreview::ImportPreviewRegistry::instance();
    auto const panel_id = registry.panelIdFor(context.format);

    if (!panel_id.has_value()) {
        if (_active_preview_panel != nullptr) {
            _active_preview_panel->clearPreview();
        }
        _active_preview_panel = nullptr;
        _tabs->setTabVisible(kSourcePreviewTabIndex, false);
        _tabs->setCurrentIndex(kDataPreviewTabIndex);
        return;
    }

    auto it = _preview_panels.find(*panel_id);
    if (it == _preview_panels.end()) {
        auto * created = registry.createPreviewFor(context.format, _source_stack);
        if (created == nullptr) {
            _active_preview_panel = nullptr;
            _tabs->setTabVisible(kSourcePreviewTabIndex, false);
            _tabs->setCurrentIndex(kDataPreviewTabIndex);
            return;
        }
        _source_stack->addWidget(created);
        connect(created, &ImportPreview::IImportPreviewPanel::suggestedParametersChanged,
                this, &DataImportViewWidget::suggestedParametersChanged);
        it = _preview_panels.emplace(*panel_id, created).first;
    }

    _active_preview_panel = it->second;
    _tabs->setTabVisible(kSourcePreviewTabIndex, true);

    if (context.filepath.empty()) {
        _active_preview_panel->clearPreview();
        _source_placeholder->setText(
                tr("Select a file or directory in Data Import to inspect its structure."));
        _source_stack->setCurrentWidget(_source_placeholder);
        return;
    }

    _source_stack->setCurrentWidget(_active_preview_panel);
    _active_preview_panel->updatePreview(
            context.filepath,
            context.data_type,
            context.format,
            context.schema,
            context.format_options);

    if (source_changed && _tabs != nullptr) {
        _tabs->setCurrentIndex(kSourcePreviewTabIndex);
    }
}

void DataImportViewWidget::showTestResult(DM_DataType /*requested_type*/,
                                          BatchLoadResult const & result) {
    _last_batch_result = result;

    if (!result.success || result.results.empty()) {
        showTestError(result.error_message.empty()
                              ? tr("Loader returned 0 objects.")
                              : QString::fromStdString(result.error_message));
        return;
    }

    _batch_combo->blockSignals(true);
    _batch_combo->clear();
    for (std::size_t i = 0; i < result.results.size(); ++i) {
        auto const & item = result.results[i];
        QString const label = item.name.empty()
                                      ? tr("Object %1").arg(i)
                                      : QString::fromStdString(item.name);
        _batch_combo->addItem(label);
    }
    _batch_combo->setCurrentIndex(0);
    _batch_combo->blockSignals(false);

    _batch_bar->setVisible(result.results.size() > 1);
    _data_status_label->setText(
            result.results.size() > 1
                    ? tr("Dry-run preview: %1 object(s) loaded (not yet added to DataManager).")
                              .arg(result.results.size())
                    : tr("Dry-run preview: 1 object loaded (not yet added to DataManager)."));

    _displayBatchItem(0);

    if (_tabs != nullptr) {
        _tabs->setCurrentIndex(kDataPreviewTabIndex);
    }
}

void DataImportViewWidget::showTestError(QString const & error_message) {
    _last_batch_result = BatchLoadResult{};
    _batch_combo->blockSignals(true);
    _batch_combo->clear();
    _batch_combo->blockSignals(false);
    _batch_bar->setVisible(false);

    _clearDataView();
    _data_placeholder->setText(tr("Dry run failed."));
    _data_placeholder->setVisible(true);
    _data_status_label->setText(QStringLiteral("\u2717 ") + error_message);
    if (_tabs != nullptr) {
        _tabs->setCurrentIndex(kDataPreviewTabIndex);
    }
}

void DataImportViewWidget::clearPreview() {
    if (_active_preview_panel != nullptr) {
        _active_preview_panel->clearPreview();
    }
    _active_preview_panel = nullptr;
    _last_source_filepath.clear();
    _last_source_format.clear();
    _source_placeholder->setText(
            tr("Select a file or directory in Data Import to inspect its structure."));
    _source_stack->setCurrentWidget(_source_placeholder);
    if (_tabs != nullptr) {
        _tabs->setTabVisible(kSourcePreviewTabIndex, false);
        _tabs->setCurrentIndex(kDataPreviewTabIndex);
    }

    _last_batch_result = BatchLoadResult{};
    _batch_combo->blockSignals(true);
    _batch_combo->clear();
    _batch_combo->blockSignals(false);
    _batch_bar->setVisible(false);
    _clearDataView();
    _data_placeholder->setText(tr("No parsed data object yet."));
    _data_placeholder->setVisible(true);
    _data_status_label->setText(
            tr("Click \"Test Parameters\" in Data Import to preview the parsed data object."));
}

void DataImportViewWidget::_onBatchSelectionChanged(int index) {
    _displayBatchItem(index);
}

void DataImportViewWidget::_clearDataView() {
    if (_active_data_view) {
        _active_data_view->removeCallbacks();
        if (_data_view_container != nullptr) {
            _data_view_container->removeWidget(_active_data_view.get());
        }
        _active_data_view.reset();
        _active_data_view_type = DM_DataType::Unknown;
    }
}

void DataImportViewWidget::_displayBatchItem(int index) {
    if (index < 0 || std::cmp_greater_equal(index, _last_batch_result.results.size())) {
        _clearDataView();
        _data_placeholder->setVisible(true);
        return;
    }

    auto const & item = _last_batch_result.results[static_cast<std::size_t>(index)];
    DM_DataType const item_type = dmTypeForLoadedVariant(item.data);

    if (!_active_data_view || _active_data_view_type != item_type) {
        _clearDataView();
        _active_data_view = ViewFactory::createView(item_type, /*data_manager=*/nullptr, _data_tab);
        if (_active_data_view) {
            _active_data_view_type = item_type;
            _data_view_container->addWidget(_active_data_view.get());
        }
    }

    if (_active_data_view) {
        _data_placeholder->setVisible(false);
        std::string const label = item.name.empty() ? std::string("Preview") : item.name;
        _active_data_view->setDataObjectFromVariant(item.data, label);
    } else {
        _data_placeholder->setText(tr("No data view available for this data type."));
        _data_placeholder->setVisible(true);
    }
}

#ifndef DATA_IMPORT_VIEW_WIDGET_HPP
#define DATA_IMPORT_VIEW_WIDGET_HPP

/**
 * @file DataImportViewWidget.hpp
 * @brief Center-zone two-tab preview workspace for DataImportWidget.
 *
 * Hosts two orthogonal preview layers:
 *  - Tab 0 ("Source File"): Format-owned, live/lazy IImportPreviewPanel plugins
 *    resolved from ImportPreviewRegistry (O(M) across file formats).
 *  - Tab 1 ("Data Preview"): DataObject-owned, format-agnostic BaseDataView widgets
 *    created via ViewFactory (O(N) across DM_DataType), bound directly to dry-run
 *    results from "Test Parameters" without mutating DataManager.
 */

#include "DataTypeEnum/DM_DataType.hpp"
#include "IO/core/IFormatLoader.hpp"
#include "ImportPreviewContext.hpp"

#include <nlohmann/json_fwd.hpp>

#include <QString>
#include <QWidget>

#include <map>
#include <memory>
#include <string>

class BaseDataView;
class QComboBox;
class QLabel;
class QStackedWidget;
class QTabWidget;
class QVBoxLayout;

namespace ImportPreview {
class IImportPreviewPanel;
}// namespace ImportPreview

/**
 * @brief Center-zone preview widget paired with the Right-zone DataImport_Widget properties panel.
 */
class DataImportViewWidget : public QWidget {
    Q_OBJECT

public:
    explicit DataImportViewWidget(QWidget * parent = nullptr);
    ~DataImportViewWidget() override;

    // === Introspection & Testing Accessors ===

    /// Currently active source-file IImportPreviewPanel (or nullptr if placeholder is shown).
    [[nodiscard]] ImportPreview::IImportPreviewPanel * activePreviewPanel() const {
        return _active_preview_panel;
    }

    /// Whether a concrete source-file preview panel is currently displayed on Tab 0.
    [[nodiscard]] bool isSourcePreviewActive() const;

    /// Currently displayed detached BaseDataView on Tab 1 (or nullptr if none).
    [[nodiscard]] BaseDataView * activeDataView() const { return _active_data_view.get(); }

    /// Main two-tab widget ("Source File" = index 0, "Data Preview" = index 1).
    [[nodiscard]] QTabWidget * tabWidget() const { return _tabs; }

    /// Number of objects available in the last successful dry-run BatchLoadResult.
    [[nodiscard]] int batchObjectCount() const;

    /// Select a specific object index from the last dry-run BatchLoadResult.
    void selectBatchObject(int index);

    /// Current status/summary text displayed at the top of the Data Preview tab.
    [[nodiscard]] QString dataPreviewStatusText() const;

    /// Current placeholder text on the Source File tab (when no panel is active).
    [[nodiscard]] QString sourcePlaceholderText() const;

public slots:
    /**
     * @brief Update the Source File preview tab from the active properties form context.
     */
    void updateSourcePreview(ImportPreviewContext const & context);

    /**
     * @brief Display a successful dry-run BatchLoadResult on the Data Preview tab.
     * @param requested_type The DM_DataType selected by the user in Data Import.
     * @param result         Dry-run BatchLoadResult (stored by value so batch switching stays live).
     */
    void showTestResult(DM_DataType requested_type, BatchLoadResult const & result);

    /**
     * @brief Display a dry-run error message on the Data Preview tab and clear stale data.
     */
    void showTestError(QString const & error_message);

    /**
     * @brief Clear both Source File and Data Preview tabs.
     */
    void clearPreview();

signals:
    /**
     * @brief Forwarded from the active IImportPreviewPanel when interactive picking
     *        suggests updating AutoParamWidget options in the Right properties dock.
     */
    void suggestedParametersChanged(nlohmann::json const & patch);

private slots:
    void _onBatchSelectionChanged(int index);

private:
    void _buildUi();
    void _clearDataView();
    void _displayBatchItem(int index);

    QTabWidget * _tabs{nullptr};

    // Tab 0: Source File (format-owned, O(M))
    QStackedWidget * _source_stack{nullptr};
    QLabel * _source_placeholder{nullptr};
    std::map<std::string, ImportPreview::IImportPreviewPanel *> _preview_panels{};
    ImportPreview::IImportPreviewPanel * _active_preview_panel{nullptr};
    std::string _last_source_filepath{};
    std::string _last_source_format{};

    // Tab 1: Data Preview (DataObject-owned, O(N) via DataViews)
    QWidget * _data_tab{nullptr};
    QLabel * _data_status_label{nullptr};
    QWidget * _batch_bar{nullptr};
    QComboBox * _batch_combo{nullptr};
    QVBoxLayout * _data_view_container{nullptr};
    QLabel * _data_placeholder{nullptr};
    std::unique_ptr<BaseDataView> _active_data_view{};
    DM_DataType _active_data_view_type{DM_DataType::Unknown};
    BatchLoadResult _last_batch_result{};
};

#endif// DATA_IMPORT_VIEW_WIDGET_HPP

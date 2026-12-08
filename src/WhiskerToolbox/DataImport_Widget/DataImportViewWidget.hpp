#ifndef DATA_IMPORT_VIEW_WIDGET_HPP
#define DATA_IMPORT_VIEW_WIDGET_HPP

/**
 * @file DataImportViewWidget.hpp
 * @brief Center-zone two-tab preview workspace for DataImportWidget.
 *
 * Hosts Data Preview (DataViews) as the primary Center view for every format,
 * plus an optional Source Structure tab shown only when the active format has
 * a registered discovery panel in ImportPreviewRegistry (e.g., HDF5 tree, CSV
 * raw head, or Directory file/regex matcher):
 *  - Tab 0 ("Data Preview"): DataObject-owned, format-agnostic BaseDataView widgets
 *    created via ViewFactory (O(N) across DM_DataType), bound directly to dry-run
 *    results from "Test Parameters" without mutating DataManager.
 *  - Tab 1 ("Source Structure", conditional): Lightweight pre-load discovery panel
 *    from ImportPreviewRegistry, hidden when the active format does not need one.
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
    static constexpr int kDataPreviewTabIndex = 0;
    static constexpr int kSourcePreviewTabIndex = 1;

    explicit DataImportViewWidget(QWidget * parent = nullptr);
    ~DataImportViewWidget() override;

    // === Introspection & Testing Accessors ===

    /// Currently active source-structure IImportPreviewPanel (or nullptr if none/hidden).
    [[nodiscard]] ImportPreview::IImportPreviewPanel * activePreviewPanel() const {
        return _active_preview_panel;
    }

    /// Whether the conditional Source Structure tab is visible for the active format.
    [[nodiscard]] bool isSourceTabVisible() const;

    /// Whether a concrete source-structure preview panel is currently populated and active.
    [[nodiscard]] bool isSourcePreviewActive() const;

    /// Currently displayed detached BaseDataView on Tab 0 (or nullptr if none).
    [[nodiscard]] BaseDataView * activeDataView() const { return _active_data_view.get(); }

    /// Main tab widget ("Data Preview" = index 0, conditional "Source Structure" = index 1).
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

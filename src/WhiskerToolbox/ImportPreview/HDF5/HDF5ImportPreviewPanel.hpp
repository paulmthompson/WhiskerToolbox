#ifndef IMPORT_PREVIEW_HDF5_IMPORT_PREVIEW_PANEL_HPP
#define IMPORT_PREVIEW_HDF5_IMPORT_PREVIEW_PANEL_HPP

/**
 * @file HDF5ImportPreviewPanel.hpp
 * @brief HDF5 group/dataset hierarchy browser with lazy hyperslab table preview and schema-driven dataset picking.
 */

#include "ImportPreview/IImportPreviewPanel.hpp"

#include <QString>

#include <string>
#include <vector>

class QHBoxLayout;
class QLabel;
class QPoint;
class QSplitter;
class QTableView;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

namespace ImportPreview {

class HDF5DatasetPreviewModel;

/**
 * @brief Register HDF5ImportPreviewPanel in ImportPreviewRegistry for format "hdf5".
 */
void registerHDF5PreviewPanel();

/**
 * @brief HDF5 container explorer panel hosted in DataImportViewWidget's Source Structure tab.
 *
 * Left pane: HDF5 group/dataset hierarchy tree showing dataset path, dtype, dimensions,
 *            and badges for datasets currently assigned to loader schema *_key fields.
 * Right pane: Selected dataset metadata + lazy hyperslab QTableView (HDF5DatasetPreviewModel)
 *             so users can inspect individual constituent arrays before they are combined into
 *             complex DataObjects (MaskData, LineData, DigitalEventSeries, etc.).
 *
 * Right-clicking a dataset or clicking a schema-driven quick-assign button emits
 * suggestedParametersChanged({{"<field_name>", dataset_path}}) back into AutoParamWidget.
 */
class HDF5ImportPreviewPanel : public IImportPreviewPanel {
    Q_OBJECT

public:
    explicit HDF5ImportPreviewPanel(QWidget * parent = nullptr);
    ~HDF5ImportPreviewPanel() override = default;

    void updatePreview(std::string const & filepath,
                       DM_DataType data_type,
                       std::string const & format,
                       ParameterSchema const & schema,
                       nlohmann::json const & format_options) override;

    void clearPreview() override;

    [[nodiscard]] QTreeWidget * treeWidget() const { return _tree; }
    [[nodiscard]] QTableView * tableView() const { return _table_view; }
    [[nodiscard]] HDF5DatasetPreviewModel * model() const { return _model; }
    [[nodiscard]] QString selectedDatasetPath() const;
    [[nodiscard]] QString statusText() const;

    /**
     * @brief Programmatically select a dataset by its HDF5 path (e.g. "/frames" or "frames").
     * @return true if found in the tree and loaded into the hyperslab table preview
     */
    bool selectDatasetByPath(QString const & dataset_path);

    /**
     * @brief Assign a dataset path to a schema key field (emits suggestedParametersChanged).
     */
    void assignDatasetField(std::string const & field_name, std::string const & dataset_path);

private slots:
    void _onTreeSelectionChanged();
    void _onTreeContextMenuRequested(QPoint const & pos);

private:
    struct DatasetKeyField {
        std::string field_name;
        QString display_label;
    };

    void _buildUi();
    void _loadFileTree(QString const & filepath);
    void _rebuildAssignButtons();
    void _updateAssignedBadges(nlohmann::json const & format_options);
    void _updateAssignedBadgesRecursive(QTreeWidgetItem * item,
                                        nlohmann::json const & format_options);

    QSplitter * _splitter{nullptr};
    QLabel * _file_status_label{nullptr};
    QTreeWidget * _tree{nullptr};
    QWidget * _assign_bar{nullptr};
    QHBoxLayout * _assign_layout{nullptr};

    QLabel * _dataset_info_label{nullptr};
    QTableView * _table_view{nullptr};
    HDF5DatasetPreviewModel * _model{nullptr};

    std::string _loaded_filepath{};
    std::vector<DatasetKeyField> _key_fields{};
};

}// namespace ImportPreview

#endif// IMPORT_PREVIEW_HDF5_IMPORT_PREVIEW_PANEL_HPP

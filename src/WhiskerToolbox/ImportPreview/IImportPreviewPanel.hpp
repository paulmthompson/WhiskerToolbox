#ifndef IMPORT_PREVIEW_PANEL_HPP
#define IMPORT_PREVIEW_PANEL_HPP

/**
 * @file IImportPreviewPanel.hpp
 * @brief Base QWidget interface for format-specific live import preview panels.
 */

#include "DataTypeEnum/DM_DataType.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <QWidget>
#include <nlohmann/json_fwd.hpp>

#include <string>

namespace ImportPreview {

/**
 * @brief Base interface for embedded, format-specific file preview panels inside DataImportViewWidget.
 *
 * Format libraries (CSV, Binary, NumPy, Directory, optional HDF5, etc.) subclass this widget
 * to provide Excel-style live file inspection driven by the current filepath, active
 * ParameterSchema, and AutoParamWidget JSON configuration. Panels may also emit
 * suggestedParametersChanged() to push interactive picks (e.g. HDF5 dataset paths or clicked
 * columns) back into AutoParamWidget.
 */
class IImportPreviewPanel : public QWidget {
    Q_OBJECT

public:
    using QWidget::QWidget;
    ~IImportPreviewPanel() override = default;

    /**
     * @brief Refresh the preview for a file or directory using the active loader options.
     *
     * @param filepath       Path to the input file or directory.
     * @param data_type      Target DM_DataType being imported.
     * @param format         LoaderRegistry format identifier (e.g. "csv", "binary", "hdf5").
     * @param schema         ParameterSchema of the active format loader (enables schema-driven
     *                       column/dataset highlighting and two-way field assignment).
     * @param format_options Current JSON parameters from AutoParamWidget.
     */
    virtual void updatePreview(std::string const & filepath,
                               DM_DataType data_type,
                               std::string const & format,
                               ParameterSchema const & schema,
                               nlohmann::json const & format_options) = 0;

    /**
     * @brief Clear displayed preview contents and metadata.
     */
    virtual void clearPreview() = 0;

signals:
    /**
     * @brief Emitted when user interaction in the preview suggests updating loader parameters.
     * @param patch JSON object containing fields to merge into AutoParamWidget.
     */
    void suggestedParametersChanged(nlohmann::json const & patch);
};

}// namespace ImportPreview

#endif// IMPORT_PREVIEW_PANEL_HPP

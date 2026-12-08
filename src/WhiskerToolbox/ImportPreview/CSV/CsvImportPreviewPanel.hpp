#ifndef IMPORT_PREVIEW_CSV_IMPORT_PREVIEW_PANEL_HPP
#define IMPORT_PREVIEW_CSV_IMPORT_PREVIEW_PANEL_HPP

/**
 * @file CsvImportPreviewPanel.hpp
 * @brief Lightweight raw-head CSV discovery panel (first ~50 rows) with schema-driven column badges and two-way assignment.
 */

#include "ImportPreview/IImportPreviewPanel.hpp"

#include <QString>

#include <string>
#include <vector>

class QLabel;
class QPoint;
class QTableWidget;

namespace ImportPreview {

/**
 * @brief Register CsvImportPreviewPanel in ImportPreviewRegistry for CSV formats
 *        ("csv", "dlc_csv", "csv_binary_state", "multi_column_binary").
 */
void registerCsvPreviewPanel();

/**
 * @brief Lightweight CSV raw-head discovery panel.
 *
 * Reads only the first kMaxPreviewRows data lines (plus configured header lines)
 * into a QTableWidget so users can verify delimiters, headers, and column indices
 * instantaneously even on multi-GB files. Full dataset inspection belongs in
 * DataImportViewWidget's primary Data Preview tab (DataViews).
 */
class CsvImportPreviewPanel : public IImportPreviewPanel {
    Q_OBJECT

public:
    static constexpr int kMaxPreviewRows = 50;
    static constexpr int kMaxPreviewCols = 64;

    explicit CsvImportPreviewPanel(QWidget * parent = nullptr);
    ~CsvImportPreviewPanel() override = default;

    void updatePreview(std::string const & filepath,
                       DM_DataType data_type,
                       std::string const & format,
                       ParameterSchema const & schema,
                       nlohmann::json const & format_options) override;

    void clearPreview() override;

    [[nodiscard]] QTableWidget * tableWidget() const { return _table; }
    [[nodiscard]] QString metadataText() const;

    /**
     * @brief Assign a 0-based column index to a schema column field (emits suggestedParametersChanged).
     */
    void assignColumnField(std::string const & field_name, int column_index);

private slots:
    void _onHeaderContextMenuRequested(QPoint const & pos);

private:
    struct ColumnFieldEntry {
        std::string field_name;
        QString role_label;
        bool allows_unset{false};
    };

    void _buildUi();

    QLabel * _metadata_label{nullptr};
    QLabel * _hint_label{nullptr};
    QTableWidget * _table{nullptr};
    std::vector<ColumnFieldEntry> _active_column_fields{};
};

}// namespace ImportPreview

#endif// IMPORT_PREVIEW_CSV_IMPORT_PREVIEW_PANEL_HPP

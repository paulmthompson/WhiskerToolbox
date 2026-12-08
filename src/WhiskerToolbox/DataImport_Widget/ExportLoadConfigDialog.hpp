#ifndef EXPORT_LOAD_CONFIG_DIALOG_HPP
#define EXPORT_LOAD_CONFIG_DIALOG_HPP

/**
 * @file ExportLoadConfigDialog.hpp
 * @brief Dialog for exporting a clean, portable JSON load configuration from a GUI session.
 */

#include "Commands/IO/LoadConfigBuilder.hpp"

#include <QDialog>
#include <QString>

#include <vector>

class DataManager;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QTableWidgetItem;
class QWidget;

namespace commands {
class CommandRecorder;
}// namespace commands

/**
 * @brief Modal dialog that lets users inspect, select, and save a portable JSON load configuration.
 *
 * Extracts deduplicated, live-reconciled, topologically ordered load items from a session's
 * @ref commands::CommandRecorder (via @ref commands::extractLoadConfigItems), presents them in
 * a checklist with path-portability options and a live JSON preview, and writes the exported
 * configuration atomically with `QSaveFile`.
 */
class ExportLoadConfigDialog : public QDialog {
    Q_OBJECT

public:
    /**
     * @brief Construct the export dialog from the current session recorder and DataManager.
     *
     * @param recorder Non-owning pointer to the session's CommandRecorder (may be nullptr).
     * @param data_manager Optional non-owning pointer to DataManager for live key/clock reconciliation.
     * @param parent Optional parent widget.
     */
    explicit ExportLoadConfigDialog(
            commands::CommandRecorder const * recorder,
            DataManager * data_manager = nullptr,
            QWidget * parent = nullptr);

    ~ExportLoadConfigDialog() override = default;

    /// Number of loadable session items discovered.
    [[nodiscard]] int itemCount() const;

    /// Number of currently checked items.
    [[nodiscard]] int selectedItemCount() const;

    /// Check or uncheck the item at @p row and refresh the preview.
    void setItemSelected(int row, bool selected);

    /// Select the path serialization mode and refresh the preview.
    void setPathMode(commands::LoadConfigPathMode mode);

    /// Set the variable name used when path mode is ParameterizeCommonRoot.
    void setRootVariableName(QString const & name);

    /// Set the optional top-level sequence name.
    void setSequenceName(QString const & name);

    /// Set the destination output JSON file path and refresh relative-path preview.
    void setOutputFilePath(QString const & path);

    /// Current destination output JSON file path.
    [[nodiscard]] QString outputFilePath() const;

    /// Current pretty-printed JSON shown in the preview pane.
    [[nodiscard]] QString previewJson() const;

    /**
     * @brief Write the currently configured load JSON atomically to @p filepath.
     *
     * @param filepath Destination JSON path (parent directories created if needed).
     * @param error_message Optional output string populated when returning false.
     * @return true on success, false if no items are selected or writing failed.
     */
    bool saveToFile(QString const & filepath, QString * error_message = nullptr);

private slots:
    void _onTableItemChanged(QTableWidgetItem * item);
    void _onSelectAll();
    void _onSelectNone();
    void _onPathModeChanged(int index);
    void _onBrowseOutputFile();
    void _onCopyJson();
    void _onSaveClicked();
    void _refreshPreview();

private:
    void _setupUi();
    void _populateTable();
    void _updateRootInfoLabel();
    void _updateActionButtons();
    [[nodiscard]] commands::LoadConfigPathMode _currentPathMode() const;
    [[nodiscard]] commands::LoadConfigBuildOptions _currentBuildOptions(
            QString const & effective_output_path) const;

    std::vector<commands::LoadConfigItem> _items;
    bool _updating_table = false;

    QLabel * _summary_label = nullptr;
    QLabel * _empty_state_label = nullptr;
    QPushButton * _select_all_button = nullptr;
    QPushButton * _select_none_button = nullptr;
    QTableWidget * _items_table = nullptr;

    QLineEdit * _sequence_name_edit = nullptr;
    QComboBox * _path_mode_combo = nullptr;
    QWidget * _variable_row_widget = nullptr;
    QLabel * _variable_row_label = nullptr;
    QLineEdit * _root_var_edit = nullptr;
    QLabel * _detected_root_label = nullptr;
    QLineEdit * _output_path_edit = nullptr;
    QPushButton * _browse_button = nullptr;

    QPlainTextEdit * _preview_edit = nullptr;
    QPushButton * _copy_button = nullptr;
    QPushButton * _save_button = nullptr;
    QPushButton * _cancel_button = nullptr;
};

#endif// EXPORT_LOAD_CONFIG_DIALOG_HPP

/**
 * @file GenericDataImport_Widget.hpp
 * @brief Schema-driven data import widget backed by LoaderRegistry, AutoParamWidget, and Commands.
 */
#ifndef GENERIC_DATA_IMPORT_WIDGET_HPP
#define GENERIC_DATA_IMPORT_WIDGET_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "IO/core/IFormatLoader.hpp"
#include "IO/core/LoaderInfo.hpp"

#include <nlohmann/json_fwd.hpp>

#include <QString>
#include <QWidget>

#include <map>
#include <memory>
#include <string>
#include <vector>

class AutoParamWidget;
class DataManager;
struct ImportPreviewContext;
class Scaling_Widget;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

namespace commands {
class CommandDispatcher;
}// namespace commands

/**
 * @brief Generic, registry-driven import widget for a single DM_DataType.
 *
 * Queries LoaderRegistry::getInstance().getSupportedLoadFormats(data_type) to
 * populate its format selector, binds the selected LoaderInfo::schema directly
 * to an AutoParamWidget, drives the file/directory picker from
 * LoaderInfo::file_filter and LoaderInfo::is_directory, optionally displays
 * Scaling_Widget for spatial data types (Points, Line, Mask), and executes all
 * imports through commands::LoadData (plus commands::ChangeImageSize when
 * scaling is enabled) via an optional session CommandDispatcher.
 */
class GenericDataImport_Widget : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Construct a generic import widget for a specific data type.
     *
     * @param dm_data_type    DM_DataType enum value queried in LoaderRegistry
     * @param data_type_name  Canonical Command data_type string (e.g., "PointData", "TimeFrame")
     * @param data_manager    Shared DataManager instance
     * @param dispatcher      Optional non-owning CommandDispatcher pointer for dispatching imports
     * @param parent          Optional parent QWidget
     */
    GenericDataImport_Widget(DM_DataType dm_data_type,
                             QString data_type_name,
                             std::shared_ptr<DataManager> data_manager,
                             commands::CommandDispatcher * dispatcher = nullptr,
                             QWidget * parent = nullptr);

    ~GenericDataImport_Widget() override;

    // === Configuration & Introspection ===

    /**
     * @brief Update the CommandDispatcher used when executing import commands.
     * @param dispatcher Non-owning pointer to CommandDispatcher (may be nullptr)
     */
    void setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
        _command_dispatcher = dispatcher;
    }

    /**
     * @brief Re-query LoaderRegistry for supported formats of this data type.
     */
    void refreshFormats();

    /**
     * @brief Re-populate the TimeKey combo box from DataManager::getTimeFrameKeys().
     */
    void refreshTimeKeys();

    /**
     * @brief Set the target DataManager key text programmatically.
     */
    void setDataKey(QString const & key);

    /**
     * @brief Get the current target DataManager key text.
     */
    [[nodiscard]] QString dataKey() const;

    /**
     * @brief Set the input file or directory path programmatically.
     */
    void setFilePath(QString const & path);

    /**
     * @brief Get the current input file or directory path.
     */
    [[nodiscard]] QString filePath() const;

    /**
     * @brief Select a format by its LoaderInfo::format identifier.
     * @return true if a matching format was found and selected
     */
    bool selectFormat(QString const & format_id);

    /**
     * @brief Get the currently selected LoaderInfo::format identifier (empty if none).
     */
    [[nodiscard]] QString selectedFormat() const;

    /**
     * @brief Get the number of available formats populated from LoaderRegistry.
     */
    [[nodiscard]] int formatCount() const;

    /**
     * @brief Select a TimeKey by name in the time frame combo box.
     * @return true if found and selected
     */
    bool setTimeKey(QString const & time_key);

    /**
     * @brief Get the currently selected TimeKey (empty for TimeFrame imports).
     */
    [[nodiscard]] QString selectedTimeKey() const;

    /**
     * @brief Access the embedded AutoParamWidget (non-owning).
     */
    [[nodiscard]] AutoParamWidget * autoParamWidget() const { return _param_widget; }

    /**
     * @brief Access the embedded Scaling_Widget (non-owning, nullptr for non-spatial types).
     */
    [[nodiscard]] Scaling_Widget * scalingWidget() const { return _scaling_widget; }

    /**
     * @brief Whether the time frame selector row is visible (false for DM_DataType::Time).
     */
    [[nodiscard]] bool isTimeKeySelectorVisible() const;

    /**
     * @brief Get the latest status message displayed by the widget.
     */
    [[nodiscard]] QString statusText() const;

    /**
     * @brief Build a snapshot of the current file/format/schema/options for DataImportViewWidget.
     */
    [[nodiscard]] ImportPreviewContext currentPreviewContext() const;

    /**
     * @brief Immediately emit previewContextChanged (canceling any pending debounce timer).
     */
    void refreshPreviewNow();

    /**
     * @brief Run a dry-run parse using the selected loader and current parameters without mutating DataManager or CommandRecorder.
     *
     * Updates the inline status label and emits testResultReady() on success or testFailed() on error.
     *
     * @return true if parsing succeeded, false on validation or I/O error
     */
    bool testParameters();

    /**
     * @brief Execute the configured import via commands::LoadData (and optional ChangeImageSize).
     *
     * @param show_error_dialog When true, displays a QMessageBox::warning on error
     * @return true if import succeeded
     */
    bool executeImport(bool show_error_dialog = false);

public slots:
    /**
     * @brief Deep-merge suggested parameter overrides from DataImportViewWidget's preview panel
     *        into AutoParamWidget without triggering a feedback loop.
     */
    void applySuggestedParameters(nlohmann::json const & patch);

signals:
    /**
     * @brief Emitted when an import operation completes successfully.
     * @param data_key  Primary DataManager key (or TimeKey for TimeFrame)
     * @param data_type Canonical data type string (e.g., "PointData", "TimeFrame")
     */
    void importCompleted(QString const & data_key, QString const & data_type);

    /**
     * @brief Emitted (debounced on parameter/path edits, immediate on format changes)
     *        to update the Center-zone DataImportViewWidget Source File tab.
     */
    void previewContextChanged(ImportPreviewContext const & context);

    /**
     * @brief Emitted when testParameters() succeeds so DataImportViewWidget can render
     *        the dry-run result through DataViews without touching DataManager.
     */
    void testResultReady(DM_DataType data_type, BatchLoadResult const & result);

    /**
     * @brief Emitted when testParameters() fails validation or loading.
     */
    void testFailed(QString const & error_message);

private slots:
    void _onFormatComboChanged(int index);
    void _onBrowseClicked();
    void _onTestClicked();
    void _onLoadClicked();
    void _schedulePreviewUpdate();
    void _refreshPreview();

private:
    void _buildUi();
    void _applySelectedFormat(int index);
    [[nodiscard]] static bool _isSpatialType(DM_DataType type);

    DM_DataType _dm_data_type;
    QString _data_type_name{};
    std::shared_ptr<DataManager> _data_manager;
    commands::CommandDispatcher * _command_dispatcher{nullptr};
    int _dm_observer_id{-1};

    std::vector<LoaderInfo> _loaders{};
    int _active_loader_index{-1};
    std::map<std::string, std::string> _format_json_cache{};
    bool _applying_suggestion{false};

    QFormLayout * _header_form{nullptr};
    QLineEdit * _data_key_edit{nullptr};
    QLabel * _time_key_label{nullptr};
    QComboBox * _time_key_combo{nullptr};
    QComboBox * _format_combo{nullptr};
    QLabel * _path_label{nullptr};
    QLineEdit * _path_edit{nullptr};
    QPushButton * _browse_btn{nullptr};
    QGroupBox * _options_group{nullptr};
    AutoParamWidget * _param_widget{nullptr};
    Scaling_Widget * _scaling_widget{nullptr};
    QTimer * _preview_timer{nullptr};
    QPushButton * _test_btn{nullptr};
    QPushButton * _load_btn{nullptr};
    QLabel * _status_label{nullptr};
};

#endif// GENERIC_DATA_IMPORT_WIDGET_HPP

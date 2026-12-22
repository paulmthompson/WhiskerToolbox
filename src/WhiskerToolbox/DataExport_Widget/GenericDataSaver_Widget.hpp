/**
 * @file GenericDataSaver_Widget.hpp
 * @brief Schema-driven data export widget backed by LoaderRegistry, AutoParamWidget, SavePathResolver, and SaveData.
 */
#ifndef GENERIC_DATA_SAVER_WIDGET_HPP
#define GENERIC_DATA_SAVER_WIDGET_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "IO/core/SaverInfo.hpp"

#include <QString>
#include <QWidget>

#include <map>
#include <memory>
#include <string>
#include <vector>

class AutoParamWidget;
class DataManager;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace commands {
class CommandDispatcher;
}// namespace commands

/**
 * @brief Generic, registry-driven saver widget for a single DM_DataType.
 *
 * Queries LoaderRegistry::getInstance().getSupportedSaveFormats(dm_data_type) to
 * populate its format selector, binds the selected SaverInfo::schema directly to
 * an AutoParamWidget, uses commands::SavePathResolver for provenance-aware
 * default file/directory paths and backup defaults, and routes 100% of saves
 * through commands::SaveData via an optional session CommandDispatcher.
 */
class GenericDataSaver_Widget : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Construct a generic saver widget for a specific DM_DataType.
     *
     * @param dm_data_type  DM_DataType enum value queried in LoaderRegistry
     * @param data_manager  Shared DataManager instance
     * @param dispatcher    Optional non-owning CommandDispatcher pointer
     * @param parent        Optional parent QWidget
     */
    GenericDataSaver_Widget(DM_DataType dm_data_type,
                            std::shared_ptr<DataManager> data_manager,
                            commands::CommandDispatcher * dispatcher = nullptr,
                            QWidget * parent = nullptr);

    ~GenericDataSaver_Widget() override = default;

    // === Configuration & Introspection ===

    /**
     * @brief Set the active DataManager key to save and refresh the default path.
     * @param key Data key in DataManager (empty clears active key)
     */
    void setActiveKey(std::string const & key);

    /**
     * @brief Get the currently active DataManager key.
     */
    [[nodiscard]] std::string const & activeKey() const { return _active_key; }

    /**
     * @brief Update the CommandDispatcher used when executing SaveData commands.
     * @param dispatcher Non-owning pointer to CommandDispatcher (may be nullptr)
     */
    void setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
        _command_dispatcher = dispatcher;
    }

    /**
     * @brief Re-query LoaderRegistry for supported save formats of this data type.
     */
    void refreshFormats();

    /**
     * @brief Recompute the default destination path and backup flag via SavePathResolver.
     */
    void refreshDefaultPath();

    /**
     * @brief Select a save format by its SaverInfo::format identifier.
     * @return true if a matching format was found and selected
     */
    bool selectFormat(QString const & format_id);

    /**
     * @brief Get the currently selected SaverInfo::format identifier (empty if none).
     */
    [[nodiscard]] QString selectedFormat() const;

    /**
     * @brief Get the number of available save formats populated from LoaderRegistry.
     */
    [[nodiscard]] int formatCount() const;

    /**
     * @brief Set the destination file or directory path programmatically.
     */
    void setPath(QString const & path);

    /**
     * @brief Get the current destination path text.
     */
    [[nodiscard]] QString path() const;

    /**
     * @brief Enable or disable creating a .bak backup before overwriting an existing file.
     */
    void setBackupExisting(bool enabled);

    /**
     * @brief Whether backup before overwrite is currently checked.
     */
    [[nodiscard]] bool backupExisting() const;

    /**
     * @brief Enable or disable overwriting an existing destination file.
     */
    void setOverwriteExisting(bool enabled);

    /**
     * @brief Whether overwrite existing file is currently checked.
     */
    [[nodiscard]] bool overwriteExisting() const;

    /**
     * @brief Access the embedded AutoParamWidget (non-owning).
     */
    [[nodiscard]] AutoParamWidget * autoParamWidget() const { return _param_widget; }

    /**
     * @brief Get the latest status message displayed by the widget.
     */
    [[nodiscard]] QString statusText() const;

    /**
     * @brief Execute the configured save via commands::SaveData.
     *
     * @param show_error_dialog When true, displays a QMessageBox::warning on error
     * @return true if save succeeded
     */
    bool executeSave(bool show_error_dialog = false);

signals:
    /**
     * @brief Emitted when a save operation completes successfully.
     *
     * @param saved_path  Resolved path passed to commands::SaveData
     * @param parent_dir  Directory containing the saved file (or saved_path for directory savers)
     * @param format      Saver format identifier (e.g., "csv", "capnp", "opencv")
     */
    void saveCompleted(QString const & saved_path,
                       QString const & parent_dir,
                       QString const & format);

    /**
     * @brief Emitted when the widget's content height may have changed (e.g. format switch or status update).
     */
    void layoutChanged();

private slots:
    void _onFormatComboChanged(int index);
    void _onBrowseClicked();
    void _onSaveClicked();

private:
    void _buildUi();
    void _applySelectedFormat(int index);
    [[nodiscard]] std::string _defaultFallbackName(SaverInfo const & info) const;

    DM_DataType _dm_data_type;
    std::shared_ptr<DataManager> _data_manager;
    commands::CommandDispatcher * _command_dispatcher{nullptr};
    std::string _active_key;

    std::vector<SaverInfo> _savers;
    int _active_saver_index{-1};
    std::map<std::string, std::string> _format_json_cache;

    QFormLayout * _header_form{nullptr};
    QComboBox * _format_combo{nullptr};
    QLabel * _path_label{nullptr};
    QLineEdit * _path_edit{nullptr};
    QPushButton * _browse_btn{nullptr};
    QCheckBox * _backup_checkbox{nullptr};
    QCheckBox * _overwrite_checkbox{nullptr};
    QGroupBox * _options_group{nullptr};
    AutoParamWidget * _param_widget{nullptr};
    QPushButton * _save_btn{nullptr};
    QLabel * _status_label{nullptr};
};

#endif// GENERIC_DATA_SAVER_WIDGET_HPP

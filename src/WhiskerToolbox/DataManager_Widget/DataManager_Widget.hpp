#ifndef DATAMANAGER_WIDGET_HPP
#define DATAMANAGER_WIDGET_HPP

#include <QScrollArea>
#include <QShowEvent>
#include <QString>

#include <memory>
#include <string>


namespace Ui {
class DataManager_Widget;
}

class DataManager;
class DataManagerWidgetState;
class SelectionContext;
class GroupManager;
class QResizeEvent;
class EditorRegistry;

namespace commands {
class CommandDispatcher;
}// namespace commands

class DataManager_Widget : public QScrollArea {
    Q_OBJECT
public:
    DataManager_Widget(std::shared_ptr<DataManager> data_manager,
                       EditorRegistry * editor_registry = nullptr,
                       QWidget * parent = nullptr);
    ~DataManager_Widget() override;

    void openWidget();// Call

    /**
     * @brief Set the GroupManager for group functionality
     * @param group_manager The GroupManager instance
     */
    void setGroupManager(GroupManager * group_manager);

    /**
     * @brief Set the session CommandDispatcher for executing data and clock commands
     * @param dispatcher Non-owning pointer to CommandDispatcher (may be nullptr)
     */
    void setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
        _command_dispatcher = dispatcher;
    }

    /**
     * @brief Clear the currently selected feature and return to no-selection state
     * 
     * This method resets the DataManager_Widget to show no feature selection,
     * clearing any active widgets and resetting the feature label.
     */
    void clearFeatureSelection();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent * event) override;
    void showEvent(QShowEvent * event) override;
    void contextMenuEvent(QContextMenuEvent * event) override;

private:
    Ui::DataManager_Widget * ui;
    std::shared_ptr<DataManager> _data_manager;
    EditorRegistry * _editor_registry{nullptr};
    QString _highlighted_available_feature;
    std::vector<int> _current_data_callbacks;
    GroupManager * _group_manager{nullptr};
    commands::CommandDispatcher * _command_dispatcher{nullptr};

    // Store references to widgets for group manager setup
    class Line_Widget * _line_widget{nullptr};

    // Editor state for workspace serialization and inter-widget communication
    std::shared_ptr<DataManagerWidgetState> _state;
    SelectionContext * _selection_context{nullptr};


private slots:
    /**
     * @brief Handle change in output directory setting
     * 
     * @param dir_name The new directory path as a QString
     */
    void _changeOutputDir(QString const & dir_name);

    /**
     * @brief Handle selection of a feature from the feature table
     * 
     * This method updates the UI to show the appropriate widget for the selected
     * feature type and updates the feature label to display the selected feature name.
     * 
     * @param feature The name/key of the selected feature
     */
    void _handleFeatureSelected(QString const & feature);

    /**
     * @brief Disable and cleanup the previously selected feature
     * 
     * This method disconnects callbacks and signals for the specified feature
     * and performs necessary cleanup when switching between features.
     * 
     * @param feature The name/key of the feature to disable
     */
    void _disablePreviousFeature(QString const & feature);

    /**
     * @brief Create new data of the specified type with the given key
     * 
     * @param key The unique identifier for the new data
     * @param type The type of data to create (e.g., "Point", "Mask", "Line")
     * @param timeframe_key The timeframe to assign to the new data
     */
    void _createNewData(std::string const & key, std::string const & type, std::string const & timeframe_key);

    /**
     * @brief Create a new upsampled TimeFrame from an existing source
     *
     * @param name The unique name for the new TimeFrame
     * @param source_key The key of the source TimeFrame to upsample
     * @param upsampling_factor The integer upsampling factor
     */
    void _createNewTimeFrame(std::string const & name, std::string const & source_key, int upsampling_factor);

    /**
     * @brief Handle deletion of data from the feature table
     * 
     * This method deletes the specified data from the DataManager and handles
     * cleanup of any currently selected features that might be affected.
     * 
     * @param feature The name/key of the feature to delete
     */
    void _deleteData(QString const & feature);

    /**
     * @brief Show context menu at the specified position
     * 
     * @param pos Global position where the context menu should appear
     */
    void _showContextMenu(QPoint const & pos);
};


#endif// DATAMANAGER_WIDGET_HPP

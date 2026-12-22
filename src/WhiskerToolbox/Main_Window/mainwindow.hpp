#ifndef MAINWINDOW_HPP
#define MAINWINDOW_HPP

#include "DataManager/DataManagerTypes.hpp"

#include <QMainWindow>

#include "DockManager.h"

#include <map>
#include <memory>
#include <string>

class DataManager;
class EditorState;
class QMenu;

namespace commands {
class CommandDispatcher;
class CommandRecorder;
}// namespace commands

namespace KeymapSystem {
class KeymapManager;
}// namespace KeymapSystem

namespace StateManagement {
class StateManager;
class WorkspaceCommandObserver;
struct WorkspaceData;
}// namespace StateManagement
class EditorCreationController;
class EditorRegistry;
class GroupCommandObserver;
class GroupManager;
class GroupManagementWidget;
class SplitButtonHandler;
class TimeScrollBar;
class TimeScrollBarState;
class ZoneManager;


namespace Ui {
class MainWindow;
}


class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget * parent = nullptr);
    ~MainWindow() override;

    void addWidget(std::string const & key, std::unique_ptr<QWidget> widget) {
        _widgets[key] = std::move(widget);
    }

    QWidget * getWidget(std::string const & key) {
        auto it = _widgets.find(key);
        if (it != _widgets.end()) {
            return it->second.get();
        }
        return nullptr;
    }

    void registerDockWidget(std::string const & key, QWidget * widget, ads::DockWidgetArea area);
    void showDockWidget(std::string const & key);

    /**
     * @brief Access the global dock manager used by the application
     * @return Pointer to the ads::CDockManager managing docks
     */
    ads::CDockManager * dockManager() const { return _m_DockManager; }

    /**
     * @brief Find the ADS dock widget by key
     * @param key Dock key used at registration
     * @return Pointer to the dock widget or nullptr if not found
     */
    ads::CDockWidget * findDockWidget(std::string const & key) const;

    /**
     * @brief Get the global group manager
     * @return Pointer to the GroupManager
     */
    GroupManager * getGroupManager() const { return _group_manager.get(); }

    /**
     * @brief Get the state manager for preferences and session memory
     * @return Pointer to the StateManager
     */
    StateManagement::StateManager * stateManager() const { return _state_manager.get(); }

    /**
     * @brief Get the global command recorder for capturing executed commands
     * @return Non-owning pointer to the CommandRecorder
     */
    commands::CommandRecorder * commandRecorder() const { return _command_recorder.get(); }

    /**
     * @brief Get the session command dispatcher coordinating command execution and observers
     * @return Non-owning pointer to the CommandDispatcher
     */
    commands::CommandDispatcher * commandDispatcher() const { return _command_dispatcher.get(); }

    /**
     * @brief Get the keymap manager for configurable keyboard shortcuts
     * @return Non-owning pointer to the KeymapManager
     */
    KeymapSystem::KeymapManager * keymapManager() const { return _keymap_manager; }

    /**
     * @brief Get the editor registry for state and type management
     * 
     * EditorRegistry provides:
     * - Type registration (metadata + factory functions)
     * - Registry for all EditorState instances
     * - Access to SelectionContext for inter-widget communication
     * - Workspace serialization support
     * 
     * @return Pointer to the EditorRegistry
     */
    EditorRegistry * editorRegistry() const { return _editor_registry.get(); }

    void processLoadedData(std::vector<DataInfo> const & data_info);


protected:
    void keyPressEvent(QKeyEvent * event) override;
    bool eventFilter(QObject * obj, QEvent * event) override;
    void dragEnterEvent(QDragEnterEvent * event) override;
    void dropEvent(QDropEvent * event) override;

private:
    Ui::MainWindow * ui;

    void _loadJSONFromFile(QString const & filename);
    void _loadVideoFromFile(QString const & filename);

    ads::CDockManager * _m_DockManager;

    bool _verbose;

    std::shared_ptr<DataManager> _data_manager;
    std::unique_ptr<EditorRegistry> _editor_registry;
    std::unique_ptr<ZoneManager> _zone_manager;
    std::unique_ptr<EditorCreationController> _editor_creation_controller;

    std::unique_ptr<StateManagement::StateManager> _state_manager;
    std::unique_ptr<GroupManager> _group_manager;
    std::unique_ptr<SplitButtonHandler> _split_button_handler;
    std::unique_ptr<commands::CommandRecorder> _command_recorder;
    std::unique_ptr<StateManagement::WorkspaceCommandObserver> _workspace_command_observer;
    std::unique_ptr<GroupCommandObserver> _group_command_observer;
    std::unique_ptr<commands::CommandDispatcher> _command_dispatcher;

    /// Configurable keyboard shortcut manager (installed as QApplication event filter)
    KeymapSystem::KeymapManager * _keymap_manager;

    // Main widgets created programmatically (not in UI file)
    TimeScrollBar * _time_scrollbar;
    std::shared_ptr<TimeScrollBarState> _time_scrollbar_state;

    std::map<std::string, std::unique_ptr<QWidget>> _widgets;

    // Counter for generating unique media widget IDs
    int _media_widget_counter = 1;// Start at 1 since "main" is the initial one

    void _createActions();
    void _buildInitialLayout();
    void _registerEditorTypes();
    void _updateTitleBar();

    /// Check for crash recovery file and prompt user to restore
    void _checkCrashRecovery();

    /// Apply deferred zone splitter sizes and enable workspace auto-save.
    /// Called at the end of startup after crash-recovery prompt (or skip).
    void _finishStartupLayout();

    /// Build the recent workspaces submenu from SessionStore
    void _rebuildRecentWorkspacesMenu();

    /// Close all dynamically-created editor dock widgets before restore
    void _closeDynamicEditors();

    /// Restore editor states and zone layout from workspace data
    void _restoreEditorStates(StateManagement::WorkspaceData const & data);
    void _restoreZoneLayout(StateManagement::WorkspaceData const & data);

    /// Connect tracking signals for pipeline/table provenance
    void _connectProvenanceTracking();

    /// Recent workspaces submenu (owned by menubar)
    QMenu * _recent_workspaces_menu = nullptr;

    /**
     * @brief Open an editor using the EditorRegistry
     * 
     * This method handles:
     * - Single-instance checking (for allow_multiple=false editors)
     * - State registration
     * - Dock widget creation and placement
     * 
     * @param type_id The editor type to open
     */
    void closeEvent(QCloseEvent * event) override;

    std::shared_ptr<EditorState> openEditor(QString const & type_id);

    void loadData();
    void _updateFrameCount();

private slots:
    void Load_Video();
    void Load_Images();

    void _loadJSONConfig();

    void _saveWorkspace();
    void _openWorkspace();

    void openDataImport();
    void openWhiskerTracking();
    void openMLWidget();
    void openDeepLearningWidget();
    void openDataViewer();
    void openNewMediaWidget();
    void openBatchProcessingWidget();
    void openVideoExportWidget();
    void openExportLoadConfigDialog();
    void openDataTransforms();
    void openTerminalWidget();
    void openTestWidget();
    void openTableDesignerWidget();
    void openZoneLayoutManager();
    void openDataInspector();
    void openEventPlotWidget();
    void openACFPlotWidget();
    void openPSTHPlotWidget();
    void openLinePlotWidget();
    void openHeatmapPlotWidget();
    void openTemporalProjectionViewWidget();
    void openScatterPlotWidget();
    void open3DPlotWidget();
    void openOnionSkinViewWidget();
    void openPythonWidget();
    void openTransformsV2Widget();
    void openTriageSessionWidget();
    void openDataSynthesizerWidget();
    void openCommandLogWidget();
    void openKeybindingEditor();

    void _onPipelineExecuted(QString const & json);
    void _onTableCreated(QString const & table_id);
};
#endif// MAINWINDOW_HPP

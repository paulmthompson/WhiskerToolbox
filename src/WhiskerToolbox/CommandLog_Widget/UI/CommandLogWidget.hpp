/**
 * @file CommandLogWidget.hpp
 * @brief Dock widget showing recorded CommandDescriptor entries from CommandRecorder
 *
 * Displays the list of commands captured by CommandRecorder during the
 * current session, updating synchronously via CommandRecorder observer callbacks.
 * Provides "Copy as JSON", "Save JSON...", "Replay JSON...", and "Clear" actions.
 */

#ifndef COMMAND_LOG_WIDGET_HPP
#define COMMAND_LOG_WIDGET_HPP

#include "Observer/Observer_Data.hpp"

#include <QWidget>

#include <cstddef>
#include <memory>

class DataManager;
class QListWidget;
class QPushButton;
class QLabel;

namespace commands {
class CommandDispatcher;
class CommandRecorder;
}// namespace commands

/**
 * @brief Widget displaying recorded commands from a CommandRecorder
 *
 * Subscribes to CommandRecorder via `ObserverData::CallbackID` so new entries
 * and clears update the list synchronously without polling.
 *
 * @pre If @p recorder is non-null, it must outlive this widget so `~CommandLogWidget()`
 *      can unregister its observer callback cleanly.
 */
class CommandLogWidget : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Construct the Command Log widget
     * @param recorder Non-owning pointer to the shared CommandRecorder (may be nullptr)
     * @param data_manager Shared DataManager used for replaying command sequences (optional)
     * @param parent Parent QWidget
     * @param dispatcher Optional session CommandDispatcher used for Replay JSON
     */
    explicit CommandLogWidget(commands::CommandRecorder * recorder,
                              std::shared_ptr<DataManager> data_manager = nullptr,
                              QWidget * parent = nullptr,
                              commands::CommandDispatcher * dispatcher = nullptr);

    /**
     * @brief Destroy the Command Log widget and unregister from CommandRecorder.
     */
    ~CommandLogWidget() override;

    /**
     * @brief Synchronize the displayed command list with the recorder trace.
     *
     * Incrementally appends newly recorded entries and resets the list when
     * the recorder trace shrinks (e.g., after `CommandRecorder::clear()`).
     */
    void refresh();

private slots:
    void _onCopyAsJsonClicked();
    void _onSaveJsonClicked();
    void _onReplayJsonClicked();
    void _onClearClicked();

private:
    commands::CommandRecorder * _recorder{nullptr};
    ObserverData::CallbackID _recorder_cb_id{0};
    std::shared_ptr<DataManager> _data_manager;
    commands::CommandDispatcher * _dispatcher{nullptr};
    QListWidget * _command_list{};
    QPushButton * _copy_btn{};
    QPushButton * _save_btn{};
    QPushButton * _replay_btn{};
    QPushButton * _clear_btn{};
    QLabel * _count_label{};

    /// Track how many entries we've seen to avoid redundant full refreshes
    std::size_t _last_known_size = 0;
};

#endif// COMMAND_LOG_WIDGET_HPP

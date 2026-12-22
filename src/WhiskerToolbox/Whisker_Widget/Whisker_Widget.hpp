#ifndef WHISKER_WIDGET_HPP
#define WHISKER_WIDGET_HPP

#include "CoreGeometry/ImageSize.hpp"// for ImageSize
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"// for Point2D

#include "TimeFrame/TimeFrame.hpp"

#include <QMainWindow>
#include <QPointer>

#include <memory>
#include <string>
#include <vector>

class DataManager;
class Janelia_Config;
class WhiskerWidgetState;

namespace commands {
class CommandDispatcher;
}// namespace commands

namespace KeymapSystem {
class KeyActionAdapter;
class KeymapManager;
}// namespace KeymapSystem

namespace Ui {
class Whisker_Widget;
}
namespace whisker {
class WhiskerTracker;
struct Line2D;
}// namespace whisker

namespace dl {
class SCM;
}

/*

This is our interface to using the Janelia whisker tracker.


*/

class Whisker_Widget : public QMainWindow {
    Q_OBJECT
public:
    /**
     * @brief Construct Whisker_Widget with EditorState support
     * 
     * This is the preferred constructor when using EditorRegistry.
     * The state manages serializable configuration and enables
     * workspace save/restore.
     * 
     * @param data_manager Shared DataManager for data access
     * @param state Shared WhiskerWidgetState for configuration persistence
     * @param parent Parent widget
     */
    Whisker_Widget(std::shared_ptr<DataManager> data_manager,
                   std::shared_ptr<WhiskerWidgetState> state,
                   QWidget * parent = nullptr);

    /**
     * @brief Legacy constructor without state (backward compatible)
     * @deprecated Use the constructor with WhiskerWidgetState instead
     */
    Whisker_Widget(std::shared_ptr<DataManager> data_manager,
                   QWidget * parent = nullptr);

    ~Whisker_Widget() override;

    void openWidget();// Call

    /**
     * @brief Connect this widget to the application keymap for Trace (T) and related actions
     * @param manager Non-owning KeymapManager; no-op if null
     */
    void setKeymapManager(KeymapSystem::KeymapManager * manager);

    /**
     * @brief Attach the session CommandDispatcher used when clearing LineData frames.
     * @param dispatcher Non-owning pointer to CommandDispatcher (may be nullptr).
     */
    void setCommandDispatcher(commands::CommandDispatcher * dispatcher) noexcept {
        _command_dispatcher = dispatcher;
    }

protected:
    void closeEvent(QCloseEvent * event) override;

private:
    std::shared_ptr<whisker::WhiskerTracker> _wt;
    std::shared_ptr<DataManager> _data_manager;
    commands::CommandDispatcher * _command_dispatcher{nullptr};
    int _data_manager_observer_id{-1};         ///< DataManager observer callback ID for cleanup
    std::shared_ptr<WhiskerWidgetState> _state;// EditorState for serialization

    int _selected_whisker{0};

    float _linking_tolerance{20.0f};

    QPointer<Janelia_Config> _janelia_config_widget;

    enum Face_Orientation {
        Facing_Top,
        Facing_Bottom,
        Facing_Left,
        Facing_Right
    };

    Face_Orientation _face_orientation{Facing_Top};

    int _num_whisker_to_track{0};

    int _clip_length{0};

    int _current_whisker{0};

    bool _auto_dl{false};

    int _whisker_pad_callback_id{-1};

    std::string _current_whisker_pad_key;                 // Current selected PointData key for whisker pad
    Point2D<float> _current_whisker_pad_point{0.0f, 0.0f};// Current whisker pad position

    // Mask mode state
    bool _use_mask_mode{false};
    std::string _selected_mask_key;

    /*
     * DL Model for whisker tracing
     */
    std::unique_ptr<dl::SCM> dl_model;

    Ui::Whisker_Widget * ui;

    KeymapSystem::KeyActionAdapter * _key_adapter{nullptr};

    void _createNewWhisker(std::string const & whisker_group_name, int whisker_id);

    void _traceWhiskers(std::vector<uint8_t> const & image, ImageSize image_size);
    void _traceWhiskersDL(std::vector<uint8_t> image, ImageSize image_size);

    // Whisker pad management methods
    void _populateWhiskerPadCombo();
    void _updateWhiskerPadFromSelection();
    void _updateWhiskerPadLabel();
    void _createNewWhiskerPad();

    // Mask helpers
    void _populateMaskCombo();

    // State management helpers
    void _setupConnections();
    void _initializeFromState();

private slots:
    void _traceButton();
    void _dlTraceButton();
    void _dlAddMemoryButton();

    void _loadJaneliaWhiskers();

    void _changeWhiskerLengthThreshold(double new_threshold);

    void _selectFaceOrientation(int index);

    void _selectNumWhiskersToTrack(int n_whiskers);

    void _openJaneliaConfig();

    void _changeWhiskerClip(int clip_dist);

    void _selectWhisker(int whisker_num);

    // New slots for whisker pad management
    void _onWhiskerPadComboChanged(QString const & text);
    void _onWhiskerPadFrameChanged(int frame);
};

/**
 * @brief Match unlabeled traced whiskers at @p current_time against previous-frame whiskers
 *        and assign them into numbered `<whisker_group_name>_<id>` `LineData` containers.
 *
 * When @p dispatcher is non-null, per-frame clears are routed through `ClearLineDataAtTime`;
 * otherwise clears fall back to direct `LineData::clearAtTime` calls.
 *
 * @param dm Non-owning pointer to DataManager hosting `"unlabeled_whiskers"` and target keys.
 * @param whisker_group_name Prefix used for numbered whisker `LineData` keys.
 * @param num_whisker_to_track Number of tracked whisker identities to match against.
 * @param current_time Frame index in the `"time"` clock to update.
 * @param similarity_threshold Maximum discrete Fréchet distance for whisker matching.
 * @param dispatcher Optional non-owning CommandDispatcher for line-clearing commands (may be nullptr).
 * @pre dm != nullptr
 */
void order_whiskers_by_position(DataManager * dm,
                                std::string const & whisker_group_name,
                                int num_whisker_to_track,
                                TimeFrameIndex current_time,
                                float similarity_threshold,
                                commands::CommandDispatcher * dispatcher = nullptr);

/**
 * @brief Write traced whisker polylines at @p current_time into `"unlabeled_whiskers"` and
 *        optionally order them into tracked whisker containers.
 *
 * When @p dispatcher is non-null, per-frame clears are routed through `ClearLineDataAtTime`;
 * otherwise clears fall back to direct `LineData::clearAtTime` calls.
 *
 * @param dm Non-owning pointer to DataManager hosting `"unlabeled_whiskers"` and target keys.
 * @param whiskers Traced polylines to store at @p current_time.
 * @param whisker_group_name Prefix used for numbered whisker `LineData` keys.
 * @param num_whisker_to_track Number of tracked whisker identities (`> 0` triggers ordering).
 * @param current_time Frame index in the `"time"` clock to update.
 * @param similarity_threshold Maximum discrete Fréchet distance passed to `order_whiskers_by_position`.
 * @param dispatcher Optional non-owning CommandDispatcher for line-clearing commands (may be nullptr).
 * @pre dm != nullptr
 */
void add_whiskers_to_data_manager(
        DataManager * dm,
        std::vector<Line2D> & whiskers,
        std::string const & whisker_group_name,
        int num_whisker_to_track,
        TimeFrameIndex current_time,
        float similarity_threshold,
        commands::CommandDispatcher * dispatcher = nullptr);

void clip_whisker(Line2D & line, int clip_length);


#endif// WHISKER_WIDGET_HPP

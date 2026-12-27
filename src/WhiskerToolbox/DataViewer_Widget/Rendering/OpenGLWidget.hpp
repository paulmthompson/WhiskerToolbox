#ifndef OPENGLWIDGET_HPP
#define OPENGLWIDGET_HPP

/**
 * @file OpenGLWidget.hpp
 * @brief OpenGL-based time-series data visualization widget
 * 
 * @section Architecture
 * 
 * This widget uses a layered architecture separating data, layout, and rendering:
 * 
 * **Layer 1: Data Storage**
 * - Series data stored in typed maps (_analog_series, _digital_event_series, _digital_interval_series)
 * - Each series has associated DisplayOptions controlling appearance and layout
 * 
 * **Layer 2: View State (CorePlotting::ViewStateData)**
 * - X-axis: TimeRange with bounds-aware scrolling/zooming
 * - Y-axis: y_min/y_max viewport bounds + vertical_pan_offset
 * - Global scaling: global_zoom and global_vertical_scale applied to all series
 * 
 * **Layer 3: Layout (CorePlotting::LayoutEngine)**
 * - Computes vertical positioning for all series via StackedLayoutStrategy
 * - Produces LayoutResponse used for both rendering and hit testing
 * - Replaces the legacy LayoutCalculator with pure CorePlotting API
 * - Supports spike sorter configuration via series ordering in LayoutRequest
 * 
 * **Layer 4: Rendering (PlottingOpenGL::SceneRenderer)**
 * - Converts series data + layout to RenderableBatch objects
 * - Handles polylines (analog), glyphs (events), rectangles (intervals)
 * - Model/View/Projection matrix computation via CorePlotting functions
 * 
 * **Layer 5: Interaction (RectangleInteractionController, SceneHitTester)**
 * - Unified glyph interaction via IGlyphInteractionController
 * - Interval creation and edge dragging via RectangleInteractionController
 * - Series region queries for tooltips and selection
 * - Coordinate transforms (screen ↔ world ↔ time)
 * 
 * @section Phase49Migration Phase 4.9 Migration Notes
 * 
 * The layout system was unified to use CorePlotting::LayoutEngine exclusively.
 * The legacy LayoutCalculator is no longer used. Key changes:
 * 
 * - _layout_engine replaces _plotting_manager for all layout computation
 * - buildLayoutRequest() creates LayoutRequest from current series state
 * - computeAndApplyLayout() computes layout and updates display options
 * - _cached_layout_response is computed directly by LayoutEngine, no manual rebuild
 * - Spike sorter configuration is applied via series ordering in LayoutRequest
 * 
 * @see CorePlotting/DESIGN.md for full architecture details
 * @see CorePlotting/ROADMAP.md for migration history
 */


#include "Core/DataViewerDiagnostics.hpp"
#include "Core/DataViewerState.hpp"
#include "Core/TimeSeriesDataStore.hpp"
#include "Interaction/DataViewerCoordinates.hpp"
#include "Interaction/DataViewerInputHandler.hpp"
#include "Interaction/DataViewerInteractionManager.hpp"
#include "Interaction/DataViewerSelectionManager.hpp"
#include "Interaction/DataViewerTooltipController.hpp"
#include "Ordering/ChannelPositionMetadata.hpp"
#include "Ordering/SpikeToAnalogPairingLoader.hpp"

#include "CorePlotting/CoordinateTransform/ViewStateData.hpp"
#include "CorePlotting/Interaction/DataCoordinates.hpp"
#include "CorePlotting/Interaction/IGlyphInteractionController.hpp"
#include "CorePlotting/Interaction/SceneHitTester.hpp"
#include "CorePlotting/Layout/LayoutEngine.hpp"
#include "CorePlotting/Layout/StackedLayoutStrategy.hpp"
#include "PlottingOpenGL/Renderers/AxisRenderer.hpp"
#include "PlottingOpenGL/SceneRenderer.hpp"
#include "PlottingOpenGL/ShaderManager/ShaderManager.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <QMatrix4x4>
#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <QPoint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class AnalogTimeSeries;
class DataManager;
struct NewAnalogTimeSeriesDisplayOptions;
class DigitalEventSeries;
struct NewDigitalEventSeriesDisplayOptions;
class DigitalIntervalSeries;
struct NewDigitalIntervalSeriesDisplayOptions;
class QEvent;
class QMouseEvent;
class QTimer;

namespace commands {
class CommandDispatcher;
}// namespace commands

namespace CorePlotting {
class SceneBuilder;
}

/**
 * @brief Cached rendering and hit-testing state
 * 
 * Groups scene caching for efficient rendering and spatial queries.
 */
struct SceneCacheState {
    CorePlotting::RenderableScene scene;
    CorePlotting::LayoutResponse layout_response;
    std::map<size_t, std::string> rectangle_batch_key_map;// interval series keys
    std::map<size_t, std::string> glyph_batch_key_map;    // event series keys
    bool scene_dirty{true};                               // True when scene needs rebuild
    bool layout_response_dirty{true};                     // True when layout needs recompute

    /// Tracks which series have been built into the current scene.
    /// Accumulates across additive rebuilds (pan reveals new series).
    /// Cleared only on full data changes (time window, layout config, global y scale).
    std::unordered_set<std::string> series_in_scene;
};

/**
 * @brief OpenGL resource state
 * 
 * Groups OpenGL lifecycle resources including matrices.
 */
struct OpenGLResourceState {
    QMatrix4x4 proj;// Projection matrix (identity default)
    QMatrix4x4 view;// View matrix (identity default)
    bool initialized{false};
    QMetaObject::Connection ctx_about_to_be_destroyed_conn;
    ShaderSourceType shader_source_type{ShaderSourceType::Resource};
};

// Use InteractionMode from DataViewer namespace
using DataViewer::InteractionMode;

//class OpenGLWidget : public QOpenGLWidget, protected QOpenGLFunctions_4_1_Core {
class OpenGLWidget : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT

public:
    explicit OpenGLWidget(QWidget * parent = nullptr);

    ~OpenGLWidget() override;

    void addAnalogTimeSeries(
            std::string const & key,
            std::shared_ptr<AnalogTimeSeries> series,
            std::string const & color = "");
    void removeAnalogTimeSeries(std::string const & key);
    void addDigitalEventSeries(
            std::string const & key,
            std::shared_ptr<DigitalEventSeries> series,
            std::string const & color = "");
    void removeDigitalEventSeries(std::string const & key);
    void addDigitalIntervalSeries(
            std::string const & key,
            std::shared_ptr<DigitalIntervalSeries> series,
            std::string const & color = "");
    void removeDigitalIntervalSeries(std::string const & key);
    void clearSeries();

    /**
     * @brief Set the DataViewerState for this widget
     * 
     * The state manages all serializable settings including view state,
     * theme, grid settings, and per-series display options. The UI modifies
     * the state directly; OpenGLWidget reacts to state changes via signals.
     * 
     * @param state Shared pointer to the state object
     */
    void setState(std::shared_ptr<DataViewerState> state);

    /**
     * @brief Attach the DataManager used for interactive commands and `DerivedPropertyCache` queries.
     * @param data_manager Shared DataManager (may be nullptr when detached/standalone).
     */
    void setDataManager(std::shared_ptr<DataManager> data_manager);

    /**
     * @brief Attach the session CommandDispatcher for interactive interval creation and modification.
     * @param dispatcher Non-owning pointer to CommandDispatcher (may be nullptr).
     */
    void setCommandDispatcher(commands::CommandDispatcher * dispatcher) noexcept {
        _command_dispatcher = dispatcher;
    }

    /**
     * @brief Get the current DataViewerState as shared_ptr
     * @return Shared pointer to the state object
     */
    [[nodiscard]] std::shared_ptr<DataViewerState> stateShared() const { return _state; }

    // ========================================================================
    // EntityId-based Selection API (preferred for new code)
    // ========================================================================

    /**
     * @brief Select an entity by its EntityId
     * 
     * Adds the entity to the selection set. Use with Ctrl+click for multi-select.
     * 
     * @param id EntityId to select
     */
    void selectEntity(EntityId id);

    /**
     * @brief Deselect an entity by its EntityId
     * @param id EntityId to deselect
     */
    void deselectEntity(EntityId id);

    /**
     * @brief Toggle selection state of an entity
     * @param id EntityId to toggle
     */
    void toggleEntitySelection(EntityId id);

    /**
     * @brief Clear all selected entities
     */
    void clearEntitySelection();

    /**
     * @brief Check if an entity is selected
     * @param id EntityId to check
     * @return true if the entity is in the selection set
     */
    [[nodiscard]] bool isEntitySelected(EntityId id) const;

    /**
     * @brief Get all selected entities
     * @return Const reference to the selection set
     */
    [[nodiscard]] std::unordered_set<EntityId> const & getSelectedEntities() const;

    // ========================================================================
    // Unified Interaction Mode API
    // ========================================================================

    /**
     * @brief Set the current interaction mode
     * 
     * Changes how mouse events are interpreted. When switching modes,
     * any active interaction is cancelled.
     * 
     * @param mode The new interaction mode
     */
    void setInteractionMode(InteractionMode mode);

    /**
     * @brief Get the current interaction mode
     */
    [[nodiscard]] InteractionMode interactionMode() const;

    /**
     * @brief Check if any interaction is currently active
     * 
     * Returns true if the widget is in the middle of creating or modifying
     * a glyph (interval, line, etc.).
     */
    [[nodiscard]] bool isInteractionActive() const;

    /**
     * @brief Cancel any active interaction
     * 
     * Resets to Normal mode without committing any changes.
     */
    void cancelActiveInteraction();

    // Accessors for SVG export and external queries
    /**
     * @brief Get the current view state
     * @return Reference to CorePlotting::ViewStateData with current state
     */
    [[nodiscard]] CorePlotting::ViewStateData const & getViewState() const;

    [[nodiscard]] std::string getBackgroundColor() const;
    [[nodiscard]] std::shared_ptr<TimeFrame> getMasterTimeFrame() const { return _master_time_frame; }
    [[nodiscard]] auto const & getAnalogSeriesMap() const { return _data_store->analogSeries(); }
    [[nodiscard]] auto const & getDigitalEventSeriesMap() const { return _data_store->eventSeries(); }
    [[nodiscard]] auto const & getDigitalIntervalSeriesMap() const { return _data_store->intervalSeries(); }

    /// Compute max individual std_dev across a group of loaded analog series keys.
    [[nodiscard]] float computeGroupMaxStdDev(std::vector<std::string> const & keys) const;

    /// Apply a unified group std_dev scaling override across loaded analog series keys.
    void applyGroupStdDev(std::vector<std::string> const & keys, float group_std_dev);

    /// Revert loaded analog series keys back to their individual std_dev scaling.
    void revertToIndividualScaling(std::vector<std::string> const & keys);

    /// Refresh cached intrinsic moments for a loaded analog series from `DerivedPropertyCache`.
    void refreshAnalogIntrinsicProperties(std::string const & key);

    /**
     * @brief Set the master time frame used for X-axis coordinates
     * 
     * The master time frame defines the coordinate system for the X-axis display.
     * Individual data series may have different time frames that need to be
     * converted to/from the master time frame for proper synchronization.
     * 
     * Also initializes the TimeRange bounds from the TimeFrame extent.
     * 
     * @param master_time_frame Shared pointer to the master time frame
     */
    void setMasterTimeFrame(std::shared_ptr<TimeFrame> const & master_time_frame);

    /**
     * @brief Load spike sorter configuration for a group of analog series
     * 
     * Applies custom ordering to analog series within a group based on
     * physical electrode positions from spike sorting software.
     * Series are ordered by Y position (ascending) for vertical stacking.
     * 
     * @param group_name Group identifier (series keys should be "groupname_N")
     * @param positions Vector of channel positions for ordering
     * @param key_one_based true when series key suffixes are 1-based (e.g. "voltage_1" = first channel)
     */
    void loadSpikeSorterConfiguration(std::string const & group_name,
                                      std::vector<ChannelPosition> const & positions,
                                      bool key_one_based = true,
                                      std::vector<std::string> group_keys = {});

    /**
     * @brief Clear spike sorter configuration for a group
     * @param group_name Group identifier to clear
     */
    void clearSpikeSorterConfiguration(std::string const & group_name);

    /**
     * @brief Apply lane placement overrides based on spike-to-analog pairings.
     *
     * For each pairing in @p pairings, locates the digital series key
     * (@p digital_group + "_" + (digital_channel + 1)) and the analog series key
     * (@p analog_group + "_" + (analog_channel + 1)) that are currently registered
     * in the data store.
     *
     * The placement policy applied is controlled by @p mode:
     * - **AdjacentBelow**: the digital series is inserted in its own auto-lane
     *   immediately below the analog series' lane.
     * - **AdjacentAbove**: the digital series is inserted immediately above.
     * - **Overlay**: the digital series shares the analog series' @c lane_id
     *   (with @c overlay_mode set to @c Overlay).
     *
     * The current visual order of all displayed series is read from
     * @c _multi_lane_axis_state->lanes() to determine insertion positions.
     * New @c lane_order values are assigned with the same @c (N - i) * 10
     * formula used throughout the ordering system.
     *
     * @pre @p pairings must not be empty; zero-length pairings are no-ops.
     * @param digital_group Group prefix for digital (spike) series (e.g. "spikes")
     * @param analog_group  Group prefix for analog (LFP) series (e.g. "voltage")
     * @param pairings      Parsed pairings from @c parseSpikeToAnalogCSV
     * @param mode          Lane placement policy
     * @param config        Parse config; the @c digital_key_one_based and
     *                      @c analog_key_one_based fields control how the numeric
     *                      suffix in series key names is interpreted when building
     *                      the channel-to-key lookup maps.
     * @param overlay_render_digital_events_as_boxes If true and @p mode is Overlay,
     *        set each affected digital event series' @c glyph_shape to Box in state.
     */
    void loadSpikeToAnalogPairing(std::string const & digital_group,
                                  std::string const & analog_group,
                                  std::vector<SpikeToAnalogPairing> const & pairings,
                                  SpikeToAnalogPlacementMode mode,
                                  SpikeToAnalogParseConfig const & config = SpikeToAnalogParseConfig{},
                                  bool overlay_render_digital_events_as_boxes = false);

    [[nodiscard]] std::pair<int, int> getCanvasSize() const {
        return std::make_pair(width(), height());
    }

    // ========================================================================
    // Developer Overlay Controls
    // ========================================================================

    /// Enable/disable lane boundary overlay lines
    void setOverlayLaneBoundaries(bool enabled);
    /// Enable/disable series origin marker overlay
    void setOverlayOriginMarkers(bool enabled);
    /// Enable/disable cursor crosshair overlay
    void setOverlayCrosshair(bool enabled);

    /**
     * @brief Collect a snapshot of layout and rendering diagnostics
     *
     * Returns a lightweight struct summarising per-lane transforms, rendering
     * batch counts, and on-screen status without exposing internal data structures.
     *
     * @return DataViewerDiagnostics populated from current cache state
     */
    [[nodiscard]] DataViewerDiagnostics getDiagnostics() const;

    [[nodiscard]] bool isLayoutDirty() const {
        return _cache_state.layout_response_dirty;
    }

    /**
     * @brief Flush pending CPU layout computation if dirty
     *
     * Safe to call from const accessors and synchronous queries (coordinate
     * transforms, hit testing, diagnostics, SVG export) even before an OpenGL
     * context or X11 Expose event exists. No-op when layout is already clean.
     */
    void ensureLayoutCurrent() const;

    /**
     * @brief Get the cached layout response
     *
     * Flushes any pending layout computation on demand and returns the current
     * layout response. Used by DataViewer_Widget to extract lane descriptors
     * for the MultiLaneVerticalAxisWidget.
     *
     * @return Const reference to the cached LayoutResponse
     */
    [[nodiscard]] CorePlotting::LayoutResponse const & layoutResponse() const {
        ensureLayoutCurrent();
        assert(!_cache_state.layout_response_dirty &&
               "OpenGLWidget::layoutResponse() read while layout_response_dirty is true");
        return _cache_state.layout_response;
    }

    // Coordinate conversion methods
    [[nodiscard]] float canvasXToTime(float canvas_x) const;
    [[nodiscard]] float canvasYToAnalogValue(float canvas_y, std::string const & series_key) const;

    /**
     * @brief Find the series under the mouse cursor
     * 
     * Checks analog series and digital event series (in stacked mode) to determine
     * which series is under the given canvas coordinates. Used by tooltip controller,
     * input handler, and wheel modifier chords for series identification.
     * 
     * @param canvas_x X coordinate in canvas pixels
     * @param canvas_y Y coordinate in canvas pixels
     * @return Optional pair containing series type ("Analog", "Event", "Interval") and series key,
     *         or nullopt if no series is under the cursor
     */
    [[nodiscard]] std::optional<std::pair<std::string, std::string>> findSeriesAtPosition(float canvas_x, float canvas_y) const;

    // State access for display options (use these instead of deprecated getXxxConfig methods)
    [[nodiscard]] DataViewerState * state() { return _state.get(); }
    [[nodiscard]] DataViewerState const * state() const { return _state.get(); }

public slots:
    void updateCanvas();
    void updateCanvas(TimeFrameIndex time);

    /**
     * @brief Set or clear the lane drag overlay drawn on top of the GL canvas
     *
     * Called by DataViewer_Widget when MultiLaneVerticalAxisWidget emits
     * laneDragOverlayChanged. Triggers an immediate repaint.
     *
     * @param active       True while a drag is in progress
     * @param lane_center  NDC Y center of the lane being dragged
     * @param lane_extent  NDC Y height of the dragged lane
     * @param marker_ndc_y NDC Y of the horizontal insertion-line marker
     */
    void setLaneDragOverlay(bool active, float lane_center, float lane_extent, float marker_ndc_y);

signals:
    void mouseHover(float time_coordinate, float canvas_y, QString const & series_info);
    void mouseClick(float time_coordinate, float canvas_y, QString const & series_info);

    /**
     * @brief Emitted when an entity is selected or deselected
     * @param entity_id The EntityId that was selected/deselected
     * @param is_selected true if selected, false if deselected
     */
    void entitySelectionChanged(EntityId entity_id, bool is_selected);

    /**
     * @brief Emitted when the interaction mode changes
     * @param mode The new interaction mode
     */
    void interactionModeChanged(InteractionMode mode);

    /**
     * @brief Emitted when an interaction completes successfully
     * 
     * The DataCoordinates contain all information needed to update the DataManager.
     * Connect to this signal to handle the result of interactive operations.
     * 
     * @param coords The data coordinates resulting from the interaction
     */
    void interactionCompleted(CorePlotting::Interaction::DataCoordinates const & coords);

    /**
     * @brief Emitted whenever the CPU layout response is recomputed
     *
     * Fired independently of OpenGL paintGL(), keeping lane axis descriptors
     * and visible-lane counts synchronized even before widget exposure and
     * avoiding redundant lane updates during X-only timeline scrolling.
     */
    void layoutUpdated();

    /**
     * @brief Emitted after the renderable scene is rebuilt
     *
     * The debug panel connects to this to refresh the lane table and rendering
     * statistics.  Only emitted when the scene is actually reconstructed (i.e.
     * when layout was dirty), not on every repaint.
     */
    void sceneRebuilt();

    /**
     * @brief Emitted after paintGL() completes
     *
     * Used by the debug panel to refresh live performance timing statistics.
     */
    void frameRendered();

protected:
    void initializeGL() override;
    void paintGL() override;

    void resizeGL(int w, int h) override;

    void cleanup();

    void mousePressEvent(QMouseEvent * event) override;
    void mouseMoveEvent(QMouseEvent * event) override;
    void mouseReleaseEvent(QMouseEvent * event) override;
    void mouseDoubleClickEvent(QMouseEvent * event) override;
    void leaveEvent(QEvent * event) override;

private:
    void drawAxis();
    void drawGridLines();

    /**
     * @brief Draw the preview from the active glyph controller
     * 
     * If _glyph_controller is active, renders its preview using the
     * SceneRenderer's PreviewRenderer. Used for interval creation,
     * line selection, and other interactive glyph operations.
     */
    void drawInteractionPreview();

    /**
     * @brief Draw developer-mode diagnostic overlays via QPainter
     *
     * Called at the end of paintGL() when developer_mode is enabled.
     * Draws lane boundaries, origin markers, and cursor crosshair
     * on top of the GL canvas.
     */
    void drawDeveloperOverlays();
    void drawDeveloperHUD(QPainter & painter);
    void drawLaneBoundaries(QPainter & painter);
    void drawOriginMarkers(QPainter & painter);
    void drawCursorCrosshair(QPainter & painter);

    /**
     * @brief Draw the lane drag-and-drop overlay via QPainter on top of GL
     *
     * Draws a translucent highlight rectangle over the dragged lane and a
     * bright horizontal insertion-line at the target drop position.
     * No-op when _drag_overlay.active is false.
     */
    void drawLaneDragOverlay();

    /**
     * @brief Handle completed interaction and update DataManager
     * 
     * Handles both interval creation and modification. Converts the
     * DataCoordinates to series-native time frame and updates the data.
     * 
     * @param coords The data coordinates from the completed interaction
     */
    void handleInteractionCompleted(CorePlotting::Interaction::DataCoordinates const & coords);

    // New SceneRenderer-based rendering methods
    /**
     * @brief Render all series using the PlottingOpenGL SceneRenderer.
     * 
     * Uses SceneBuilder to construct a RenderableScene and uploads it
     * to SceneRenderer for rendering. The batch key maps from SceneBuilder
     * are preserved for hit testing.
     */
    void renderWithSceneRenderer();

    /**
     * @brief Add batches for all visible analog series to the scene builder.
     * @param builder The SceneBuilder to add batches to
     */
    void addAnalogBatchesToBuilder(CorePlotting::SceneBuilder & builder);

    /**
     * @brief Add batches for all visible digital event series to the scene builder.
     * @param builder The SceneBuilder to add batches to
     */
    void addEventBatchesToBuilder(CorePlotting::SceneBuilder & builder);

    /**
     * @brief Add batches for all visible digital interval series to the scene builder.
     * @param builder The SceneBuilder to add batches to
     */
    void addIntervalBatchesToBuilder(CorePlotting::SceneBuilder & builder);

    /// Centralized storage for all time series data
    std::unique_ptr<DataViewer::TimeSeriesDataStore> _data_store;

    /// Optional DataManager and CommandDispatcher for routing interval edits
    std::shared_ptr<DataManager> _data_manager;
    commands::CommandDispatcher * _command_dispatcher{nullptr};

    /// Serializable state (view, theme, grid, per-series options)
    /// Source of truth for all user-configurable settings
    std::shared_ptr<DataViewerState> _state;

    TimeFrameIndex _time{0};

    /// OpenGL resources: shader, buffers, matrices
    OpenGLResourceState _gl_state;

    /// Cached scene and layout for rendering/hit testing
    SceneCacheState _cache_state;

    /// Cumulative count of scene rebuilds (for diagnostics)
    int _scene_rebuild_count{0};

    /// High-resolution performance metrics for diagnostics panel and HUD
    PerformanceMetrics _perf_metrics;
    std::chrono::high_resolution_clock::time_point _last_paint_time;

    // ========================================================================
    // Input, Interaction, Selection, and Tooltip Handlers
    // (Extracted from widget for cleaner separation of concerns)
    // ========================================================================

    /// Handles mouse events and emits semantic signals
    std::unique_ptr<DataViewer::DataViewerInputHandler> _input_handler;

    /// Manages interaction state machine for interval creation/modification
    std::unique_ptr<DataViewer::DataViewerInteractionManager> _interaction_manager;

    /// Manages entity selection state (multi-select supported)
    std::unique_ptr<DataViewer::DataViewerSelectionManager> _selection_manager;

    /// Manages tooltip display with hover delay
    std::unique_ptr<DataViewer::DataViewerTooltipController> _tooltip_controller;

    // Master time frame for X-axis coordinate system
    std::shared_ptr<TimeFrame> _master_time_frame;

    // Layout engine for coordinate allocation
    // Uses StackedLayoutStrategy for DataViewer-style vertical stacking
    CorePlotting::LayoutEngine _layout_engine{
            std::make_unique<CorePlotting::StackedLayoutStrategy>()};

    // PlottingOpenGL Renderers
    // These use the new CorePlotting RenderableBatch approach for rendering.
    // SceneRenderer coordinates all batch renderers (polylines, glyphs, rectangles).
    std::unique_ptr<PlottingOpenGL::SceneRenderer> _scene_renderer;

    // AxisRenderer for axis lines and grid overlays
    std::unique_ptr<PlottingOpenGL::AxisRenderer> _axis_renderer;

    // The hit tester provides unified hit testing via SceneHitTester
    CorePlotting::SceneHitTester _hit_tester;

    /// Session-only overlay visibility toggles (not serialized)
    struct OverlayToggles {
        bool lane_boundaries = true;
        bool origin_markers = true;
        bool crosshair = true;
    };
    OverlayToggles _overlay_toggles;

    /// State for the lane drag overlay drawn on top of the GL canvas
    struct DragOverlayData {
        bool active{false};
        float lane_center{0.0f}; ///< NDC Y center of the dragged lane
        float lane_extent{0.0f}; ///< NDC Y height of the dragged lane
        float marker_ndc_y{0.0f};///< NDC Y of the insertion-line marker
    };
    DragOverlayData _drag_overlay;

    /// Last known mouse position for crosshair overlay
    QPoint _last_mouse_pos;

    /**
     * @brief Build a LayoutRequest from current series state
     * 
     * Creates a LayoutRequest with all visible series, applying spike sorter
     * configuration for custom ordering when present.
     * 
     * @return LayoutRequest ready for LayoutEngine::compute()
     */
    [[nodiscard]] CorePlotting::LayoutRequest buildLayoutRequest() const;

    /**
     * @brief Compute layout and apply results to display options
     * 
     * Recomputes _cached_layout_response using LayoutEngine and updates
     * all series display_options->layout fields with computed positions.
     * Called automatically when _layout_response_dirty is true.
     */
    void computeAndApplyLayout();
    void connectStateSignals();
    void markLayoutDirty();

    /// True while a single-shot event-loop flush of layout_response_dirty is pending
    bool _layout_flush_scheduled{false};

    /**
     * @brief Rebuild the renderable scene from current data and state
     * 
     * Builds all series batches, constructs the RenderableScene with spatial
     * index, and uploads to the SceneRenderer. Only called when scene_dirty.
     */
    void rebuildScene();

    /**
     * @brief Check if any enabled, viewport-visible series is not yet in the scene
     *
     * Compares the current viewport-visible series (from layout + options) against
     * the cumulative @c series_in_scene set. Returns true if at least one series
     * needs to be added, triggering an additive scene rebuild.
     */
    [[nodiscard]] bool hasNewVisibleSeries() const;

    /**
     * @brief Update cached projection and view matrices from current state
     * 
     * Called when view state changes (Y bounds, pan, zoom). Does NOT
     * trigger scene rebuild — only updates the MVP matrices used for rendering.
     */
    void updateMatrices();

    // === Cached view state for dirty detection ===
    CorePlotting::ViewStateData _cached_view_state;
    int64_t _previous_time_start{0};
    int64_t _previous_time_end{1000};
    float _cached_global_y_scale{1.0f};
    glm::mat4 _cached_projection_matrix{1.0f};
    glm::mat4 _cached_view_matrix{1.0f};
};

#endif//OPENGLWIDGET_HPP

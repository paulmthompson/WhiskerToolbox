#ifndef DATAVIEWER_STATE_DATA_HPP
#define DATAVIEWER_STATE_DATA_HPP

/**
 * @file DataViewerStateData.hpp
 * @brief Comprehensive serializable state data structure for DataViewer_Widget
 * 
 * This file defines the full state structure that DataViewerState serializes to JSON
 * using reflect-cpp. It captures all persistent state needed for workspace save/restore:
 * 
 * - Display options for all series types (analog, digital events, digital intervals)
 * - View state (time window, Y bounds, zoom, pan)
 * - Theme and grid settings
 * - UI preferences
 * - Active interaction mode
 * 
 * ## Design Principles
 * 
 * 1. **Separation of concerns** - Only user-configurable options are stored here.
 *    Computed state (layout transforms, data caches) stays in TimeSeriesDataStore.
 * 2. **Nested objects for clarity** - Top-level structure uses nested objects for
 *    clear JSON organization
 * 3. **Native enum serialization** - Enums serialize as strings automatically
 * 4. **No Qt types** - All Qt types converted to std equivalents (QString → std::string)
 * 5. **Transient state excluded** - Hover positions, drag state, preview flags NOT included
 * 
 * ## Example JSON Output
 * 
 * ```json
 * {
 *   "instance_id": "abc123",
 *   "display_name": "Data Viewer",
 *   "view": {
 *     "time_start": 0,
 *     "time_end": 10000,
 *     "y_min": -1.0,
 *     "y_max": 1.0,
 *     "global_y_scale": 1.5
 *   },
 *   "theme": {
 *     "theme": "Dark",
 *     "background_color": "#000000"
 *   },
 *   "analog_options": {
 *     "channel_1": { "hex_color": "#0000ff", "is_visible": true }
 *   }
 * }
 * ```
 * 
 * @see DataViewerState for the Qt wrapper class
 * @see TimeSeriesDataStore for runtime data storage
 */

#include "CorePlotting/CoordinateTransform/ViewStateData.hpp"
#include "CorePlotting/DataTypes/SeriesStyle.hpp"

#include <rfl/Flatten.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// ==================== Per-Series Display Options ====================

/**
 * @brief Gap handling mode for analog series
 * 
 * Serializes as "AlwaysConnect", "DetectGaps", or "ShowMarkers" automatically.
 */
enum class AnalogGapHandlingMode {
    AlwaysConnect,///< Always connect points (default)
    DetectGaps,   ///< Break lines when gaps exceed threshold
    ShowMarkers   ///< Show individual markers instead of lines
};

/**
 * @brief Serializable display options for analog time series
 * 
 * Contains only user-configurable options. Layout transforms and data caches
 * are computed at runtime and stored in TimeSeriesDataStore.
 */
struct AnalogSeriesOptionsData {
    rfl::Flatten<CorePlotting::SeriesStyle> style;///< Visual style (flattened in JSON)

    // Analog-specific user settings
    float user_scale_factor = 1.0f;///< User-controlled amplitude scaling
    float y_offset = 0.0f;         ///< User-controlled vertical offset

    // Gap handling
    AnalogGapHandlingMode gap_handling = AnalogGapHandlingMode::AlwaysConnect;
    bool enable_gap_detection = false;   ///< Enable automatic gap detection
    bool auto_gap_threshold = true;      ///< Derive ClockTicks threshold from TimeFrame nominal cadence
    std::int64_t gap_threshold_ticks = 0;///< Explicit ClockTicks threshold when !auto_gap_threshold
    double gap_cadence_multiplier = 1.5; ///< Multiplier over nominal_step_ticks in auto mode

    /// When true, analog polylines are min–max decimated to ~viewport resolution before GPU/SVG.
    bool enable_min_max_line_decimation = false;

    // Convenience accessors for style fields
    [[nodiscard]] std::string const & hex_color() const { return style.get().hex_color; }
    [[nodiscard]] float get_alpha() const { return style.get().alpha; }
    [[nodiscard]] float get_line_thickness() const { return style.get().line_thickness; }
    [[nodiscard]] bool get_is_visible() const { return style.get().is_visible; }

    std::string & hex_color() { return style.get().hex_color; }
    float & alpha() { return style.get().alpha; }
    float & line_thickness() { return style.get().line_thickness; }
    bool & is_visible() { return style.get().is_visible; }
};

/**
 * @brief Plotting mode for digital event series
 * 
 * Serializes as "FullCanvas" or "Stacked" automatically.
 */
enum class EventPlottingModeData {
    FullCanvas,///< Events extend full canvas height
    Stacked    ///< Events allocated portion of canvas
};

/**
 * @brief Visual glyph shape for digital event markers in data coordinates / screen space
 *
 * Serializes as "Tick", "TopLine", or "Box" automatically. Used by the renderer to choose
 * the event pipeline (tick/top line vs. data-width box overlay).
 */
enum class EventGlyphShapeData {
    Tick,   ///< Standard vertical line at the event time
    TopLine,///< Horizontal line at the top of the lane (screen-space extent)
    Box     ///< Filled or outlined box; X extent is box_width_ticks in data coordinates
};

/**
 * @brief Serializable display options for digital event series
 */
struct DigitalEventSeriesOptionsData {
    rfl::Flatten<CorePlotting::SeriesStyle> style;///< Visual style (flattened in JSON)

    // Event-specific settings
    EventPlottingModeData plotting_mode = EventPlottingModeData::FullCanvas;
    EventGlyphShapeData glyph_shape = EventGlyphShapeData::Tick;///< Marker shape for events
    int box_width_ticks = 10;                                   ///< Box extent along the time axis in ticks (EventGlyphShapeData::Box only)
    float vertical_spacing = 0.1f;                              ///< Vertical spacing for stacked mode
    float event_height = 0.05f;                                 ///< Height of individual events
    float margin_factor = 0.95f;                                ///< Margin factor (0.95 = 95% of allocated space)

    // Convenience accessors for style fields
    [[nodiscard]] std::string const & hex_color() const { return style.get().hex_color; }
    [[nodiscard]] float get_alpha() const { return style.get().alpha; }
    [[nodiscard]] float get_line_thickness() const { return style.get().line_thickness; }
    [[nodiscard]] bool get_is_visible() const { return style.get().is_visible; }

    std::string & hex_color() { return style.get().hex_color; }
    float & alpha() { return style.get().alpha; }
    float & line_thickness() { return style.get().line_thickness; }
    bool & is_visible() { return style.get().is_visible; }
};

/**
 * @brief Serializable display options for digital interval series
 */
struct DigitalIntervalSeriesOptionsData {
    rfl::Flatten<CorePlotting::SeriesStyle> style;///< Visual style (flattened in JSON)

    // Interval-specific settings
    /// When true, intervals span the full viewport height (overlay). When false, each series
    /// participates in lane stacking; rectangles fill the lane vertically and use each interval's
    /// start/end times horizontally (same geometry as event boxes, with data-driven width).
    bool extend_full_canvas = true;
    /// Lane inset for rectangle height (same role as DigitalEventSeriesOptionsData::margin_factor).
    /// Not modified by auto-fill canvas; reserved for future per-series UI (global layout margin is separate).
    float margin_factor = 0.95f;
    float interval_height = 1.0f;///< Reserved for optional fractional lane fill (not yet used in GPU path)

    // Convenience accessors for style fields
    [[nodiscard]] std::string const & hex_color() const { return style.get().hex_color; }
    [[nodiscard]] float get_alpha() const { return style.get().alpha; }
    [[nodiscard]] float get_line_thickness() const { return style.get().line_thickness; }
    [[nodiscard]] bool get_is_visible() const { return style.get().is_visible; }

    std::string & hex_color() { return style.get().hex_color; }
    float & alpha() { return style.get().alpha; }
    float & line_thickness() { return style.get().line_thickness; }
    bool & is_visible() { return style.get().is_visible; }
};

// ==================== Theme State ====================

/**
 * @brief Visual theme for the DataViewer
 * 
 * Serializes as "Dark" or "Light" automatically.
 */
enum class DataViewerTheme {
    Dark,///< Dark background, light text/axes
    Light///< Light background, dark text/axes
};

/**
 * @brief Theme and color settings
 */
struct DataViewerThemeState {
    DataViewerTheme theme = DataViewerTheme::Dark;
    std::string background_color = "#000000";///< Background color in hex
    std::string axis_color = "#FFFFFF";      ///< Axis/text color in hex
};

// ==================== Grid State ====================

/**
 * @brief Grid overlay configuration
 */
struct DataViewerGridState {
    bool enabled = false;///< Whether grid lines are visible
    int spacing = 100;   ///< Grid spacing in time units
};

// ==================== UI Preferences ====================

/**
 * @brief Zoom scaling mode
 * 
 * Serializes as "Fixed" or "Adaptive" automatically.
 */
enum class DataViewerZoomScalingMode {
    Fixed,  ///< Fixed zoom factor
    Adaptive///< Zoom factor scales with current zoom level
};

/**
 * @brief UI layout and behavior preferences
 */
struct DataViewerUIPreferences {
    DataViewerZoomScalingMode zoom_scaling_mode = DataViewerZoomScalingMode::Adaptive;
    bool properties_panel_collapsed = false;
    bool developer_mode = false;///< Toggle developer diagnostics panel and on-canvas overlays
    // Note: splitter sizes not serialized (Qt-specific, layout-dependent)
};

// ==================== Layout Config ====================

/**
 * @brief Configurable layout parameters for stacked series
 *
 * Controls the margin between adjacent lanes. Series divide the viewport
 * equally (FitToViewport); Y viewport zoom and pan handle navigation.
 */
struct DataViewerLayoutConfig {
    float margin_factor = 0.8f;///< Fraction of allocated lane height used for data (0..1]
};

// ==================== Mixed-Lane Overrides ====================

/**
 * @brief Overlay behavior hint for mixed-lane rendering
 */
enum class LaneOverlayMode {
    Auto,   ///< Let renderer/layout decide overlay behavior
    Overlay,///< Force overlay behavior within the target lane
    Separate///< Keep series visually separated even if lane is shared
};

/**
 * @brief Per-series lane placement override
 *
 * An empty lane_id means the series falls back to legacy auto-lane behavior.
 */
struct SeriesLaneOverrideData {
    std::string lane_id;                                 ///< Target lane identifier; empty means legacy auto lane
    std::optional<int> lane_order = std::nullopt;        ///< Optional explicit lane ordering key
    float lane_weight = 1.0f;                            ///< Relative lane height weight (> 0)
    LaneOverlayMode overlay_mode = LaneOverlayMode::Auto;///< Overlay policy for this series
    int overlay_z = 0;                                   ///< Z-order within an overlaid lane
};

/**
 * @brief Lane-level metadata override keyed by lane_id
 */
struct LaneOverrideData {
    std::string display_label;                      ///< Optional custom lane label
    std::optional<float> lane_weight = std::nullopt;///< Optional lane-level weight override (> 0)
};

// ==================== Ordering Constraints ====================

/**
 * @brief Relative ordering constraint for stackable series
 *
 * A valid constraint means the series identified by `above_series_key`
 * must be placed above the series identified by `below_series_key`.
 */
struct StackableOrderingConstraintData {
    std::string above_series_key;///< Series key that should appear above
    std::string below_series_key;///< Series key that should appear below
};

// ==================== Group Scaling State ====================

/**
 * @brief Scaling state for a group of analog series
 * 
 * When unified_scaling is enabled, all series in the group use the same
 * standard deviation for normalization, allowing fair visual comparison
 * of signal amplitudes across channels.
 */
struct GroupScalingState {
    bool unified_scaling = true;///< Use same std_dev for all series in group
    float group_std_dev = 0.0f; ///< Max std_dev across all series in group
};

// ==================== Interaction State ====================

/**
 * @brief Interaction mode for the DataViewer
 * 
 * Serializes as "Normal", "CreateInterval", "ModifyInterval", or "CreateLine".
 */
enum class DataViewerInteractionMode {
    Normal,        ///< Default: pan, select, hover tooltips
    CreateInterval,///< Click-drag to create a new interval
    ModifyInterval,///< Edge dragging to modify existing interval
    CreateLine     ///< Click-drag to draw a selection line
};

/**
 * @brief Current interaction state
 */
struct DataViewerInteractionState {
    DataViewerInteractionMode mode = DataViewerInteractionMode::Normal;
};

// ==================== Main State Structure ====================

/**
 * @brief Complete serializable state for DataViewer_Widget
 * 
 * This struct contains all persistent state that should be saved/restored
 * when serializing a workspace. Transient state (hover positions, active
 * drag operations, vertex caches, etc.) is intentionally excluded.
 * 
 * ## State Categories
 * 
 * | Category | Serialized | Examples |
 * |----------|------------|----------|
 * | Series Options | ✅ Yes | Colors, alpha, visibility, user scale |
 * | View State | ✅ Yes | Time window, Y bounds, zoom |
 * | Theme/Grid | ✅ Yes | Dark/light theme, grid spacing |
 * | UI Preferences | ✅ Yes | Panel state, zoom mode |
 * | Interaction | ✅ Yes | Current tool mode |
 * | Transient State | ❌ No | Vertex caches, layout transforms |
 * 
 * ## Usage
 * 
 * ```cpp
 * DataViewerStateData data;
 * data.view.time_start = 0;
 * data.view.time_end = 10000;
 * data.theme.theme = DataViewerTheme::Dark;
 * 
 * // Add analog series options
 * AnalogSeriesOptionsData opts;
 * opts.hex_color() = "#ff0000";
 * opts.user_scale_factor = 2.0f;
 * data.analog_options["channel_1"] = opts;
 * 
 * // Serialize to JSON
 * auto json = rfl::json::write(data);
 * 
 * // Deserialize from JSON
 * auto result = rfl::json::read<DataViewerStateData>(json);
 * ```
 */
struct DataViewerStateData {
    // === Identity ===
    std::string instance_id;                 ///< Unique instance ID (preserved across serialization)
    std::string display_name = "Data Viewer";///< User-visible name for this widget

    // === View State ===
    CorePlotting::ViewStateData view{
            .x_min = 0.0,
            .x_max = 1000.0,
            .y_min = -1.0,
            .y_max = 1.0,
            .x_zoom = 1.0,
            .y_zoom = 1.0,
            .x_pan = 0.0,
            .y_pan = 0.0};///< Time window (x_min/x_max), Y bounds, zoom/pan

    // === Global Y Scale (data amplitude gain, NOT a view transform) ===
    float global_y_scale = 1.0f;///< Uniform amplitude scale for all series

    // === Theme and Grid ===
    DataViewerThemeState theme;///< Visual theme settings
    DataViewerGridState grid;  ///< Grid overlay settings

    // === UI Preferences ===
    DataViewerUIPreferences ui;///< UI layout preferences

    // === Layout Config ===
    DataViewerLayoutConfig layout;///< Lane sizing configuration

    // === Interaction State ===
    DataViewerInteractionState interaction;///< Current interaction mode

    // === Per-Series Display Options ===
    // Each key is a data key (e.g., "channel_1"), value is the display options.
    // The 'is_visible' field in each options struct indicates if that series is displayed.
    std::map<std::string, AnalogSeriesOptionsData> analog_options;
    std::map<std::string, DigitalEventSeriesOptionsData> event_options;
    std::map<std::string, DigitalIntervalSeriesOptionsData> interval_options;

    // === Mixed-Lane Placement Overrides ===
    // series_lane_overrides: key is series key, value is per-series lane placement metadata.
    // lane_overrides: key is lane_id, value is lane-level metadata and optional lane weight override.
    std::map<std::string, SeriesLaneOverrideData> series_lane_overrides;
    std::map<std::string, LaneOverrideData> lane_overrides;

    // === Stackable Ordering Constraints ===
    // Relative ordering rules for stackable series only.
    // Conflict handling is applied by DataViewerState normalization and
    // ordering policy resolution.
    std::vector<StackableOrderingConstraintData> ordering_constraints;

    // === Group Scaling ===
    // Maps group name (e.g., "voltage") to scaling state.
    // Applied when analog series in a group should share the same std_dev normalization.
    std::map<std::string, GroupScalingState> group_scaling;
};

// ==================== Lane Layout Profile File ====================

/**
 * @brief Load behavior for a saved DataViewer lane profile.
 */
enum class LaneLayoutLoadMode {
    Merge, ///< Add/update series named in the profile without removing unrelated displayed series
    Replace///< Clear displayed series and layout state before applying the profile
};

/**
 * @brief Data object type stored in a lane profile series entry.
 */
enum class LaneLayoutSeriesType {
    Analog,        ///< AnalogTimeSeries
    DigitalEvent,  ///< DigitalEventSeries
    DigitalInterval///< DigitalIntervalSeries
};

/**
 * @brief Relative placement of an event series near a target lane.
 */
enum class LaneLayoutEventPlacement {
    Above, ///< Event gets its own lane immediately above the target lane
    Below, ///< Event gets its own lane immediately below the target lane
    Overlay///< Event shares the target lane band
};

/**
 * @brief One displayed series entry in a saved DataViewer lane profile.
 */
struct LaneLayoutSeriesEntry {
    std::string key;                                                        ///< Series key in DataManager
    LaneLayoutSeriesType type = LaneLayoutSeriesType::Analog;               ///< Expected series type
    std::string color = "#FFFFFF";                                          ///< Hex color string (e.g. "#FF0000")
    bool visible = true;                                                    ///< Whether the series should render after load
    std::optional<EventPlottingModeData> event_plotting_mode = std::nullopt;///< Optional event rendering mode
    std::optional<EventGlyphShapeData> event_glyph_shape = std::nullopt;    ///< Optional event glyph shape
};

/**
 * @brief Stable lane declaration in a saved DataViewer lane profile.
 */
struct LaneLayoutLaneEntry {
    std::string lane_id;                         ///< Stable lane identifier referenced by associations
    std::string display_label;                   ///< Optional axis label override
    std::optional<int> lane_order = std::nullopt;///< Optional explicit order; derived from file order when absent
    float lane_weight = 1.0f;                    ///< Relative lane height weight (> 0)
    std::vector<LaneLayoutSeriesEntry> series;   ///< Series assigned to this lane
};

/**
 * @brief Stable event-to-lane association in a saved DataViewer lane profile.
 *
 * Uses exact DataManager keys so unit labels such as "spikes_11a" do not need
 * to be parsed from the key name.
 */
struct LaneLayoutEventAssociation {
    std::string event_key;                                               ///< DigitalEventSeries key in DataManager
    std::string target_lane_id;                                          ///< Existing lane_id to place relative to
    LaneLayoutEventPlacement placement = LaneLayoutEventPlacement::Above;///< Relative placement policy
    std::string color = "#FF0000";                                       ///< Hex color string used when the series is added
    bool visible = true;                                                 ///< Whether the event series should render after load
    std::optional<EventGlyphShapeData> glyph_shape = std::nullopt;       ///< Optional event glyph shape override
};

/**
 * @brief Versioned DataViewer lane profile for save/load.
 *
 * Captures stable lane identifiers, displayed series membership, and
 * event-to-lane associations. The loader derives concrete lane_order overrides
 * from this profile, so users do not need to calculate absolute lane order when
 * adding newly sorted event series.
 */
struct LaneLayoutFile {
    int version = 2;///< Current schema version
    LaneLayoutLoadMode mode = LaneLayoutLoadMode::Merge;
    std::vector<LaneLayoutLaneEntry> lanes;
    std::vector<LaneLayoutEventAssociation> event_associations;
};

#endif// DATAVIEWER_STATE_DATA_HPP

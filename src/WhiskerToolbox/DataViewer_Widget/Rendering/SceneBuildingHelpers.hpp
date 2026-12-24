#ifndef DATAVIEWER_WIDGET_SCENEBUILDINGHELPERS_HPP
#define DATAVIEWER_WIDGET_SCENEBUILDINGHELPERS_HPP

/**
 * @file SceneBuildingHelpers.hpp
 * @brief Helper functions to convert DataViewer series data into CorePlotting RenderableBatches.
 * 
 * These helpers bridge the gap between the existing OpenGLWidget data storage
 * (AnalogSeriesData, DigitalEventSeriesData, etc.) and the new CorePlotting
 * primitive types (RenderablePolyLineBatch, RenderableGlyphBatch, etc.).
 * 
 * Usage:
 * @code
 *   // Build a polyline batch from analog series
 *   auto batch = buildAnalogSeriesBatch(series, time_frame, time_range, model_params, view_params);
 *   polyline_renderer.uploadData(batch);
 * @endcode
 */

#include "AnalogVertexCache.hpp"
#include "CorePlotting/CoordinateTransform/SeriesMatrices.hpp"
#include "CorePlotting/SceneGraph/RenderablePrimitives.hpp"
#include "TimeFrame/TemporalGapSegmentation.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <vector>

class AnalogTimeSeries;
class DigitalEventSeries;
class DigitalIntervalSeries;
class TimeFrame;
struct AnalogSeriesOptionsData;
struct NewAnalogTimeSeriesDisplayOptions;
struct NewDigitalEventSeriesDisplayOptions;
struct NewDigitalIntervalSeriesDisplayOptions;

namespace DataViewerHelpers {

/**
 * @brief Rendering mode for analog series.
 */
enum class AnalogRenderMode {
    Line,  ///< Render as connected line strip (default)
    Markers///< Render as individual point markers
};

/**
 * @brief Parameters for building an analog series batch.
 */
struct AnalogBatchParams {
    TimeFrameIndex start_time{0};
    TimeFrameIndex end_time{0};
    /// Master-clock absolute time at view left; subtracted from plotted X (see TimeSeriesMapper).
    ClockTicks x_origin_master_absolute_time{0};
    /// Physical `ClockTicks` gap policy (`ignore_gaps = true` connects all samples continuously).
    Neuralyzer::Time::ClockTicksGapSpec gap_spec{.ignore_gaps = true};
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float thickness{1.0f};
    AnalogRenderMode render_mode{AnalogRenderMode::Line};///< How to render the series

    /// Uniform x-axis buckets per line for min–max decimation; @c 0 disables.
    int min_max_decimation_bucket_count{0};
};

/**
 * @brief Translate serialized `AnalogSeriesOptionsData` gap settings into a `ClockTicksGapSpec`.
 */
[[nodiscard]] Neuralyzer::Time::ClockTicksGapSpec makeAnalogGapSpec(
        AnalogSeriesOptionsData const & opts) noexcept;

/**
 * @brief Parameters for building a digital event series batch.
 */
struct EventBatchParams {
    TimeFrameIndex start_time{0};
    TimeFrameIndex end_time{0};
    ClockTicks x_origin_master_absolute_time{0};
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float glyph_size{5.0f};
    CorePlotting::RenderableGlyphBatch::GlyphType glyph_type{
            CorePlotting::RenderableGlyphBatch::GlyphType::Tick};
};

/**
 * @brief Parameters for building a digital interval series batch.
 */
struct IntervalBatchParams {
    TimeFrameIndex start_time{0};
    TimeFrameIndex end_time{0};
    ClockTicks x_origin_master_absolute_time{0};
    glm::vec4 color{1.0f, 1.0f, 1.0f, 0.5f};
};


// ============================================================================
// Batch Building API using pre-composed Model matrices
// ============================================================================
// These functions take a pre-composed glm::mat4 model matrix directly.
// The caller is responsible for computing the model matrix by composing:
//   1. Data normalization (from CorePlotting::NormalizationHelpers)
//   2. Layout positioning (from CorePlotting::LayoutEngine)
//   3. Any user adjustments
// Then calling CorePlotting::createModelMatrix(y_transform) to get the matrix.

/**
 * @brief Build a RenderablePolyLineBatch from an AnalogTimeSeries
 * 
 * Converts the analog data into GPU-ready vertex data. If gap detection is enabled,
 * the batch will contain multiple line segments broken at gaps.
 * 
 * @param series The analog time series data
 * @param master_time_frame The master time frame for coordinate conversion
 * @param params Batch building parameters (time range, gap config, style)
 * @param model_matrix Pre-computed Model matrix
 * @return A batch ready for upload to PolyLineRenderer
 */
CorePlotting::RenderablePolyLineBatch buildAnalogSeriesBatchSimplified(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        AnalogBatchParams const & params,
        glm::mat4 const & model_matrix);

/**
 * @brief Build a RenderableGlyphBatch for an AnalogTimeSeries in marker mode
 * 
 * Converts the analog data into individual point markers instead of a connected line.
 * Used when gap_handling is set to ShowMarkers.
 * 
 * @param series The analog time series data
 * @param master_time_frame The master time frame for coordinate conversion
 * @param params Batch building parameters
 * @param model_matrix Pre-computed Model matrix
 * @return A batch ready for upload to GlyphRenderer
 */
CorePlotting::RenderableGlyphBatch buildAnalogSeriesMarkerBatchSimplified(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        AnalogBatchParams const & params,
        glm::mat4 const & model_matrix);

/**
 * @brief Build a RenderableGlyphBatch from a DigitalEventSeries
 * 
 * For events rendered as ticks (vertical lines), we use glyphs positioned at
 * the event times. The Model matrix handles vertical positioning.
 * 
 * @param series The digital event series data
 * @param master_time_frame The master time frame for coordinate conversion
 * @param params Batch building parameters
 * @param model_matrix Pre-computed Model matrix
 * @return A batch ready for upload to GlyphRenderer
 */
CorePlotting::RenderableGlyphBatch buildEventSeriesBatchSimplified(
        DigitalEventSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        EventBatchParams const & params,
        glm::mat4 const & model_matrix);

/**
 * @brief Build a RenderableRectangleBatch from digital events drawn as time-axis boxes
 *
 * Each event becomes a rectangle spanning the full lane height in local Y ([-1, 1] → height 2)
 * with X extent @p box_width_world centered on the event time (same X units as mapEventsInRange).
 *
 * @param series Event series
 * @param master_time_frame Master clock for X mapping and range filtering
 * @param params Time window, origin subtraction, and RGBA color (shared with glyph batch params)
 * @param model_matrix Lane model matrix (same as glyph/interval batches for that series)
 * @param box_width_world Full width along the time axis (e.g. option box_width_ticks as float)
 */
CorePlotting::RenderableRectangleBatch buildEventSeriesBoxBatchSimplified(
        DigitalEventSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        EventBatchParams const & params,
        glm::mat4 const & model_matrix,
        float box_width_world);

/**
 * @brief Build a RenderableRectangleBatch from a DigitalIntervalSeries
 * 
 * Converts intervals to rectangles with X coordinates from interval bounds
 * and Y coordinates normalized to [-1, 1] for the Model matrix to position.
 * 
 * @param series The digital interval series data
 * @param master_time_frame The master time frame for coordinate conversion
 * @param params Batch building parameters
 * @param model_matrix Pre-computed Model matrix
 * @return A batch ready for upload to RectangleRenderer
 */
CorePlotting::RenderableRectangleBatch buildIntervalSeriesBatchSimplified(
        DigitalIntervalSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        IntervalBatchParams const & params,
        glm::mat4 const & model_matrix);

// ============================================================================
// Cached Vertex API for efficient scrolling (Phase: Streaming Optimization)
// ============================================================================
// These functions use AnalogVertexCache to minimize vertex regeneration
// when scrolling time series data.

/**
 * @brief Build analog batch using vertex cache for efficient scrolling
 * 
 * This function implements the ring buffer optimization strategy:
 * 1. Check if cache covers the requested range
 * 2. If not, generate only the missing edge data
 * 3. Update the cache with new vertices
 * 4. Return batch built from cached vertices
 * 
 * For typical scrolling (scroll by 10-100 points out of 100K visible),
 * this is ~26-130x faster than regenerating all vertices.
 * 
 * @param series The analog time series data
 * @param master_time_frame The master time frame for coordinate conversion
 * @param params Batch building parameters (time range, gap config, style)
 * @param model_matrix Pre-computed Model matrix
 * @param cache Vertex cache (will be updated with new data)
 * @return A batch ready for upload to PolyLineRenderer
 */
CorePlotting::RenderablePolyLineBatch buildAnalogSeriesBatchCached(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        AnalogBatchParams const & params,
        glm::mat4 const & model_matrix,
        DataViewer::AnalogVertexCache & cache,
        std::vector<float> * scratch_buffer = nullptr);

/**
 * @brief Generate vertices for a specific time range (helper for cache population)
 *
 * This is the core vertex generation logic extracted for use by the cache.
 *
 * @param series The analog time series data
 * @param master_time_frame The master time frame for coordinate conversion
 * @param start_time Start of range to generate (master @c TimeFrameIndex)
 * @param end_time End of range to generate (master @c TimeFrameIndex)
 * @return Vector of @c CachedAnalogVertex with @c x = integer absolute physical time;
 *         @c AnalogVertexCache::getVerticesForRange subtracts the live view origin.
 */
std::vector<DataViewer::CachedAnalogVertex> generateVerticesForRange(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        TimeFrameIndex start_time,
        TimeFrameIndex end_time);

}// namespace DataViewerHelpers

#endif// DATAVIEWER_WIDGET_SCENEBUILDINGHELPERS_HPP

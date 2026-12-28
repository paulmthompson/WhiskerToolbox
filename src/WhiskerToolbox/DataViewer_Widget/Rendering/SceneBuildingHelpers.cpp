#include "SceneBuildingHelpers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Core/DataViewerStateData.hpp"
#include "CorePlotting/Layout/LayoutTransform.hpp"
#include "CorePlotting/Layout/SeriesLayout.hpp"
#include "CorePlotting/LineDecimation/MinMaxPolylineDecimation.hpp"
#include "CorePlotting/Mappers/TimeSeriesMapper.hpp"
#include "CorePlotting/Transformers/GapDetector.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/EventWithId.hpp"
#include "DigitalTimeSeries/IntervalWithId.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace DataViewerHelpers {

namespace {

/**
 * @brief Create a local-space layout for model-matrix rendering
 * 
 * Returns a SeriesLayout with y_center=0 and gain=1.0, representing
 * the local-space [-1, 1] coordinate system. The model matrix is
 * responsible for positioning in world space.
 */
[[nodiscard]] CorePlotting::SeriesLayout makeLocalSpaceLayout() {
    return CorePlotting::SeriesLayout{
            "",
            CorePlotting::LayoutTransform{0.0f, 1.0f},// center=0, half_height=1 (maps [-1,1])
            0};
}

}// anonymous namespace

// ============================================================================
// Batch Building API using pre-composed Model matrices
// ============================================================================

Neuralyzer::Time::ClockTicksGapSpec makeAnalogGapSpec(
        AnalogSeriesOptionsData const & opts) noexcept {
    Neuralyzer::Time::ClockTicksGapSpec spec{};
    if (opts.gap_handling != AnalogGapHandlingMode::DetectGaps) {
        spec.ignore_gaps = true;
        return spec;
    }
    spec.ignore_gaps = false;
    spec.cadence_multiplier = opts.gap_cadence_multiplier;
    if (!opts.auto_gap_threshold && opts.gap_threshold_ticks > 0) {
        spec.max_step_ticks = ClockTicks{opts.gap_threshold_ticks};
    } else {
        spec.max_step_ticks = std::nullopt;
    }
    return spec;
}

CorePlotting::RenderablePolyLineBatch buildAnalogSeriesBatchSimplified(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        AnalogBatchParams const & params,
        glm::mat4 const & model_matrix) {

    CorePlotting::RenderablePolyLineBatch batch;
    batch.global_color = params.color;
    batch.thickness = params.thickness;
    batch.model_matrix = model_matrix;
    batch.is_integer_time = true;
    batch.view_start_time = static_cast<int32_t>(params.x_origin_master_absolute_time.getValue());

    if (!master_time_frame) {
        return batch;
    }

    auto const * series_tf = series.getTimeFrame().get();
    auto const * gap_clock = (series_tf != nullptr) ? series_tf : master_time_frame.get();
    ClockTicksInterval const ticks_range{
            master_time_frame->getTimeAtIndex(params.start_time),
            master_time_frame->getTimeAtIndex(params.end_time)};
    auto mapped_range = series.viewInRange(ticks_range);

    if (!params.gap_spec.ignore_gaps) {
        // Use GapDetector for segmented rendering in lossless 64-bit ClockTicks
        CorePlotting::GapDetector::Config gap_config;
        gap_config.gap_spec = params.gap_spec;
        gap_config.min_segment_length = 2;

        std::vector<CorePlotting::MappedAnalogVertex> vertices;
        if constexpr (std::ranges::sized_range<decltype(mapped_range)>) {
            vertices.reserve(static_cast<std::size_t>(std::ranges::size(mapped_range)));
        }
        for (auto const & point: mapped_range) {
            ClockTicks const physical_x = point.time();
            vertices.emplace_back(
                    std::bit_cast<float>(static_cast<int32_t>(physical_x.getValue())),
                    point.value(),
                    physical_x);
        }

        batch = CorePlotting::GapDetector::segmentByGaps(vertices, gap_config, gap_clock);

        // Restore batch properties that segmentByGaps doesn't set
        batch.global_color = params.color;
        batch.thickness = params.thickness;
        batch.model_matrix = model_matrix;
        batch.is_integer_time = true;
        batch.view_start_time = static_cast<int32_t>(params.x_origin_master_absolute_time.getValue());
    } else {
        // No gap detection - single continuous line
        std::vector<float> all_vertices;

        for (auto const & point: mapped_range) {
            int32_t const physical_x = static_cast<int32_t>(point.time().getValue());
            all_vertices.push_back(std::bit_cast<float>(physical_x));
            all_vertices.push_back(point.value());
        }

        if (all_vertices.size() >= 4) {// At least 2 vertices
            int const vertex_count = static_cast<int>(all_vertices.size()) / 2;
            batch.line_start_indices.push_back(0);
            batch.line_vertex_counts.push_back(vertex_count);
            batch.vertices = std::move(all_vertices);
        }
    }

    if (params.min_max_decimation_bucket_count > 0 && !batch.vertices.empty()) {
        batch = CorePlotting::decimatePolyLineBatchMinMax(
                batch,
                CorePlotting::MinMaxDecimationParams{params.min_max_decimation_bucket_count});
    }

    return batch;
}

CorePlotting::RenderableGlyphBatch buildAnalogSeriesMarkerBatchSimplified(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        AnalogBatchParams const & params,
        glm::mat4 const & model_matrix) {

    CorePlotting::RenderableGlyphBatch batch;
    batch.glyph_type = CorePlotting::RenderableGlyphBatch::GlyphType::Circle;
    batch.size = params.thickness * 2.0f;
    batch.model_matrix = model_matrix;

    if (!master_time_frame) {
        return batch;
    }

    // Use local-space layout (Y=raw value, model matrix handles positioning)
    auto const local_layout = makeLocalSpaceLayout();

    // Use range-based mapper, materialize here
    auto mapped_range = CorePlotting::TimeSeriesMapper::mapAnalogSeries(
            series, local_layout, *master_time_frame, 1.0f, params.start_time, params.end_time, params.x_origin_master_absolute_time);

    // Materialize and convert to positions
    for (auto const & vertex: mapped_range) {
        batch.positions.emplace_back(vertex.x, vertex.y);
    }

    return batch;
}

CorePlotting::RenderableGlyphBatch buildEventSeriesBatchSimplified(
        DigitalEventSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        EventBatchParams const & params,
        glm::mat4 const & model_matrix) {

    CorePlotting::RenderableGlyphBatch batch;
    batch.glyph_type = params.glyph_type;
    batch.size = params.glyph_size;
    batch.model_matrix = model_matrix;

    if (!master_time_frame) {
        return batch;
    }

    // Use local-space layout (Y=0, model matrix handles positioning)
    auto const local_layout = makeLocalSpaceLayout();

    // Use range-based mapper - returns materialized vector for cross-TimeFrame support
    auto mapped_events = CorePlotting::TimeSeriesMapper::mapEventsInRange(
            series, local_layout, *master_time_frame, params.start_time, params.end_time, params.x_origin_master_absolute_time);

    // Reserve space
    batch.positions.reserve(mapped_events.size());
    batch.entity_ids.reserve(mapped_events.size());

    // Extract positions and entity IDs from mapped elements
    for (auto const & event: mapped_events) {
        batch.positions.emplace_back(event.x, event.y);
        batch.entity_ids.push_back(event.entity_id);
    }

    return batch;
}

CorePlotting::RenderableRectangleBatch buildEventSeriesBoxBatchSimplified(
        DigitalEventSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        EventBatchParams const & params,
        glm::mat4 const & model_matrix,
        float const box_width_world) {

    CorePlotting::RenderableRectangleBatch batch;
    batch.model_matrix = model_matrix;

    if (!master_time_frame) {
        return batch;
    }

    auto const local_layout = makeLocalSpaceLayout();
    auto mapped_events = CorePlotting::TimeSeriesMapper::mapEventsInRange(
            series, local_layout, *master_time_frame, params.start_time, params.end_time, params.x_origin_master_absolute_time);

    float const half_width = box_width_world * 0.5f;
    if (half_width <= 0.0f) {
        return batch;
    }

    for (auto const & event: mapped_events) {
        // Bottom-left (x, y), full local lane height: y = -1, height = 2 → [-1, +1]
        batch.bounds.emplace_back(event.x - half_width, -1.0f, box_width_world, 2.0f);
        batch.colors.push_back(params.color);
        batch.entity_ids.push_back(event.entity_id);
    }

    return batch;
}

CorePlotting::RenderableRectangleBatch buildIntervalSeriesBatchSimplified(
        DigitalIntervalSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        IntervalBatchParams const & params,
        glm::mat4 const & model_matrix) {

    CorePlotting::RenderableRectangleBatch batch;
    batch.model_matrix = model_matrix;

    if (!master_time_frame) {
        return batch;
    }

    // Use local-space layout (Y fills [-1,1], model matrix handles positioning)
    auto const local_layout = makeLocalSpaceLayout();

    // Use range-based mapper - returns materialized vector for cross-TimeFrame support
    auto mapped_intervals = CorePlotting::TimeSeriesMapper::mapIntervalsInRange(
            series, local_layout, *master_time_frame, params.start_time, params.end_time, params.x_origin_master_absolute_time);

    // Reserve space
    //batch.bounds.reserve(mapped_intervals.size());
    //batch.colors.reserve(mapped_intervals.size());
    //batch.entity_ids.reserve(mapped_intervals.size());

    // Extract bounds, colors, and entity IDs from mapped elements
    for (auto const & interval: mapped_intervals) {
        batch.bounds.emplace_back(interval.x, interval.y, interval.width, interval.height);
        batch.colors.push_back(params.color);
        batch.entity_ids.push_back(interval.entity_id);
    }

    return batch;
}

// ============================================================================
// Cached Vertex API for efficient scrolling
// ============================================================================

std::vector<DataViewer::CachedAnalogVertex> generateVerticesForRange(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        TimeFrameIndex start_time,
        TimeFrameIndex end_time) {

    std::vector<DataViewer::CachedAnalogVertex> result;

    if (!master_time_frame) {
        return result;
    }

    auto const * series_tf = series.getTimeFrame().get();
    ClockTicksInterval const ticks_range{
            master_time_frame->getTimeAtIndex(start_time),
            master_time_frame->getTimeAtIndex(end_time)};
    auto const span_pair = series.getTimeValueSpanInRange(ticks_range);
    if (span_pair.values.size() == span_pair.time_indices.size()) {
        result.reserve(span_pair.values.size());
        auto time_iter = span_pair.time_indices.begin();
        for (float const value: span_pair.values) {
            TimeFrameIndex const idx = **time_iter;
            ClockTicks const abs_time =
                    (series_tf != nullptr && series_tf->getTotalFrameCount() > 0)
                            ? series_tf->getTimeAtIndex(idx)
                            : master_time_frame->getTimeAtIndex(idx);
            result.push_back(DataViewer::CachedAnalogVertex{abs_time, value, idx});
            ++(*time_iter);
        }
    } else {
        auto mapped_range = series.viewInRange(ticks_range);
        if constexpr (std::ranges::sized_range<decltype(mapped_range)>) {
            result.reserve(static_cast<std::size_t>(std::ranges::size(mapped_range)));
        }
        for (auto const & point: mapped_range) {
            TimeFrameIndex const idx =
                    (series_tf != nullptr && series_tf->getTotalFrameCount() > 0)
                            ? series_tf->getIndexAtTime(point.time())
                            : TimeFrameIndex{point.time().getValue()};
            result.push_back(DataViewer::CachedAnalogVertex{point.time(), point.value(), idx});
        }
    }

    return result;
}

CorePlotting::RenderablePolyLineBatch buildAnalogSeriesBatchCached(
        AnalogTimeSeries const & series,
        std::shared_ptr<TimeFrame> const & master_time_frame,
        AnalogBatchParams const & params,
        glm::mat4 const & model_matrix,
        DataViewer::AnalogVertexCache & cache,
        std::vector<float> * scratch_buffer) {

    CorePlotting::RenderablePolyLineBatch batch;
    batch.global_color = params.color;
    batch.thickness = params.thickness;
    batch.model_matrix = model_matrix;
    batch.is_integer_time = true;
    batch.view_start_time = static_cast<int32_t>(params.x_origin_master_absolute_time.getValue());

    if (!master_time_frame) {
        return batch;
    }

    // Convert master timeframe indices to series timeframe indices for cache operations
    // The cache stores vertices with series timeframe indices, so all cache queries
    // must use series timeframe coordinates
    auto const * series_tf = series.getTimeFrame().get();
    TimeFrameIndex cache_start = params.start_time;
    TimeFrameIndex cache_end = params.end_time;

    if (series_tf && series_tf != master_time_frame.get()) {
        std::tie(cache_start, cache_end) = convertTimeFrameRange(
                params.start_time, params.end_time, *master_time_frame, *series_tf);
    }

    // Initialize cache if needed (use 3x visible window for smooth scrolling)
    // Minimum capacity of 64 prevents a crash when the series time frame range
    // collapses to zero (e.g., a single data point surrounded by a huge gap).
    auto const visible_points = static_cast<size_t>(cache_end.getValue() - cache_start.getValue());
    size_t const desired_capacity = std::max(visible_points * 3, static_cast<size_t>(64));

    if (!cache.isInitialized() || cache.capacity() < desired_capacity) {
        size_t new_capacity = cache.isInitialized() ? std::max(desired_capacity, cache.capacity() * 2) : desired_capacity;
        if (cache.isInitialized()) {
            spdlog::debug("AnalogVertexCache: Growing geometrically from {} to {} (desired {})", cache.capacity(), new_capacity, desired_capacity);
        }
        cache.initialize(new_capacity);
    }

    // Check if we need to update the cache (using series timeframe indices)
    if (cache.needsUpdate(cache_start, cache_end)) {
        auto missing_ranges = cache.getMissingRanges(cache_start, cache_end);

        // If complete cache miss or too many missing ranges, do full refresh
        if (missing_ranges.size() == 1 && !missing_ranges[0].prepend &&
            missing_ranges[0].start == cache_start && missing_ranges[0].end == cache_end) {

            spdlog::debug("AnalogVertexCache: Complete cache miss for range [{}, {}]", cache_start.getValue(), cache_end.getValue());

            // Complete cache miss - regenerate all vertices
            // Note: generateVerticesForRange takes master timeframe indices and converts internally
            auto vertices = generateVerticesForRange(series, master_time_frame,
                                                     params.start_time, params.end_time);
            cache.setVertices(vertices, cache_start, cache_end);
        } else {
            for (auto const & missing_range: missing_ranges) {
                //spdlog::debug("AnalogVertexCache: Incremental generation [{}, {}] prepending: {}",
                //              missing_range.start.getValue(), missing_range.end.getValue(), missing_range.prepend);

                TimeFrameIndex master_start = missing_range.start;
                TimeFrameIndex master_end = missing_range.end;
                if (series_tf && series_tf != master_time_frame.get()) {
                    std::tie(master_start, master_end) = convertTimeFrameRange(
                            missing_range.start, missing_range.end, *series_tf, *master_time_frame);
                }
                auto vertices = generateVerticesForRange(series, master_time_frame,
                                                         master_start, master_end);

                // FIX: Pass the explicitly requested boundaries to the cache modifiers
                if (missing_range.prepend) {
                    cache.prependVertices(vertices, missing_range.start);
                } else {
                    cache.appendVertices(vertices, missing_range.end);
                }
            }
        }
    }

    // Extract vertices for the requested range (using series timeframe indices).
    // AnalogTimeSeries / TimeSeriesMapper treat the batch end index as inclusive, while
    // AnalogVertexCache extraction uses a half-open upper bound.
    TimeFrameIndex const extract_end_exclusive = cache_end + TimeFrameIndex{1};
    if (scratch_buffer) {
        batch.vertices = std::move(*scratch_buffer);
    }

    auto const * gap_clock = (series_tf != nullptr) ? series_tf : master_time_frame.get();
    std::optional<ClockTicks> max_step_ticks =
            Neuralyzer::Time::resolveMaxStepTicks(params.gap_spec, gap_clock);

    // O(1) dense bounded-step fast path: when storage is dense and every clock step in-bounds
    // is within max_step_ticks, the series is guaranteed gap-free and can take the direct memcpy path.
    if (max_step_ticks.has_value() && gap_clock != nullptr) {
        auto const & time_storage = series.getTimeStorage();
        if (auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(time_storage.get())) {
            auto const total_frames = static_cast<std::int64_t>(gap_clock->getTotalFrameCount());
            std::int64_t const start_val = dense->getStartIndex().getValue();
            bool const in_bounds =
                    (total_frames > 0) &&
                    (start_val >= 0) &&
                    (static_cast<std::uint64_t>(start_val) + static_cast<std::uint64_t>(dense->size()) <=
                     static_cast<std::uint64_t>(total_frames));
            if (in_bounds) {
                auto const & summary = gap_clock->stepSummary();
                if (summary.min_step_ticks.getValue() >= 0 &&
                    summary.max_step_ticks.getValue() <= max_step_ticks->getValue()) {
                    max_step_ticks.reset();
                }
            }
        }
    }

    cache.extractSegmentedBatch(
            cache_start,
            extract_end_exclusive,
            params.x_origin_master_absolute_time,
            max_step_ticks,
            params.min_max_decimation_bucket_count,
            batch);

    return batch;
}

}// namespace DataViewerHelpers

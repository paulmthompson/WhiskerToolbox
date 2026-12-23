/**
 * @file GapDetector.hpp
 * @brief Physical `ClockTicks` and amplitude discontinuity segmentation for analog polylines.
 *
 * Converts analog sample streams (`AnalogTimeSeries`, lossless `ClockTicks` spans, or mapped
 * `MappedAnalogVertex` ranges) into multi-strip `RenderablePolyLineBatch` geometry broken wherever
 * consecutive samples exceed a resolved physical `ClockTicks` cadence threshold or an optional
 * amplitude discontinuity threshold. Delegating cadence resolution (`resolveMaxStepTicks`) and
 * container-level partitioning (`partitionContiguousSegments`) to Tier-0
 * `TimeFrame/TemporalGapSegmentation.hpp` keeps temporal gap checks lossless in 64-bit `ClockTicks`
 * (avoiding float timestamp rounding above $2^{24}$ ticks) and preserves the $O(1)$ dense
 * uniform-clock fast path.
 *
 * @note Pure Tier-2 plotting segmentation: independent of display styling, GPU caching,
 *       interpolation or imputation, and Qt widget state.
 */
#ifndef COREPLOTTING_TRANSFORMERS_GAPDETECTOR_HPP
#define COREPLOTTING_TRANSFORMERS_GAPDETECTOR_HPP

#include "CorePlotting/Mappers/MappedElement.hpp"
#include "SceneGraph/RenderablePrimitives.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TemporalGapSegmentation.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <vector>

class AnalogTimeSeries;
class TimeFrame;

namespace CorePlotting {

/**
 * @brief Detects physical `ClockTicks` and amplitude gaps in analog time series and emits
 *        segmented `RenderablePolyLineBatch` strips.
 *
 * Segments break whenever:
 * 1. Temporal step between consecutive samples is negative or exceeds the resolved
 *    `ClockTicksGapSpec` maximum step (unless `gap_spec.ignore_gaps` is `true`).
 * 2. Optional amplitude jump `|y2 - y1|` exceeds `value_threshold` (when `value_threshold > 0`).
 *
 * Segments shorter than `min_segment_length` samples are discarded.
 */
class GapDetector {
public:
    /**
     * @brief Configuration for temporal and amplitude gap detection.
     */
    struct Config {
        /// Physical `ClockTicks` gap policy (unset `max_step_ticks` derives cadence from `TimeFrame`;
        /// `ignore_gaps = true` disables time-based breaks).
        Neuralyzer::Time::ClockTicksGapSpec gap_spec{};

        /// Optional amplitude discontinuity break (`<= 0.0f` disables value-based breaks).
        float value_threshold{-1.0f};

        /// Minimum number of samples required to emit a polyline strip.
        int min_segment_length{2};
    };

    GapDetector() = default;
    explicit GapDetector(Config const & config);

    /**
     * @brief Replace the `ClockTicks` gap specification.
     */
    void setGapSpec(Neuralyzer::Time::ClockTicksGapSpec spec);

    /**
     * @brief Set an explicit maximum contiguous step in `ClockTicks` (or `std::nullopt` for auto cadence).
     *
     * Also clears `gap_spec.ignore_gaps` so time-based gap detection is active.
     */
    void setMaxStepTicks(std::optional<ClockTicks> max_step_ticks);

    /**
     * @brief Set amplitude discontinuity threshold (`<= 0.0f` disables value-based breaks).
     */
    void setValueThreshold(float threshold);

    /**
     * @brief Set minimum number of samples required to emit a polyline strip.
     */
    void setMinSegmentLength(int length);

    /**
     * @brief Get current gap-detection configuration.
     */
    [[nodiscard]] Config const & getConfig() const noexcept { return _config; }

    /**
     * @brief Transform an `AnalogTimeSeries` into a segmented polyline batch using Tier-0
     *        `partitionContiguousSegments` (zero intermediate float timestamp copy, lossless 64-bit `ClockTicks`).
     *
     * Emitted vertex X coordinates are view-relative `static_cast<float>(clock_time - x_origin)`.
     *
     * @param series Source analog time series
     * @param time_frame Clock mapping `series` `TimeFrameIndex` values to physical `ClockTicks`
     * @param entity_id Optional `EntityId` stored in `batch.global_entity_id`
     * @param x_origin Physical clock origin subtracted from each sample timestamp before casting to `float`
     * @return Segmented `RenderablePolyLineBatch`
     */
    [[nodiscard]] RenderablePolyLineBatch transform(
            AnalogTimeSeries const & series,
            TimeFrame const & time_frame,
            EntityId entity_id = EntityId(0),
            ClockTicks x_origin = ClockTicks{0}) const;

    /**
     * @brief Transform parallel lossless `ClockTicks` and amplitude spans into a segmented polyline batch.
     *
     * @param clock_times Exact 64-bit physical timestamps for each sample
     * @param data_values Sample amplitudes (must match `clock_times.size()`)
     * @param entity_id Optional `EntityId` stored in `batch.global_entity_id`
     * @param clock Optional `TimeFrame` used to resolve auto cadence when `gap_spec.max_step_ticks` is unset
     * @param x_origin Physical clock origin subtracted from each sample timestamp before casting to `float`
     * @return Segmented `RenderablePolyLineBatch` (empty if sizes mismatch or input is empty)
     */
    [[nodiscard]] RenderablePolyLineBatch transform(
            std::span<ClockTicks const> clock_times,
            std::span<float const> data_values,
            EntityId entity_id = EntityId(0),
            TimeFrame const * clock = nullptr,
            ClockTicks x_origin = ClockTicks{0}) const;

    /**
     * @brief Segment a range of `MappedAnalogVertex` by comparing exact 64-bit `clock_time` deltas
     *        and optional amplitude discontinuities.
     *
     * Preserves each vertex's `(x, y)` floats verbatim (including bit-cast integer-time X values),
     * while performing temporal continuity checks strictly in 64-bit `ClockTicks`.
     *
     * @tparam Range Input range yielding `MappedAnalogVertex`
     * @param vertices Range of `MappedAnalogVertex` to segment
     * @param config Gap detection configuration
     * @param clock Optional `TimeFrame` used to resolve auto cadence when `config.gap_spec.max_step_ticks` is unset
     * @return Segmented `RenderablePolyLineBatch`
     */
    template<std::ranges::input_range Range>
        requires std::same_as<std::ranges::range_value_t<Range>, MappedAnalogVertex>
    [[nodiscard]] static RenderablePolyLineBatch segmentByGaps(
            Range && vertices,
            Config const & config,
            TimeFrame const * clock = nullptr);

    /**
     * @brief Segment a materialized vector of `MappedAnalogVertex`.
     */
    [[nodiscard]] static RenderablePolyLineBatch segmentByGaps(
            std::vector<MappedAnalogVertex> const & vertices,
            Config const & config,
            TimeFrame const * clock = nullptr);

private:
    Config _config;

    struct SampleTransition {
        ClockTicks prev_time{0};
        ClockTicks curr_time{0};
        float prev_value{0.0f};
        float curr_value{0.0f};
    };

    /**
     * @brief Evaluate whether a temporal or amplitude gap separates two adjacent samples.
     */
    [[nodiscard]] static bool isGapBetween(
            SampleTransition const & transition,
            std::optional<ClockTicks> max_step_ticks,
            float value_threshold) noexcept;
};

// ============================================================================
// Template implementation
// ============================================================================

template<std::ranges::input_range Range>
    requires std::same_as<std::ranges::range_value_t<Range>, MappedAnalogVertex>
RenderablePolyLineBatch GapDetector::segmentByGaps(
        Range && vertices,
        Config const & config,
        TimeFrame const * clock) {
    RenderablePolyLineBatch batch;

    auto const max_step_ticks = Neuralyzer::Time::resolveMaxStepTicks(config.gap_spec, clock);
    std::size_t const min_segment_floats = static_cast<std::size_t>(std::max(config.min_segment_length, 1)) * 2U;

    std::vector<float> segment_vertices;
    if constexpr (std::ranges::sized_range<Range>) {
        auto const count = static_cast<std::size_t>(std::ranges::size(vertices));
        segment_vertices.reserve(count * 2U);
        batch.vertices.reserve(count * 2U);
    }

    MappedAnalogVertex prev_vertex{};
    bool first_point = true;
    int32_t current_line_start = 0;

    auto finalize_segment = [&]() {
        if (segment_vertices.size() >= min_segment_floats) {
            auto const vertex_count = static_cast<int32_t>(segment_vertices.size() / 2U);
            batch.line_start_indices.push_back(current_line_start);
            batch.line_vertex_counts.push_back(vertex_count);
            batch.vertices.insert(batch.vertices.end(),
                                  segment_vertices.begin(),
                                  segment_vertices.end());
            current_line_start += vertex_count;
        }
        segment_vertices.clear();
    };

    for (auto const & vertex: vertices) {
        if (!first_point &&
            isGapBetween(SampleTransition{
                                 .prev_time = prev_vertex.clock_time,
                                 .curr_time = vertex.clock_time,
                                 .prev_value = prev_vertex.y,
                                 .curr_value = vertex.y},
                         max_step_ticks, config.value_threshold)) {
            finalize_segment();
        }

        segment_vertices.push_back(vertex.x);
        segment_vertices.push_back(vertex.y);

        prev_vertex = vertex;
        first_point = false;
    }

    finalize_segment();

    return batch;
}

}// namespace CorePlotting

#endif// COREPLOTTING_TRANSFORMERS_GAPDETECTOR_HPP

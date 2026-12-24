/**
 * @file AnalogIntervalThreshold.hpp
 * @brief TransformsV2 container transform detecting threshold intervals with physical `ClockTicks`
 *        lockout, minimum duration, and gap segmentation
 *
 * Scans an `AnalogTimeSeries` for contiguous intervals where samples satisfy a positive, negative,
 * or absolute threshold condition, enforcing both `lockout_time` and `min_duration` in physical
 * `ClockTicks` (falling back to 1 tick per `TimeFrameIndex` when clockless). When
 * `missing_data_mode == treat_as_zero`, gaps are identified via `SegmentGapPolicy` /
 * `GapSegmentsTag` (`TemporalGapSegmentation`) rather than ad-hoc sample-step heuristics.
 *
 * @note Owns threshold-interval detection only; gap partitioning is delegated to
 *       `GapSegmentsTag` / `TemporalGapSegmentation`, and provenance stencil metadata
 *       (`GlobalMomentCoupling`) lives in `TransformCouplingCatalog`.
 */
#ifndef NEURALYZER_V2_ANALOG_INTERVAL_THRESHOLD_HPP
#define NEURALYZER_V2_ANALOG_INTERVAL_THRESHOLD_HPP

#include "TransformsV2/core/SegmentGapPolicy.hpp"

#include <rfl/Validator.hpp>
#include <rfl/comparisons.hpp>

#include <memory>

class AnalogTimeSeries;
class DigitalIntervalSeries;
struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

struct ComputeContext;

/**
 * @brief Parameters for analog interval threshold detection (reflect-cpp compatible)
 *
 * Example JSON:
 * ```json
 * {
 *   "threshold_value": 1.0,
 *   "direction": "positive",
 *   "lockout_time": 0.0,
 *   "min_duration": 0.0,
 *   "missing_data_mode": "treat_as_zero"
 * }
 * ```
 */
struct AnalogIntervalThresholdParams {
    enum class Direction {
        positive,
        negative,
        absolute
    };

    enum class MissingDataMode {
        ignore,
        treat_as_zero
    };

    /// Threshold value for interval detection
    float threshold_value = 1.0f;

    /// Direction of threshold crossing
    Direction direction = Direction::positive;

    /// Refractory lockout time in physical `ClockTicks` after an interval ends before a new one can start
    rfl::Validator<float, rfl::Minimum<0.0f>> lockout_time = 0.0f;

    /// Minimum inclusive interval duration in physical `ClockTicks` (`end_ticks - start_ticks + 1 >= min_duration`)
    rfl::Validator<float, rfl::Minimum<0.0f>> min_duration = 0.0f;

    /// How to handle physical `ClockTicks` gaps (`treat_as_zero` splits via `gap_policy`; `ignore` bridges)
    MissingDataMode missing_data_mode = MissingDataMode::treat_as_zero;

    /// Physical `ClockTicks` gap-splitting policy used when `missing_data_mode == treat_as_zero`
    SegmentGapPolicy gap_policy = {};
};

/**
 * @brief Detect intervals in an analog signal based on threshold criteria.
 *
 * Container signature: AnalogTimeSeries -> DigitalIntervalSeries
 *
 * @param input  Input analog time series
 * @param params Threshold parameters (`threshold_value`, `direction`, `lockout_time` and
 *               `min_duration` in `ClockTicks`, `missing_data_mode`, `gap_policy`)
 * @param ctx    Compute context for progress reporting and cancellation
 * @return Shared pointer to `DigitalIntervalSeries` containing detected intervals
 *         (preserving `input.getTimeFrame()`).
 */
[[nodiscard]] std::shared_ptr<DigitalIntervalSeries> analogIntervalThreshold(
        AnalogTimeSeries const & input,
        AnalogIntervalThresholdParams const & params,
        ComputeContext const & ctx);

/// @brief Annotate ParameterSchema for AnalogIntervalThresholdParams UI hints.
void annotateAnalogIntervalThresholdSchema(ParameterSchema & schema);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_ANALOG_INTERVAL_THRESHOLD_HPP

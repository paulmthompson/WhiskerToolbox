/**
 * @file AnalogEventThreshold.hpp
 * @brief TransformsV2 container transform detecting threshold-crossing events with `ClockTicks` lockout
 *
 * Scans an `AnalogTimeSeries` for samples satisfying a positive, negative, or absolute threshold
 * condition while enforcing a refractory `lockout_time` measured in physical `ClockTicks` (falling
 * back to 1 tick per `TimeFrameIndex` when no `TimeFrame` is attached). Because lockout is evaluated
 * in physical `ClockTicks`, refractory durations remain invariant across non-uniform clocks and
 * multi-tick-per-frame video/acquisition clocks.
 *
 * @note Owns threshold-event detection only; provenance stencil metadata (`PointwiseCoupling` when
 *       `lockout_time == 0`, `GlobalMomentCoupling` when `lockout_time > 0`) lives in
 *       `TransformCouplingCatalog`.
 */
#ifndef NEURALYZER_V2_ANALOG_EVENT_THRESHOLD_HPP
#define NEURALYZER_V2_ANALOG_EVENT_THRESHOLD_HPP

#include <rfl/Validator.hpp>
#include <rfl/comparisons.hpp>

#include <memory>

class AnalogTimeSeries;
class DigitalEventSeries;
struct ParameterSchema;
namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Parameters for analog event threshold detection (reflect-cpp compatible)
 *
 * Example JSON:
 * ```json
 * {
 *   "threshold_value": 1.0,
 *   "direction": "positive",
 *   "lockout_time": 150.0
 * }
 * ```
 */
struct AnalogEventThresholdParams {
    enum class Direction { positive,
                           negative,
                           absolute };

    /// Threshold value for event detection
    float threshold_value = 1.0f;

    /// Direction of threshold crossing
    Direction direction = Direction::positive;

    /// Refractory lockout duration in physical `ClockTicks` (non-negative; 1 tick/index if clockless)
    rfl::Validator<float, rfl::Minimum<0.0f>> lockout_time = 0.0f;
};

/**
 * @brief Detect threshold crossing events in an analog time series.
 *
 * Container signature: AnalogTimeSeries -> DigitalEventSeries
 *
 * @param input  Input analog time series
 * @param params Threshold parameters (`threshold_value`, `direction`, `lockout_time` in `ClockTicks`)
 * @param ctx    Compute context for progress/cancellation
 * @return Shared pointer to `DigitalEventSeries` containing detected event `TimeFrameIndex`es
 *         (preserving `input.getTimeFrame()`).
 */
[[nodiscard]] std::shared_ptr<DigitalEventSeries> analogEventThreshold(
        AnalogTimeSeries const & input,
        AnalogEventThresholdParams const & params,
        ComputeContext const & ctx);

/// @brief Annotate ParameterSchema for AnalogEventThresholdParams UI hints.
void annotateAnalogEventThresholdSchema(ParameterSchema & schema);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_ANALOG_EVENT_THRESHOLD_HPP

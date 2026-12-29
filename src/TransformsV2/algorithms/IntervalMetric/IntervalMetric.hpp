/**
 * @file IntervalMetric.hpp
 * @brief Element transform extracting a scalar metric (`StartTick`, `EndTick`, `DurationTicks`) from a `ClockTicksInterval`
 *
 * Projects a single physical `ClockTicksInterval` directly to a `float` feature value (`start`,
 * `end`, or `end - start` in `ClockTicks`). Operating 1-to-1 on `ClockTicksInterval` elements lets
 * interval properties participate directly in typed `TransformPipeline` chains without special-case
 * side-channel column fields.
 *
 * @note Pure temporal geometry; carries no container storage, `TimeFrame` lookup, or workspace
 *       orchestration concepts.
 */
#ifndef NEURALYZER_V2_INTERVAL_METRIC_HPP
#define NEURALYZER_V2_INTERVAL_METRIC_HPP

#include "TimeFrame/interval_data.hpp"

#include <cstdint>

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Scalar property extracted from a `ClockTicksInterval`.
 */
enum class IntervalScalarMetric : std::uint8_t {
    StartTick = 0,   ///< `static_cast<float>(interval.start.getValue())`
    EndTick = 1,     ///< `static_cast<float>(interval.end.getValue())`
    DurationTicks = 2///< `static_cast<float>(end - start)` in physical `ClockTicks`
};

/**
 * @brief Parameters for `IntervalMetric` (`ClockTicksInterval -> float`).
 */
struct IntervalMetricParams {
    IntervalScalarMetric metric = IntervalScalarMetric::DurationTicks;
};

/**
 * @brief Extract the requested scalar `float` metric from @p interval in physical `ClockTicks`.
 *
 * Returns `std::numeric_limits<float>::quiet_NaN()` when `interval.start > interval.end` or when
 * either endpoint holds the unresolved `int64_t::min()` sentinel. Computes `DurationTicks` via
 * unsigned two's-complement difference so extreme valid 64-bit spans never trigger signed overflow.
 */
[[nodiscard]] float intervalMetric(
        ClockTicksInterval const & interval,
        IntervalMetricParams const & params) noexcept;

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_INTERVAL_METRIC_HPP

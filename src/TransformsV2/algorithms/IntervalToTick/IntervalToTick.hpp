/**
 * @file IntervalToTick.hpp
 * @brief Element transform projecting a physical `ClockTicksInterval` anchor plus offset to `ClockTicks`
 *
 * Maps a single `ClockTicksInterval` to a scalar `ClockTicks` timestamp at its `Start`, `End`, or
 * `Center` plus a signed `ClockTicks` offset. Operating 1-to-1 on `ClockTicksInterval` elements
 * preserves caller row ordering and duplicate anchor timestamps without constructing an
 * intermediate `DigitalEventSeries` container.
 *
 * @note Pure temporal geometry; carries no container storage, `TimeFrame` lookup, or workspace
 *       orchestration concepts.
 */
#ifndef NEURALYZER_V2_INTERVAL_TO_TICK_HPP
#define NEURALYZER_V2_INTERVAL_TO_TICK_HPP

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/ClockTicksReflector.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <limits>

struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

/// Sentinel raw tick value returned when an input interval is inverted (`start > end`) or invalid.
inline constexpr std::int64_t kUnresolvedIntervalTickValue = std::numeric_limits<std::int64_t>::min();

/// Construct the sentinel `ClockTicks` returned on inverted or invalid intervals.
[[nodiscard]] inline ClockTicks unresolvedIntervalTick() noexcept {
    return ClockTicks{kUnresolvedIntervalTickValue};
}

/**
 * @brief Anchor point within a `ClockTicksInterval` projected to a scalar `ClockTicks` timestamp.
 */
enum class IntervalAnchor : std::uint8_t {
    Start = 0,///< Use `interval.start`
    End = 1,  ///< Use `interval.end`
    Center = 2///< Use `interval.start + (interval.end - interval.start) / 2`
};

/**
 * @brief Parameters for `IntervalToTick` (`ClockTicksInterval -> ClockTicks`).
 */
struct IntervalToTickParams {
    IntervalAnchor anchor = IntervalAnchor::Start;
    ClockTicks offset{0};
};

/**
 * @brief Annotate `ParameterSchema` metadata for `IntervalToTickParams`.
 */
void annotateIntervalToTickSchema(ParameterSchema & schema);

/**
 * @brief Project @p interval to its selected anchor plus `params.offset` in physical `ClockTicks`.
 *
 * Returns `unresolvedIntervalTick()` (`std::numeric_limits<std::int64_t>::min()`) if
 * `interval.start > interval.end` or if either endpoint equals `unresolvedIntervalTick()`; otherwise
 * clamps signed addition to `[int64_t::min() + 1, int64_t::max()]` without signed overflow.
 */
[[nodiscard]] ClockTicks intervalToTick(
        ClockTicksInterval const & interval,
        IntervalToTickParams const & params) noexcept;

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_INTERVAL_TO_TICK_HPP

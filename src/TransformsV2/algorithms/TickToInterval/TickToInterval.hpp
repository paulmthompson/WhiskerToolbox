/**
 * @file TickToInterval.hpp
 * @brief Element transform expanding a physical `ClockTicks` timestamp into a `ClockTicksInterval`
 *
 * Maps a single `ClockTicks` timestamp `t` to the closed physical interval `[t - pre, t + post]`.
 * Operating 1-to-1 on `ClockTicks` elements preserves caller row ordering, overlapping windows, and
 * duplicate intervals without constructing or re-sorting an intermediate `DigitalIntervalSeries`
 * container.
 *
 * @note Pure temporal geometry; carries no container storage, `TimeFrame` lookup, or workspace
 *       orchestration concepts.
 */
#ifndef NEURALYZER_V2_TICK_TO_INTERVAL_HPP
#define NEURALYZER_V2_TICK_TO_INTERVAL_HPP

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/ClockTicksReflector.hpp"
#include "TimeFrame/interval_data.hpp"

struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

/// Construct the canonical inverted `ClockTicksInterval` (`start > end`) returned on invalid inputs.
[[nodiscard]] inline ClockTicksInterval unresolvedClockTicksInterval() noexcept {
    return ClockTicksInterval{ClockTicks{1}, ClockTicks{0}};
}

/**
 * @brief Parameters for `TickToInterval` (`ClockTicks -> ClockTicksInterval`).
 *
 * Positive `pre` extends backward before `tick` (`start = tick - pre`); negative `pre` shifts
 * `start` forward after `tick`. Positive `post` extends forward after `tick` (`end = tick + post`);
 * negative `post` shifts `end` backward before `tick`.
 */
struct TickToIntervalParams {
    ClockTicks pre{0};
    ClockTicks post{0};
};

/**
 * @brief Annotate `ParameterSchema` metadata for `TickToIntervalParams`.
 */
void annotateTickToIntervalSchema(ParameterSchema & schema);

/**
 * @brief Expand @p tick into `[tick - params.pre, tick + params.post]` in physical `ClockTicks`.
 *
 * Returns `unresolvedClockTicksInterval()` (`{ClockTicks{1}, ClockTicks{0}}`) if @p tick,
 * `params.pre`, or `params.post` holds the unresolved `int64_t::min()` sentinel or if
 * `params.pre + params.post < 0` (which yields an inverted window `start > end`). Otherwise clamps
 * both endpoints to `[int64_t::min() + 1, int64_t::max()]` without signed overflow.
 */
[[nodiscard]] ClockTicksInterval tickToInterval(
        ClockTicks const & tick,
        TickToIntervalParams const & params) noexcept;

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TICK_TO_INTERVAL_HPP

/**
 * @file TemporalGapSegmentation.hpp
 * @brief Physical `ClockTicks`-based temporal continuity partitioning over `(TimeIndexStorage, TimeFrame)`
 *
 * Partitions any time-indexed storage range `[0, storage.size())` into maximal contiguous
 * storage-index segments `[begin_idx, end_idx)` where every adjacent pair of stored samples is
 * separated by at most `max_step_ticks` in physical `ClockTicks`. Because continuity is evaluated
 * in physical `ClockTicks` rather than bare `TimeFrameIndex` deltas, this detects both container-level
 * missing indices (`SparseTimeIndexStorage`) and clock-level hardware dropouts or trial pauses
 * encoded inside a non-uniform `TimeFrame`, while preserving an $O(1)$ fast path for dense storage
 * on uniform or bounded-step clocks.
 *
 * @note Pure Tier-0 temporal geometry: independent of data payloads, interpolation or filtering
 *       policies, provenance records, and rendering.
 */
#ifndef TIMEFRAME_TEMPORAL_GAP_SEGMENTATION_HPP
#define TIMEFRAME_TEMPORAL_GAP_SEGMENTATION_HPP

#include "ClockTicks.hpp"
#include "TimeFrame.hpp"
#include "TimeIndexStorage.hpp"

#include <cstddef>
#include <optional>
#include <vector>

namespace Neuralyzer::Time {

/**
 * @brief Configuration specifying when two consecutive stored samples are separated by a physical `ClockTicks` gap.
 */
struct ClockTicksGapSpec {
    /// Explicit maximum allowed physical step in `ClockTicks` between adjacent stored samples.
    /// When `std::nullopt`, derived automatically from `TimeFrame::stepSummary().nominal_step_ticks`.
    std::optional<ClockTicks> max_step_ticks = std::nullopt;

    /// Multiplier applied to `TimeFrame::stepSummary().nominal_step_ticks` when `max_step_ticks` is unset
    /// (clamped to `>= 1.0`; uses `floor(nominal * multiplier)` clamped `>= nominal` so `1.5` catches
    /// single dropped frames even on 1-tick/frame clocks).
    double cadence_multiplier = 1.5;

    /// When `true`, disables gap splitting and treats the entire storage as a single segment `[0, N)`.
    bool ignore_gaps = false;

    [[nodiscard]] bool operator==(ClockTicksGapSpec const &) const noexcept = default;
};

/**
 * @brief Half-open contiguous storage-index range `[begin_idx, end_idx)` with no internal `ClockTicks` gap.
 */
struct ContiguousIndexSegment {
    std::size_t begin_idx{0U};
    std::size_t end_idx{0U};

    [[nodiscard]] constexpr std::size_t size() const noexcept {
        return (end_idx > begin_idx) ? (end_idx - begin_idx) : 0U;
    }
    [[nodiscard]] constexpr bool empty() const noexcept { return begin_idx >= end_idx; }
    [[nodiscard]] constexpr bool operator==(ContiguousIndexSegment const &) const noexcept = default;
};

/**
 * @brief Resolve the effective maximum contiguous step in `ClockTicks` for @p spec and @p clock.
 *
 * Returns `std::nullopt` when `spec.ignore_gaps` is `true`. When `spec.max_step_ticks` is unset
 * and @p clock is `nullptr` or has `< 2` frames (or non-positive nominal cadence), falls back to a
 * nominal step of `1` tick per index.
 */
[[nodiscard]] std::optional<ClockTicks> resolveMaxStepTicks(
        ClockTicksGapSpec const & spec,
        TimeFrame const * clock) noexcept;

/**
 * @brief Partition `[0, storage.size())` into maximal contiguous `ClockTicks` segments.
 *
 * Takes an $O(1)$ single-segment fast path when `spec.ignore_gaps` is `true`, or when @p storage
 * is a `DenseTimeIndexStorage` whose in-bounds `TimeFrame` satisfies `0 <= min_step_ticks` and
 * `max_step_ticks <= resolved_max_step` (covering all uniform and bounded-jitter dense clocks).
 * When @p clock is `nullptr` or empty, each `TimeFrameIndex` value is treated directly as
 * `ClockTicks` (`1` tick per index). When @p clock is non-empty and an index falls outside
 * `[0, total_frames)`, timestamps are linearly extrapolated with overflow-clamped `int64_t`
 * arithmetic using the local boundary step (`max(1, t[1] - t[0])` below frame `0`,
 * `max(1, t[N - 1] - t[N - 2])` past frame `N - 1`, or `1` tick/index when `total_frames == 1`).
 *
 * @post Returned segments are non-empty, sorted, disjoint, and cover `[0, storage.size())` exactly.
 */
[[nodiscard]] std::vector<ContiguousIndexSegment> partitionContiguousSegments(
        TimeIndexStorage const & storage,
        TimeFrame const * clock,
        ClockTicksGapSpec const & spec = {});

}// namespace Neuralyzer::Time

#endif// TIMEFRAME_TEMPORAL_GAP_SEGMENTATION_HPP

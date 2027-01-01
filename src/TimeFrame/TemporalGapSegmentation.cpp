/**
 * @file TemporalGapSegmentation.cpp
 * @brief Implementation of physical `ClockTicks`-based temporal continuity partitioning.
 */
#include "TemporalGapSegmentation.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace Neuralyzer::Time {

namespace {

[[nodiscard]] std::int64_t clampAddInt64(std::int64_t const a, std::int64_t const b) noexcept {
    if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return a + b;
}

[[nodiscard]] std::int64_t clampSubInt64(std::int64_t const a, std::int64_t const b) noexcept {
    if (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) {
        return std::numeric_limits<std::int64_t>::min();
    }
    if (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return a - b;
}

[[nodiscard]] std::int64_t clampMulNonNegInt64(
        std::int64_t const non_neg_a,
        std::int64_t const non_neg_b) noexcept {
    if (non_neg_a <= 0 || non_neg_b <= 0) {
        return 0;
    }
    if (non_neg_a > std::numeric_limits<std::int64_t>::max() / non_neg_b) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return non_neg_a * non_neg_b;
}

struct ClockBoundaryExtrapolator {
    TimeFrame const * clock = nullptr;
    std::int64_t total_frames = 0;
    std::int64_t t0 = 0;
    std::int64_t step0 = 1;
    std::int64_t t_last = 0;
    std::int64_t step_end = 1;

    explicit ClockBoundaryExtrapolator(TimeFrame const * tf) noexcept
        : clock(tf),
          total_frames(tf != nullptr ? static_cast<std::int64_t>(tf->getTotalFrameCount()) : 0) {
        if (clock != nullptr && total_frames > 0) {
            t0 = clock->getTimeAtIndex(TimeFrameIndex{0}).getValue();
            t_last = clock->getTimeAtIndex(TimeFrameIndex{total_frames - 1}).getValue();
            if (total_frames >= 2) {
                std::int64_t const t1 = clock->getTimeAtIndex(TimeFrameIndex{1}).getValue();
                std::int64_t const t_prev =
                        clock->getTimeAtIndex(TimeFrameIndex{total_frames - 2}).getValue();
                step0 = std::max<std::int64_t>(1, clampSubInt64(t1, t0));
                step_end = std::max<std::int64_t>(1, clampSubInt64(t_last, t_prev));
            }
        }
    }

    [[nodiscard]] std::int64_t lookupTicks(TimeFrameIndex const idx) const noexcept {
        std::int64_t const raw = idx.getValue();
        if (clock == nullptr || total_frames <= 0) {
            return raw;
        }
        if (raw >= 0 && raw < total_frames) {
            return clock->getTimeAtIndex(idx).getValue();
        }
        if (raw < 0) {
            std::int64_t const deficit = clampSubInt64(0, raw);
            return clampSubInt64(t0, clampMulNonNegInt64(deficit, step0));
        }
        std::int64_t const excess = clampSubInt64(raw, total_frames - 1);
        return clampAddInt64(t_last, clampMulNonNegInt64(excess, step_end));
    }
};

template<typename IndexAtFn>
[[nodiscard]] std::vector<ContiguousIndexSegment> scanContiguousSegments(
        std::size_t const n,
        TimeFrame const * clock,
        std::int64_t const max_step,
        IndexAtFn && index_at) {
    ClockBoundaryExtrapolator const extrapolator(clock);

    std::vector<ContiguousIndexSegment> segments;
    std::size_t seg_start = 0U;
    std::int64_t prev_ticks = extrapolator.lookupTicks(index_at(0U));

    for (std::size_t i = 1U; i < n; ++i) {
        std::int64_t const curr_ticks = extrapolator.lookupTicks(index_at(i));
        bool const is_gap = (curr_ticks < prev_ticks) ||
                            ((curr_ticks - prev_ticks) > max_step);
        if (is_gap) {
            segments.push_back(ContiguousIndexSegment{.begin_idx = seg_start, .end_idx = i});
            seg_start = i;
        }
        prev_ticks = curr_ticks;
    }

    segments.push_back(ContiguousIndexSegment{.begin_idx = seg_start, .end_idx = n});
    return segments;
}

}// namespace

std::optional<ClockTicks> resolveMaxStepTicks(
        ClockTicksGapSpec const & spec,
        TimeFrame const * clock) noexcept {
    if (spec.ignore_gaps) {
        return std::nullopt;
    }

    if (spec.max_step_ticks.has_value()) {
        return ClockTicks{std::max<std::int64_t>(0, spec.max_step_ticks->getValue())};
    }

    std::int64_t nominal = 1;
    if (clock != nullptr && clock->getTotalFrameCount() >= 2) {
        std::int64_t const clock_nominal = clock->stepSummary().nominal_step_ticks.getValue();
        if (clock_nominal > 0) {
            nominal = clock_nominal;
        }
    }

    double const mult = (std::isfinite(spec.cadence_multiplier) && spec.cadence_multiplier >= 1.0)
                                ? spec.cadence_multiplier
                                : 1.0;
    double const scaled = std::floor(static_cast<double>(nominal) * mult);
    constexpr double kMaxInt64AsDouble = 9223372036854774784.0;// Largest exact double <= INT64_MAX
    if (!std::isfinite(scaled) || scaled >= kMaxInt64AsDouble) {
        return ClockTicks{std::numeric_limits<std::int64_t>::max()};
    }

    std::int64_t const resolved = std::max(nominal, static_cast<std::int64_t>(scaled));
    return ClockTicks{resolved};
}

std::vector<ContiguousIndexSegment> partitionContiguousSegments(
        TimeIndexStorage const & storage,
        TimeFrame const * clock,
        ClockTicksGapSpec const & spec) {
    std::size_t const n = storage.size();
    if (n == 0U) {
        return {};
    }
    if (n == 1U) {
        return {ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 1U}};
    }

    auto const max_step_opt = resolveMaxStepTicks(spec, clock);
    if (!max_step_opt.has_value()) {
        return {ContiguousIndexSegment{.begin_idx = 0U, .end_idx = n}};
    }
    std::int64_t const max_step = max_step_opt->getValue();

    // O(1) fast path for DenseTimeIndexStorage on clockless or bounded-step TimeFrames.
    if (auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&storage)) {
        std::int64_t const start_val = dense->getStartIndex().getValue();
        if (clock == nullptr || clock->getTotalFrameCount() <= 0) {
            if (max_step >= 1) {
                return {ContiguousIndexSegment{.begin_idx = 0U, .end_idx = n}};
            }
        } else {
            auto const total_frames = static_cast<std::int64_t>(clock->getTotalFrameCount());
            bool const in_bounds =
                    (start_val >= 0) &&
                    (static_cast<std::uint64_t>(start_val) + static_cast<std::uint64_t>(n) <=
                     static_cast<std::uint64_t>(total_frames));
            if (in_bounds) {
                ClockStepSummary const & summary = clock->stepSummary();
                if (summary.min_step_ticks.getValue() >= 0 &&
                    summary.max_step_ticks.getValue() <= max_step) {
                    return {ContiguousIndexSegment{.begin_idx = 0U, .end_idx = n}};
                }
            }
        }

        return scanContiguousSegments(
                n, clock, max_step, [start_val](std::size_t const i) noexcept {
                    return TimeFrameIndex{start_val + static_cast<std::int64_t>(i)};
                });
    }

    if (auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(&storage)) {
        auto const & indices = sparse->getTimeIndices();
        return scanContiguousSegments(
                n, clock, max_step, [&indices](std::size_t const i) noexcept {
                    return indices[i];
                });
    }

    return scanContiguousSegments(
            n, clock, max_step, [&storage](std::size_t const i) {
                return storage.getTimeFrameIndexAt(i);
            });
}

}// namespace Neuralyzer::Time

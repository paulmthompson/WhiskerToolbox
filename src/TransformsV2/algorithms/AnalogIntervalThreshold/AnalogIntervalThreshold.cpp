/**
 * @file AnalogIntervalThreshold.cpp
 * @brief Implementation of `ClockTicks`-aware and `GapSegmentsTag`-driven analog interval threshold detection
 */
#include "AnalogIntervalThreshold.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TemporalGapSegmentation.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/SegmentGapPolicy.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

namespace {

[[nodiscard]] std::int64_t lookupTicksForFrame(
        TimeFrameIndex const tfi,
        TimeFrame const * clock,
        std::int64_t const total_frames) noexcept {
    std::int64_t const raw = tfi.getValue();
    if (clock != nullptr && raw >= 0 && raw < total_frames) {
        return clock->getTimeAtIndex(tfi).getValue();
    }
    return raw;
}

struct IntervalScanConfig {
    double min_duration_ticks{0.0};
    double lockout_ticks{0.0};
    bool treat_missing_as_zero{true};
    bool zero_meets_threshold{false};
};

template<typename PredFn, typename IndexAtFn>
[[nodiscard]] bool scanThresholdIntervals(
        std::span<float const> values,
        std::span<Neuralyzer::Time::ContiguousIndexSegment const> segments,
        TimeFrame const * clock,
        IntervalScanConfig const & cfg,
        ComputeContext const & ctx,
        PredFn && pred,
        IndexAtFn && index_at,
        std::vector<TimeFrameInterval> & out_intervals) {
    std::size_t const total_samples = values.size();
    auto const total_frames =
            (clock != nullptr) ? static_cast<std::int64_t>(clock->getTotalFrameCount()) : 0;

    bool in_interval = false;
    TimeFrameIndex interval_start_tfi{0};
    std::int64_t interval_start_ticks{0};
    std::optional<std::int64_t> last_interval_end_ticks;

    auto const try_emit = [&](TimeFrameIndex const start_tfi,
                              std::int64_t const start_ticks,
                              TimeFrameIndex const end_tfi,
                              std::int64_t const end_ticks) {
        if (static_cast<double>(end_ticks - start_ticks + 1) >= cfg.min_duration_ticks) {
            out_intervals.push_back(TimeFrameInterval{start_tfi, end_tfi});
        }
        last_interval_end_ticks = end_ticks;
    };

    auto const outside_lockout = [&](std::int64_t const start_ticks) noexcept -> bool {
        return !last_interval_end_ticks.has_value() ||
               static_cast<double>(start_ticks - *last_interval_end_ticks) >= cfg.lockout_ticks;
    };

    constexpr std::size_t kCheckMask = 4095U;
    std::size_t processed = 0U;

    for (std::size_t seg_idx = 0U; seg_idx < segments.size(); ++seg_idx) {
        auto const & seg = segments[seg_idx];
        if (seg.empty()) {
            continue;
        }

        // Handle physical ClockTicks gap between previous segment and current segment
        if (seg_idx > 0U && cfg.treat_missing_as_zero) {
            std::size_t const prev_sample_idx = segments[seg_idx - 1U].end_idx - 1U;
            TimeFrameIndex const prev_tfi = index_at(prev_sample_idx);
            TimeFrameIndex const curr_tfi = index_at(seg.begin_idx);
            std::int64_t const prev_ticks = lookupTicksForFrame(prev_tfi, clock, total_frames);

            if (in_interval && !cfg.zero_meets_threshold) {
                try_emit(interval_start_tfi, interval_start_ticks, prev_tfi, prev_ticks);
                in_interval = false;
            } else if (!in_interval && cfg.zero_meets_threshold &&
                       curr_tfi.getValue() > prev_tfi.getValue() + 1) {
                TimeFrameIndex const gap_first_tfi{prev_tfi.getValue() + 1};
                std::int64_t const gap_first_ticks =
                        lookupTicksForFrame(gap_first_tfi, clock, total_frames);
                if (outside_lockout(gap_first_ticks)) {
                    interval_start_tfi = gap_first_tfi;
                    interval_start_ticks = gap_first_ticks;
                    in_interval = true;
                }
            }

            // If we entered or stayed in an interval through a zero-meets-threshold gap and the
            // first sample of the new segment drops below threshold, close at the end of the gap.
            if (in_interval && cfg.zero_meets_threshold && !pred(values[seg.begin_idx])) {
                TimeFrameIndex const gap_end_tfi =
                        (curr_tfi.getValue() > prev_tfi.getValue() + 1)
                                ? TimeFrameIndex{curr_tfi.getValue() - 1}
                                : prev_tfi;
                std::int64_t const gap_end_ticks =
                        lookupTicksForFrame(gap_end_tfi, clock, total_frames);
                try_emit(interval_start_tfi, interval_start_ticks, gap_end_tfi, gap_end_ticks);
                in_interval = false;
            }
        }

        // Branch-lean inner scan across contiguous segment (zero gap checks inside!)
        for (std::size_t i = seg.begin_idx; i < seg.end_idx; ++i) {
            if ((processed & kCheckMask) == 0U) {
                if (ctx.shouldCancel()) {
                    return false;
                }
                int const progress = 20 + static_cast<int>((processed * 70U) / total_samples);
                ctx.reportProgress(progress);
            }
            ++processed;

            bool const met = pred(values[i]);
            if (met == in_interval) {
                continue;
            }

            if (met) {
                TimeFrameIndex const tfi = index_at(i);
                std::int64_t const ticks = lookupTicksForFrame(tfi, clock, total_frames);
                if (outside_lockout(ticks)) {
                    interval_start_tfi = tfi;
                    interval_start_ticks = ticks;
                    in_interval = true;
                }
            } else {
                // Closing an interval at the preceding sample
                TimeFrameIndex const end_tfi =
                        (i > seg.begin_idx)
                                ? index_at(i - 1U)
                                : ((seg_idx > 0U) ? index_at(segments[seg_idx - 1U].end_idx - 1U)
                                                  : interval_start_tfi);
                std::int64_t const end_ticks = lookupTicksForFrame(end_tfi, clock, total_frames);
                try_emit(interval_start_tfi, interval_start_ticks, end_tfi, end_ticks);
                in_interval = false;
            }
        }
    }

    if (in_interval) {
        TimeFrameIndex const last_tfi = index_at(total_samples - 1U);
        std::int64_t const last_ticks = lookupTicksForFrame(last_tfi, clock, total_frames);
        try_emit(interval_start_tfi, interval_start_ticks, last_tfi, last_ticks);
    }

    return true;
}

template<typename PredFn>
[[nodiscard]] bool dispatchStorageAndScanIntervals(
        std::span<float const> values,
        TimeIndexStorage const & time_storage,
        std::span<Neuralyzer::Time::ContiguousIndexSegment const> segments,
        TimeFrame const * clock,
        IntervalScanConfig const & cfg,
        ComputeContext const & ctx,
        PredFn && pred,
        std::vector<TimeFrameInterval> & out_intervals) {
    if (auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&time_storage)) {
        std::int64_t const start = dense->getStartIndex().getValue();
        return scanThresholdIntervals(
                values,
                segments,
                clock,
                cfg,
                ctx,
                std::forward<PredFn>(pred),
                [start](std::size_t const i) noexcept {
                    return TimeFrameIndex{start + static_cast<std::int64_t>(i)};
                },
                out_intervals);
    }
    if (auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(&time_storage)) {
        auto const & indices = sparse->getTimeIndices();
        return scanThresholdIntervals(
                values,
                segments,
                clock,
                cfg,
                ctx,
                std::forward<PredFn>(pred),
                [&indices](std::size_t const i) noexcept { return indices[i]; },
                out_intervals);
    }
    return scanThresholdIntervals(
            values,
            segments,
            clock,
            cfg,
            ctx,
            std::forward<PredFn>(pred),
            [&time_storage](std::size_t const i) { return time_storage.getTimeFrameIndexAt(i); },
            out_intervals);
}

}// namespace

std::shared_ptr<DigitalIntervalSeries> analogIntervalThreshold(
        AnalogTimeSeries const & input,
        AnalogIntervalThresholdParams const & params,
        ComputeContext const & ctx) {
    std::size_t const n = input.getNumSamples();
    auto const & time_storage = input.getTimeStorage();
    if (n == 0U || !time_storage || time_storage->size() != n) {
        ctx.reportProgress(100);
        auto empty = std::make_shared<DigitalIntervalSeries>();
        if (auto tf = input.getTimeFrame()) {
            empty->setTimeFrame(std::move(tf));
        }
        return empty;
    }

    ctx.reportProgress(10);

    std::vector<float> fallback_values;
    std::span<float const> values = input.getAnalogTimeSeries();
    if (values.empty()) {
        fallback_values.reserve(n);
        for (auto const & sample: input.getAllSamples()) {
            fallback_values.push_back(sample.value());
        }
        values = fallback_values;
    }

    bool const treat_missing_as_zero =
            (params.missing_data_mode == AnalogIntervalThresholdParams::MissingDataMode::treat_as_zero) &&
            params.gap_policy.respect_gaps;

    std::vector<Neuralyzer::Time::ContiguousIndexSegment> single_segment;
    std::shared_ptr<std::vector<Neuralyzer::Time::ContiguousIndexSegment> const> cached_segments;
    std::span<Neuralyzer::Time::ContiguousIndexSegment const> segments;

    if (treat_missing_as_zero) {
        cached_segments = detail::queryContiguousSegments(input, params.gap_policy, ctx);
        if (!cached_segments || cached_segments->empty()) {
            ctx.reportProgress(100);
            auto empty = std::make_shared<DigitalIntervalSeries>();
            if (auto tf = input.getTimeFrame()) {
                empty->setTimeFrame(std::move(tf));
            }
            return empty;
        }
        segments = *cached_segments;
    } else {
        single_segment.push_back(
                Neuralyzer::Time::ContiguousIndexSegment{.begin_idx = 0U, .end_idx = n});
        segments = single_segment;
    }

    ctx.reportProgress(20);

    float const threshold = params.threshold_value;
    TimeFrame const * const clock = input.getTimeFrame().get();

    IntervalScanConfig cfg{
            .min_duration_ticks = static_cast<double>(params.min_duration.value()),
            .lockout_ticks = static_cast<double>(params.lockout_time.value()),
            .treat_missing_as_zero = treat_missing_as_zero,
            .zero_meets_threshold = false};

    std::vector<TimeFrameInterval> intervals;
    bool completed = false;
    switch (params.direction) {
        case AnalogIntervalThresholdParams::Direction::positive:
            cfg.zero_meets_threshold = (0.0f > threshold);
            completed = dispatchStorageAndScanIntervals(
                    values,
                    *time_storage,
                    segments,
                    clock,
                    cfg,
                    ctx,
                    [threshold](float const v) noexcept { return v > threshold; },
                    intervals);
            break;
        case AnalogIntervalThresholdParams::Direction::negative:
            cfg.zero_meets_threshold = (0.0f < threshold);
            completed = dispatchStorageAndScanIntervals(
                    values,
                    *time_storage,
                    segments,
                    clock,
                    cfg,
                    ctx,
                    [threshold](float const v) noexcept { return v < threshold; },
                    intervals);
            break;
        case AnalogIntervalThresholdParams::Direction::absolute: {
            float const abs_threshold = std::abs(threshold);
            cfg.zero_meets_threshold = (0.0f > abs_threshold);
            completed = dispatchStorageAndScanIntervals(
                    values,
                    *time_storage,
                    segments,
                    clock,
                    cfg,
                    ctx,
                    [abs_threshold](float const v) noexcept { return std::abs(v) > abs_threshold; },
                    intervals);
            break;
        }
    }

    if (!completed) {
        auto empty = std::make_shared<DigitalIntervalSeries>();
        if (auto tf = input.getTimeFrame()) {
            empty->setTimeFrame(std::move(tf));
        }
        return empty;
    }

    ctx.reportProgress(100);
    bool has_adjacent_frame_split = false;
    for (std::size_t k = 1U; k < intervals.size(); ++k) {
        if (intervals[k - 1U].end.getValue() + 1 >= intervals[k].start.getValue()) {
            has_adjacent_frame_split = true;
            break;
        }
    }
    if (has_adjacent_frame_split) {
        return DigitalIntervalSeries::createOverlapping(std::move(intervals), input.getTimeFrame());
    }
    auto result = std::make_shared<DigitalIntervalSeries>(std::move(intervals));
    if (auto tf = input.getTimeFrame()) {
        result->setTimeFrame(std::move(tf));
    }
    return result;
}

void annotateAnalogIntervalThresholdSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "threshold_value").tooltip = "Signal threshold for interval detection";
    requireField(schema, "direction").tooltip =
            "Crossing direction: positive (> threshold), negative (< threshold), or absolute (|x| > |threshold|)";
    auto & lockout = requireField(schema, "lockout_time");
    lockout.display_name = "Lockout Time (ClockTicks)";
    lockout.tooltip =
            "Minimum physical ClockTicks after an interval ends before a new interval can start";
    auto & min_dur = requireField(schema, "min_duration");
    min_dur.display_name = "Min Duration (ClockTicks)";
    min_dur.tooltip =
            "Minimum inclusive physical ClockTicks duration required for an interval to be kept";
    requireField(schema, "missing_data_mode").tooltip =
            "treat_as_zero splits intervals at ClockTicks gaps (using Gap Policy); ignore bridges gaps";
    annotateSegmentGapPolicySchema(schema, "gap_policy");
}

}// namespace Neuralyzer::Transforms::V2

/**
 * @file DerivedTimeFrame.cpp
 * @brief Implementation of in-memory linear, derived, and upsampled `TimeFrame` builders.
 */

#include "DerivedTimeFrame.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace {

constexpr std::int64_t kMaxSynthesizedFrameCount = 10'000'000;

}// namespace

std::shared_ptr<TimeFrame> createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions const & options) {
    if (!options.source_timeframe) {
        spdlog::error("createDerivedTimeFrame(intervals): source_timeframe is null");
        return nullptr;
    }
    if (!options.interval_series) {
        spdlog::error("createDerivedTimeFrame(intervals): interval_series is null");
        return nullptr;
    }
    std::size_t const num_intervals = options.interval_series->size();
    if (num_intervals == 0U) {
        spdlog::error("createDerivedTimeFrame(intervals): interval_series is empty");
        return nullptr;
    }
    if (num_intervals > static_cast<std::size_t>(kMaxSynthesizedFrameCount)) {
        spdlog::error(
                "createDerivedTimeFrame(intervals): interval count ({}) exceeds maximum allowed ({})",
                num_intervals,
                kMaxSynthesizedFrameCount);
        return nullptr;
    }
    int const source_frames = options.source_timeframe->getTotalFrameCount();
    if (source_frames <= 0) {
        spdlog::error("createDerivedTimeFrame(intervals): source_timeframe is empty");
        return nullptr;
    }

    std::vector<ClockTicks> derived_times;
    derived_times.reserve(num_intervals);

    for (std::size_t i = 0U; i < num_intervals; ++i) {
        TimeFrameInterval const stored = options.interval_series->getStoredInterval(i);
        TimeFrameIndex const stored_index =
                (options.edge == IntervalEdge::START) ? stored.start : stored.end;
        if (stored_index.getValue() < 0 ||
            stored_index.getValue() >= static_cast<std::int64_t>(source_frames)) {
            spdlog::error(
                    "createDerivedTimeFrame(intervals): interval {} {} index ({}) is out of bounds for source_timeframe ([0, {}))",
                    i,
                    options.edge == IntervalEdge::START ? "start" : "end",
                    stored_index.getValue(),
                    source_frames);
            return nullptr;
        }
        derived_times.push_back(options.source_timeframe->getTimeAtIndex(stored_index));
    }

    if (!std::ranges::is_sorted(derived_times)) {
        spdlog::error(
                "createDerivedTimeFrame(intervals): derived ClockTicks are not monotonic non-decreasing");
        return nullptr;
    }

    return std::make_shared<TimeFrame>(std::move(derived_times));
}

std::shared_ptr<TimeFrame> createDerivedTimeFrame(DerivedTimeFrameFromEventsOptions const & options) {
    if (!options.source_timeframe) {
        spdlog::error("createDerivedTimeFrame(events): source_timeframe is null");
        return nullptr;
    }
    if (!options.event_series) {
        spdlog::error("createDerivedTimeFrame(events): event_series is null");
        return nullptr;
    }
    if (options.event_series->storesRelativeTimes()) {
        spdlog::error("createDerivedTimeFrame(events): relative-time DigitalEventSeries cannot index source_timeframe");
        return nullptr;
    }
    std::size_t const num_events = options.event_series->size();
    if (num_events == 0U) {
        spdlog::error("createDerivedTimeFrame(events): event_series is empty");
        return nullptr;
    }
    if (num_events > static_cast<std::size_t>(kMaxSynthesizedFrameCount)) {
        spdlog::error(
                "createDerivedTimeFrame(events): event count ({}) exceeds maximum allowed ({})",
                num_events,
                kMaxSynthesizedFrameCount);
        return nullptr;
    }
    int const source_frames = options.source_timeframe->getTotalFrameCount();
    if (source_frames <= 0) {
        spdlog::error("createDerivedTimeFrame(events): source_timeframe is empty");
        return nullptr;
    }

    std::vector<ClockTicks> derived_times;
    derived_times.reserve(num_events);

    for (std::size_t i = 0U; i < num_events; ++i) {
        TimeFrameIndex const stored_index = options.event_series->getStoredEvent(i);
        if (stored_index.getValue() < 0 ||
            stored_index.getValue() >= static_cast<std::int64_t>(source_frames)) {
            spdlog::error(
                    "createDerivedTimeFrame(events): event {} index ({}) is out of bounds for source_timeframe ([0, {}))",
                    i,
                    stored_index.getValue(),
                    source_frames);
            return nullptr;
        }
        derived_times.push_back(options.source_timeframe->getTimeAtIndex(stored_index));
    }

    if (!std::ranges::is_sorted(derived_times)) {
        spdlog::error(
                "createDerivedTimeFrame(events): derived ClockTicks are not monotonic non-decreasing");
        return nullptr;
    }

    return std::make_shared<TimeFrame>(std::move(derived_times));
}

std::shared_ptr<TimeFrame> createLinearTimeFrame(LinearTimeFrameOptions const & options) {
    if (options.count <= 0) {
        spdlog::error("createLinearTimeFrame: count must be > 0, got {}", options.count);
        return nullptr;
    }
    if (options.count > kMaxSynthesizedFrameCount) {
        spdlog::error(
                "createLinearTimeFrame: count ({}) exceeds maximum allowed ({})",
                options.count,
                kMaxSynthesizedFrameCount);
        return nullptr;
    }
    if (options.step_ticks <= 0) {
        spdlog::error("createLinearTimeFrame: step_ticks must be > 0, got {}", options.step_ticks);
        return nullptr;
    }

    std::int64_t const max_steps = options.count - 1;
    if (max_steps > 0) {
        if (max_steps > std::numeric_limits<std::int64_t>::max() / options.step_ticks) {
            spdlog::error(
                    "createLinearTimeFrame: (count - 1) * step_ticks overflows int64_t (count={}, step_ticks={})",
                    options.count,
                    options.step_ticks);
            return nullptr;
        }
        std::int64_t const span = max_steps * options.step_ticks;
        if (options.start_tick > 0 &&
            span > std::numeric_limits<std::int64_t>::max() - options.start_tick) {
            spdlog::error(
                    "createLinearTimeFrame: start_tick + (count - 1) * step_ticks overflows int64_t (start_tick={}, span={})",
                    options.start_tick,
                    span);
            return nullptr;
        }
    }

    std::vector<ClockTicks> times;
    times.reserve(static_cast<std::size_t>(options.count));
    for (std::int64_t k = 0; k < options.count; ++k) {
        times.emplace_back(options.start_tick + k * options.step_ticks);
    }

    return std::make_shared<TimeFrame>(std::move(times));
}

std::shared_ptr<TimeFrame> createUpsampledTimeFrame(DerivedTimeFrameFromUpsamplingOptions const & options) {
    if (!options.source_timeframe) {
        spdlog::error("createUpsampledTimeFrame: source_timeframe is null");
        return nullptr;
    }
    if (options.upsampling_factor <= 0) {
        spdlog::error("createUpsampledTimeFrame: upsampling_factor must be > 0, got {}", options.upsampling_factor);
        return nullptr;
    }

    int const n = options.source_timeframe->getTotalFrameCount();

    if (n <= 1) {
        std::vector<ClockTicks> times;
        times.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            times.push_back(options.source_timeframe->getTimeAtIndex(TimeFrameIndex(i)));
        }
        return std::make_shared<TimeFrame>(std::move(times));
    }

    int const factor = options.upsampling_factor;
    constexpr auto kMaxUpsampledFrameCount = static_cast<std::uint64_t>(kMaxSynthesizedFrameCount);
    std::uint64_t const output_size_u64 =
            static_cast<std::uint64_t>(n - 1) * static_cast<std::uint64_t>(factor) + 1ULL;
    if (output_size_u64 > kMaxUpsampledFrameCount) {
        spdlog::error(
                "createUpsampledTimeFrame: output size ({}) exceeds maximum allowed ({})",
                output_size_u64,
                kMaxUpsampledFrameCount);
        return nullptr;
    }
    auto const output_size = static_cast<std::size_t>(output_size_u64);
    std::vector<ClockTicks> upsampled_times;
    upsampled_times.reserve(output_size);

    for (int i = 0; i < n - 1; ++i) {
        ClockTicks const t_curr = options.source_timeframe->getTimeAtIndex(TimeFrameIndex(i));
        ClockTicks const t_next = options.source_timeframe->getTimeAtIndex(TimeFrameIndex(i + 1));

        for (int j = 0; j < factor; ++j) {
            double const interpolated =
                    static_cast<double>(t_curr.getValue()) +
                    static_cast<double>(j) *
                            (static_cast<double>(t_next.getValue()) - static_cast<double>(t_curr.getValue())) /
                            static_cast<double>(factor);
            upsampled_times.emplace_back(static_cast<std::int64_t>(std::round(interpolated)));
        }
    }

    upsampled_times.push_back(
            options.source_timeframe->getTimeAtIndex(TimeFrameIndex(n - 1)));

    if (!std::ranges::is_sorted(upsampled_times)) {
        spdlog::error(
                "createUpsampledTimeFrame: upsampled ClockTicks are not monotonic non-decreasing");
        return nullptr;
    }

    return std::make_shared<TimeFrame>(std::move(upsampled_times));
}

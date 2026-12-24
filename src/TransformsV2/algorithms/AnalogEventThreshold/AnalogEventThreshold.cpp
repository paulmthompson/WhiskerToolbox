/**
 * @file AnalogEventThreshold.cpp
 * @brief Implementation of `ClockTicks`-lockout analog threshold event detection
 */
#include "AnalogEventThreshold.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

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

template<typename PredFn, typename IndexAtFn>
[[nodiscard]] bool scanThresholdEvents(
        std::span<float const> values,
        double const lockout_ticks,
        TimeFrame const * clock,
        ComputeContext const & ctx,
        PredFn && pred,
        IndexAtFn && index_at,
        std::vector<TimeFrameIndex> & out_events) {
    std::size_t const total_samples = values.size();
    auto const total_frames =
            (clock != nullptr) ? static_cast<std::int64_t>(clock->getTotalFrameCount()) : 0;
    bool const has_lockout = (lockout_ticks > 0.0);
    std::optional<std::int64_t> last_event_ticks;

    constexpr std::size_t kCheckMask = 4095U;
    for (std::size_t i = 0U; i < total_samples; ++i) {
        if ((i & kCheckMask) == 0U) {
            if (ctx.shouldCancel()) {
                return false;
            }
            ctx.reportProgress(static_cast<int>((i * 100U) / total_samples));
        }

        if (!pred(values[i])) {
            continue;
        }

        TimeFrameIndex const tfi = index_at(i);
        if (!has_lockout) {
            out_events.push_back(tfi);
            continue;
        }

        std::int64_t const curr_ticks = lookupTicksForFrame(tfi, clock, total_frames);
        if (!last_event_ticks.has_value() ||
            static_cast<double>(curr_ticks - *last_event_ticks) >= lockout_ticks) {
            out_events.push_back(tfi);
            last_event_ticks = curr_ticks;
        }
    }
    return true;
}

template<typename PredFn>
[[nodiscard]] bool dispatchStorageAndScan(
        std::span<float const> values,
        TimeIndexStorage const & time_storage,
        TimeFrame const * clock,
        double const lockout_ticks,
        ComputeContext const & ctx,
        PredFn && pred,
        std::vector<TimeFrameIndex> & out_events) {
    if (auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&time_storage)) {
        std::int64_t const start = dense->getStartIndex().getValue();
        return scanThresholdEvents(
                values,
                lockout_ticks,
                clock,
                ctx,
                std::forward<PredFn>(pred),
                [start](std::size_t const i) noexcept {
                    return TimeFrameIndex{start + static_cast<std::int64_t>(i)};
                },
                out_events);
    }
    if (auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(&time_storage)) {
        auto const & indices = sparse->getTimeIndices();
        return scanThresholdEvents(
                values,
                lockout_ticks,
                clock,
                ctx,
                std::forward<PredFn>(pred),
                [&indices](std::size_t const i) noexcept { return indices[i]; },
                out_events);
    }
    return scanThresholdEvents(
            values,
            lockout_ticks,
            clock,
            ctx,
            std::forward<PredFn>(pred),
            [&time_storage](std::size_t const i) { return time_storage.getTimeFrameIndexAt(i); },
            out_events);
}

}// namespace

std::shared_ptr<DigitalEventSeries> analogEventThreshold(
        AnalogTimeSeries const & input,
        AnalogEventThresholdParams const & params,
        ComputeContext const & ctx) {
    std::size_t const n = input.getNumSamples();
    auto const & time_storage = input.getTimeStorage();
    if (n == 0U || !time_storage || time_storage->size() != n) {
        ctx.reportProgress(100);
        auto empty = std::make_shared<DigitalEventSeries>();
        if (auto tf = input.getTimeFrame()) {
            empty->setTimeFrame(std::move(tf));
        }
        return empty;
    }

    std::vector<float> fallback_values;
    std::span<float const> values = input.getAnalogTimeSeries();
    if (values.empty()) {
        fallback_values.reserve(n);
        for (auto const & sample: input.getAllSamples()) {
            fallback_values.push_back(sample.value());
        }
        values = fallback_values;
    }

    float const threshold = params.threshold_value;
    auto const lockout_ticks = static_cast<double>(params.lockout_time.value());
    TimeFrame const * const clock = input.getTimeFrame().get();

    ctx.reportProgress(0);

    std::vector<TimeFrameIndex> events;
    bool completed = false;
    switch (params.direction) {
        case AnalogEventThresholdParams::Direction::positive:
            completed = dispatchStorageAndScan(
                    values,
                    *time_storage,
                    clock,
                    lockout_ticks,
                    ctx,
                    [threshold](float const v) noexcept { return v > threshold; },
                    events);
            break;
        case AnalogEventThresholdParams::Direction::negative:
            completed = dispatchStorageAndScan(
                    values,
                    *time_storage,
                    clock,
                    lockout_ticks,
                    ctx,
                    [threshold](float const v) noexcept { return v < threshold; },
                    events);
            break;
        case AnalogEventThresholdParams::Direction::absolute: {
            float const abs_threshold = std::abs(threshold);
            completed = dispatchStorageAndScan(
                    values,
                    *time_storage,
                    clock,
                    lockout_ticks,
                    ctx,
                    [abs_threshold](float const v) noexcept { return std::abs(v) > abs_threshold; },
                    events);
            break;
        }
    }

    if (!completed) {
        auto empty = std::make_shared<DigitalEventSeries>();
        if (auto tf = input.getTimeFrame()) {
            empty->setTimeFrame(std::move(tf));
        }
        return empty;
    }

    ctx.reportProgress(100);
    auto result = std::make_shared<DigitalEventSeries>(std::move(events));
    if (auto tf = input.getTimeFrame()) {
        result->setTimeFrame(std::move(tf));
    }
    return result;
}

void annotateAnalogEventThresholdSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "threshold_value").tooltip = "Signal threshold for event detection";
    requireField(schema, "direction").tooltip =
            "Crossing direction: positive (> threshold), negative (< threshold), or absolute (|x| > |threshold|)";
    auto & lockout = requireField(schema, "lockout_time");
    lockout.display_name = "Lockout Time (ClockTicks)";
    lockout.tooltip =
            "Minimum physical ClockTicks elapsed after a detected event before another event can fire";
}

}// namespace Neuralyzer::Transforms::V2::Examples

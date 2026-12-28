#include "analog_interval_peak.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "transforms/utils/variant_type_check.hpp"

#include <algorithm>
#include <iostream>
#include <limits>
#include <vector>

std::shared_ptr<DigitalEventSeries> find_interval_peaks(
        AnalogTimeSeries const * analog_time_series,
        IntervalPeakParams const & intervalPeakParams) {
    return find_interval_peaks(analog_time_series, intervalPeakParams, nullptr);
}

std::shared_ptr<DigitalEventSeries> find_interval_peaks(
        AnalogTimeSeries const * analog_time_series,
        IntervalPeakParams const & intervalPeakParams,
        ProgressCallback progressCallback) {

    // Input validation
    if (!analog_time_series) {
        std::cerr << "find_interval_peaks: Input AnalogTimeSeries is null" << std::endl;
        if (progressCallback) progressCallback(100);
        return std::make_shared<DigitalEventSeries>();
    }

    if (!intervalPeakParams.interval_series) {
        std::cerr << "find_interval_peaks: Interval series is null" << std::endl;
        if (progressCallback) progressCallback(100);
        return std::make_shared<DigitalEventSeries>();
    }

    auto intervals_view = intervalPeakParams.interval_series->view();
    auto const num_intervals = intervalPeakParams.interval_series->size();
    if (num_intervals == 0) {
        if (progressCallback) progressCallback(100);
        return std::make_shared<DigitalEventSeries>();
    }

    if (progressCallback) progressCallback(5);

    // Get the interval series timeframe (may be nullptr if not set)
    auto interval_timeframe = intervalPeakParams.interval_series->getTimeFrame();

    // Build search ranges based on search mode
    // Note: intervals are in their own TimeFrameIndex coordinate system
    std::vector<std::pair<TimeFrameIndex, TimeFrameIndex>> search_ranges;

    if (intervalPeakParams.search_mode == IntervalPeakParams::SearchMode::WITHIN_INTERVALS) {
        // Search within each interval: [start, end]
        for (auto const & interval_with_id: intervals_view) {
            auto const & interval = interval_with_id.value();
            TimeFrameIndex const start = interval_timeframe->getIndexAtTime(interval.start);
            TimeFrameIndex const end = interval_timeframe->getIndexAtTime(interval.end);
            search_ranges.emplace_back(start, end);
        }
    } else {
        // Search between interval starts: [start_i, start_{i+1})
        for (size_t i = 0; i < num_intervals - 1; ++i) {
            TimeFrameIndex const start = interval_timeframe->getIndexAtTime(intervals_view[i].value().start);
            TimeFrameIndex const end = interval_timeframe->getIndexAtTime(intervals_view[i + 1].value().start) - TimeFrameIndex{1};
            search_ranges.emplace_back(start, end);
        }
        // For the last interval, search from its start to its end
        auto const last_interval = intervals_view[num_intervals - 1].value();
        TimeFrameIndex const start = interval_timeframe->getIndexAtTime(last_interval.start);
        TimeFrameIndex const end = interval_timeframe->getIndexAtTime(last_interval.end);
        search_ranges.emplace_back(start, end);
    }

    if (progressCallback) progressCallback(10);

    // Check if analog data exists
    auto const & values = analog_time_series->getAnalogTimeSeries();
    if (values.empty()) {
        if (progressCallback) progressCallback(100);
        return std::make_shared<DigitalEventSeries>();
    }

    if (progressCallback) progressCallback(15);

    // Find peaks in each search range
    std::vector<TimeFrameIndex> peak_events;
    size_t const total_ranges = search_ranges.size();

    for (size_t range_idx = 0; range_idx < total_ranges; ++range_idx) {
        auto const & [range_start, range_end] = search_ranges[range_idx];

        TimeFrameIndex const start_index(range_start);
        TimeFrameIndex const end_index(range_end);

        // Project interval bounds into physical ClockTicks for cross-clock resolution
        auto const analog_tf = analog_time_series->getTimeFrame();
        TimeFrame const * range_tf =
                (interval_timeframe && interval_timeframe->getTotalFrameCount() > 0)
                        ? interval_timeframe.get()
                        : analog_tf.get();
        ClockTicksInterval const ticks_range =
                (analog_tf != nullptr && range_tf != nullptr && range_tf->getTotalFrameCount() > 0)
                        ? ClockTicksInterval{range_tf->getTimeAtIndex(start_index),
                                             range_tf->getTimeAtIndex(end_index)}
                        : ClockTicksInterval{ClockTicks{start_index.getValue()},
                                             ClockTicks{end_index.getValue()}};
        auto time_value_pair = analog_time_series->getTimeValueSpanInRange(ticks_range);

        auto const & data_span = time_value_pair.values;
        if (data_span.empty()) {
            // No data in this range, skip it
            continue;
        }

        // Find the peak value and its index within the span
        size_t peak_idx_in_span = 0;

        if (intervalPeakParams.peak_type == IntervalPeakParams::PeakType::MAXIMUM) {
            auto max_it = std::ranges::max_element(data_span);
            peak_idx_in_span = static_cast<size_t>(std::distance(data_span.begin(), max_it));
        } else {
            auto min_it = std::ranges::min_element(data_span);
            peak_idx_in_span = static_cast<size_t>(std::distance(data_span.begin(), min_it));
        }

        // Get the actual TimeFrameIndex for the peak from the time_indices iterator
        // The time_indices correspond to positions in the data_span
        // Note: time_iter is a unique_ptr<TimeIndexIterator>, so we need to dereference it
        auto time_iter = time_value_pair.time_indices.begin();
        for (size_t i = 0; i < peak_idx_in_span; ++i) {
            ++(*time_iter);
        }
        TimeFrameIndex const peak_time_index = **time_iter;

        // Peak indices are stored in the analog series coordinate system.
        peak_events.push_back(peak_time_index);

        // Report progress
        if (progressCallback && total_ranges > 0) {
            int const progress =
                    15 + static_cast<int>((static_cast<double>(range_idx + 1) * 80.0) /
                                          static_cast<double>(total_ranges));
            progressCallback(progress);
        }
    }

    // Attach a TimeFrame so view() can resolve stored indices to ClockTicks.
    //
    // Peak events are stored as analog TimeFrameIndex values. Prefer the analog
    // TimeFrame because stored indices live in that coordinate system; use the
    // interval TimeFrame only when analog has none. DataManager::setData owns
    // long-term TimeFrame assignment when the result is committed to a session.
    auto event_series = std::make_shared<DigitalEventSeries>(peak_events);
    if (auto analog_timeframe = analog_time_series->getTimeFrame()) {
        event_series->setTimeFrame(analog_timeframe);
    } else if (interval_timeframe) {
        event_series->setTimeFrame(interval_timeframe);
    }

    if (progressCallback) progressCallback(100);

    return event_series;
}

///////////////////////////////////////////////////////////////////////////////

std::string AnalogIntervalPeakOperation::getName() const {
    return "Interval Peak Detection";
}

std::type_index AnalogIntervalPeakOperation::getTargetInputTypeIndex() const {
    return typeid(std::shared_ptr<AnalogTimeSeries>);
}

bool AnalogIntervalPeakOperation::canApply(DataTypeVariant const & dataVariant) const {
    return canApplyToType<AnalogTimeSeries>(dataVariant);
}

std::unique_ptr<TransformParametersBase> AnalogIntervalPeakOperation::getDefaultParameters() const {
    return std::make_unique<IntervalPeakParams>();
}

DataTypeVariant AnalogIntervalPeakOperation::execute(
        DataTypeVariant const & dataVariant,
        TransformParametersBase const * transformParameters) {
    return execute(dataVariant, transformParameters, nullptr);
}

DataTypeVariant AnalogIntervalPeakOperation::execute(
        DataTypeVariant const & dataVariant,
        TransformParametersBase const * transformParameters,
        ProgressCallback progressCallback) {

    auto const * ptr_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&dataVariant);

    if (!ptr_ptr || !(*ptr_ptr)) {
        std::cerr << "AnalogIntervalPeakOperation::execute called with incompatible variant type or null data." << std::endl;
        if (progressCallback) progressCallback(100);
        return {};
    }

    AnalogTimeSeries const * analog_raw_ptr = (*ptr_ptr).get();

    IntervalPeakParams currentParams;

    if (transformParameters != nullptr) {
        auto const * specificParams = dynamic_cast<IntervalPeakParams const *>(transformParameters);

        if (specificParams) {
            currentParams = *specificParams;
        } else {
            std::cerr << "Warning: AnalogIntervalPeakOperation received incompatible parameter type! Using default parameters." << std::endl;
        }
    }

    std::shared_ptr<DigitalEventSeries> result = find_interval_peaks(
            analog_raw_ptr, currentParams, progressCallback);

    if (!result) {
        std::cerr << "AnalogIntervalPeakOperation::execute: 'find_interval_peaks' failed to produce a result." << std::endl;
        if (progressCallback) progressCallback(100);
        return {};
    }

    return result;
}

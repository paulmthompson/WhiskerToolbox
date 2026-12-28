#ifndef INTERVAL_EDGE_EXTRACTION_HPP
#define INTERVAL_EDGE_EXTRACTION_HPP

/**
 * @file IntervalEdgeExtraction.hpp
 * @brief Utility for extracting edge events from DigitalIntervalSeries
 *
 * Converts a DigitalIntervalSeries into a DigitalEventSeries by extracting
 * either the start or end times of each interval. The resulting event series
 * inherits the TimeFrame from the source interval series.
 *
 * This is used by EventPlotWidget to support plotting interval edges as
 * raster events without modifying the core rendering pipeline.
 */

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Plots/Common/PlotAlignmentWidget/Core/PlotAlignmentData.hpp"

#include <memory>
#include <utility>
#include <vector>

namespace Neuralyzer::Plots {

/**
 * @brief Extract edge events from a DigitalIntervalSeries
 *
 * Creates a new DigitalEventSeries containing either the start or end times
 * of each interval, depending on the specified edge type. The TimeFrame from
 * the source interval series is propagated to the result.
 *
 * @param intervals Source interval series to extract edges from
 * @param edge Which edge to extract (Beginning = start times, End = end times)
 * @return New DigitalEventSeries with one event per interval edge, or nullptr on error
 */
[[nodiscard]] inline std::shared_ptr<DigitalEventSeries> extractEdgeEvents(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        IntervalAlignmentType edge) {

    if (!intervals) {
        return nullptr;
    }

    std::vector<TimeFrameIndex> edges;
    edges.reserve(intervals->size());

    // Extract the appropriate edge from each interval
    for (size_t i = 0; i < intervals->size(); ++i) {
        auto const interval = intervals->getStoredInterval(i);
        if (edge == IntervalAlignmentType::Beginning) {
            edges.push_back(interval.start);
        } else {
            edges.push_back(interval.end);
        }
    }

    auto result = std::make_shared<DigitalEventSeries>(std::move(edges));

    // Propagate TimeFrame from the source interval series
    if (auto time_frame = intervals->getTimeFrame()) {
        result->setTimeFrame(std::move(time_frame));
    }

    return result;
}

}// namespace Neuralyzer::Plots

#endif// INTERVAL_EDGE_EXTRACTION_HPP

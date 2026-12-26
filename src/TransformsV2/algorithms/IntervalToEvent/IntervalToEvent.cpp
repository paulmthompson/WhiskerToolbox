/**
 * @file IntervalToEvent.cpp
 * @brief Extract DigitalEventSeries events from DigitalIntervalSeries alignment points
 */

#include "IntervalToEvent.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "core/ComputeContext.hpp"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Compute the event time for an interval at the selected alignment point
 *
 * @param interval Input interval in TimeFrameIndex space
 * @param point Which point within the interval to use
 * @return Event time as int64_t TimeFrameIndex value
 */
TimeFrameIndex eventTimeForInterval(TimeFrameInterval const & interval, IntervalEventPoint point) {
    switch (point) {
        case IntervalEventPoint::start:
            return interval.start;
        case IntervalEventPoint::end:
            return interval.end;
        case IntervalEventPoint::center:
            return TimeFrameIndex{(interval.start.getValue() + interval.end.getValue()) / 2};
    }
    return interval.start;
}

}// namespace Neuralyzer::Transforms::V2::Examples

namespace {

/**
 * @brief Create an empty DigitalEventSeries preserving the input TimeFrame
 *
 * @param time_frame TimeFrame shared pointer from the input series
 * @return Empty event series with TimeFrame set
 */
std::shared_ptr<DigitalEventSeries> makeEmptyResult(std::shared_ptr<TimeFrame> const & time_frame) {
    auto result = std::make_shared<DigitalEventSeries>();
    result->setTimeFrame(time_frame);
    return result;
}

[[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor buildSortedUniqueEventMapping(
        std::span<TimeFrameIndex const> raw_by_src,
        DigitalEventSeries const & sorted_result) {
    using Neuralyzer::Entity::Lineage::AffineBijection1To1;
    using Neuralyzer::Entity::Lineage::PiecewiseRunMap;

    std::size_t const src_count = raw_by_src.size();
    std::size_t const dst_count = sorted_result.size();

    bool strictly_increasing = (src_count == dst_count);
    if (strictly_increasing) {
        for (std::size_t i = 1U; i < src_count; ++i) {
            if (raw_by_src[i] <= raw_by_src[i - 1U]) {
                strictly_increasing = false;
                break;
            }
        }
    }
    if (strictly_increasing) {
        return AffineBijection1To1{.element_count = dst_count};
    }

    std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
    dst_src_pairs.reserve(src_count);
    for (std::size_t src_idx = 0U; src_idx < src_count; ++src_idx) {
        TimeFrameIndex const target = raw_by_src[src_idx];
        std::size_t lo = 0U;
        std::size_t hi = dst_count;
        while (lo < hi) {
            std::size_t const mid = lo + (hi - lo) / 2U;
            if (sorted_result.getStoredEvent(mid) < target) {
                lo = mid + 1U;
            } else {
                hi = mid;
            }
        }
        if (lo < dst_count && sorted_result.getStoredEvent(lo) == target) {
            dst_src_pairs.emplace_back(lo, src_idx);
        }
    }
    return PiecewiseRunMap::fromIndexPairs(dst_src_pairs);
}

}// namespace

namespace Neuralyzer::Transforms::V2::Examples {

std::shared_ptr<DigitalEventSeries> intervalToEvent(
        DigitalIntervalSeries const & input,
        IntervalToEventParams const & params,
        ComputeContext const & ctx) {
    auto const time_frame = input.getTimeFrame();

    if (input.size() == 0) {
        ctx.reportProgress(100);
        return makeEmptyResult(time_frame);
    }

    if (!time_frame) {
        return nullptr;
    }

    std::vector<TimeFrameIndex> events;
    events.reserve(input.size());

    std::size_t const total_intervals = input.size();
    std::size_t processed = 0;

    ctx.reportProgress(0);

    for (auto const & interval_with_id: input.view()) {
        if (processed % 100 == 0 && ctx.shouldCancel()) {
            return makeEmptyResult(time_frame);
        }

        assert(time_frame != nullptr && "intervalToEvent requires series time frame");
        auto const interval = toTimeFrameInterval(interval_with_id.value(), *time_frame);
        events.emplace_back(eventTimeForInterval(interval, params.point));

        ++processed;
        if (processed % 100 == 0 || processed == total_intervals) {
            int const progress = static_cast<int>(
                    (static_cast<double>(processed) / static_cast<double>(total_intervals)) * 100.0);
            ctx.reportProgress(progress);
        }
    }

    ctx.reportProgress(100);
    std::vector<TimeFrameIndex> raw_events;
    if (ctx.output_mapping != nullptr) {
        raw_events = events;
    }
    auto result = std::make_shared<DigitalEventSeries>(std::move(events));
    result->setTimeFrame(time_frame);
    if (ctx.output_mapping != nullptr) {
        *ctx.output_mapping = buildSortedUniqueEventMapping(raw_events, *result);
    }
    return result;
}

}// namespace Neuralyzer::Transforms::V2::Examples

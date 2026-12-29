/**
 * @file IntervalMetric.cpp
 * @brief Implementation of `IntervalMetric` element transform
 */
#include "TransformsV2/algorithms/IntervalMetric/IntervalMetric.hpp"

#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2 {

namespace {

constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();

}// namespace

float intervalMetric(
        ClockTicksInterval const & interval,
        IntervalMetricParams const & params) noexcept {
    std::int64_t const start = interval.start.getValue();
    std::int64_t const end = interval.end.getValue();
    if (start > end || start == kUnresolvedSentinelTick || end == kUnresolvedSentinelTick) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    switch (params.metric) {
        case IntervalScalarMetric::StartTick:
            return static_cast<float>(start);
        case IntervalScalarMetric::EndTick:
            return static_cast<float>(end);
        case IntervalScalarMetric::DurationTicks: {
            std::uint64_t const span =
                    static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(start);
            return static_cast<float>(span);
        }
    }
    return std::numeric_limits<float>::quiet_NaN();
}

}// namespace Neuralyzer::Transforms::V2

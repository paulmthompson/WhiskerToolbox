/**
 * @file IntervalToTick.cpp
 * @brief Implementation of `IntervalToTick` element transform and parameter schema annotation
 */
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"

#include "ParameterSchema/ParameterSchema.hpp"

#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2 {

namespace {

constexpr std::int64_t kMinValidTick = std::numeric_limits<std::int64_t>::min() + 1;
constexpr std::int64_t kMaxValidTick = std::numeric_limits<std::int64_t>::max();

[[nodiscard]] ClockTicks addClampedOffset(ClockTicks base, ClockTicks offset) noexcept {
    std::int64_t const a = base.getValue();
    std::int64_t const b = offset.getValue();
    if (a == kUnresolvedIntervalTickValue || b == kUnresolvedIntervalTickValue) {
        return unresolvedIntervalTick();
    }
    if (b > 0 && a > kMaxValidTick - b) {
        return ClockTicks{kMaxValidTick};
    }
    if (b < 0 && a < kMinValidTick - b) {
        return ClockTicks{kMinValidTick};
    }
    return ClockTicks{a + b};
}

}// namespace

void annotateIntervalToTickSchema(ParameterSchema & schema) {
    if (auto * fd = schema.field("offset")) {
        fd->type_name = "int";
    }
}

ClockTicks intervalToTick(
        ClockTicksInterval const & interval,
        IntervalToTickParams const & params) noexcept {
    if (interval.start > interval.end ||
        interval.start.getValue() == kUnresolvedIntervalTickValue ||
        interval.end.getValue() == kUnresolvedIntervalTickValue) {
        return unresolvedIntervalTick();
    }

    ClockTicks base = interval.start;
    switch (params.anchor) {
        case IntervalAnchor::Start:
            base = interval.start;
            break;
        case IntervalAnchor::End:
            base = interval.end;
            break;
        case IntervalAnchor::Center: {
            std::int64_t const s = interval.start.getValue();
            std::int64_t const e = interval.end.getValue();
            base = ClockTicks{s + (e - s) / 2};
            break;
        }
    }
    return addClampedOffset(base, params.offset);
}

}// namespace Neuralyzer::Transforms::V2

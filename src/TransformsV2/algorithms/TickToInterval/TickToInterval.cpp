/**
 * @file TickToInterval.cpp
 * @brief Implementation of `TickToInterval` element transform and parameter schema annotation
 */
#include "TransformsV2/algorithms/TickToInterval/TickToInterval.hpp"

#include "ParameterSchema/ParameterSchema.hpp"

#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2 {

namespace {

constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMinValidTick = std::numeric_limits<std::int64_t>::min() + 1;
constexpr std::int64_t kMaxValidTick = std::numeric_limits<std::int64_t>::max();

[[nodiscard]] std::int64_t addClampedValidTicks(std::int64_t base, std::int64_t delta) noexcept {
    if (delta > 0 && base > kMaxValidTick - delta) {
        return kMaxValidTick;
    }
    if (delta < 0 && base < kMinValidTick - delta) {
        return kMinValidTick;
    }
    return base + delta;
}

[[nodiscard]] bool hasNegativeWindowSpan(std::int64_t pre, std::int64_t post) noexcept {
    if (pre < 0 && post < 0) {
        return true;
    }
    if (pre < 0 && -pre > post) {
        return true;
    }
    if (post < 0 && -post > pre) {
        return true;
    }
    return false;
}

}// namespace

void annotateTickToIntervalSchema(ParameterSchema & schema) {
    if (auto * pre_fd = schema.field("pre")) {
        pre_fd->type_name = "int";
    }
    if (auto * post_fd = schema.field("post")) {
        post_fd->type_name = "int";
    }
}

ClockTicksInterval tickToInterval(
        ClockTicks const & tick,
        TickToIntervalParams const & params) noexcept {
    std::int64_t const t = tick.getValue();
    std::int64_t const pre = params.pre.getValue();
    std::int64_t const post = params.post.getValue();

    if (t == kUnresolvedSentinelTick ||
        pre == kUnresolvedSentinelTick ||
        post == kUnresolvedSentinelTick ||
        hasNegativeWindowSpan(pre, post)) {
        return unresolvedClockTicksInterval();
    }

    // Because `pre != int64_t::min()`, `-pre` cannot overflow.
    std::int64_t const start = addClampedValidTicks(t, -pre);
    std::int64_t const end = addClampedValidTicks(t, post);
    if (start > end) {
        return unresolvedClockTicksInterval();
    }
    return ClockTicksInterval{ClockTicks{start}, ClockTicks{end}};
}

}// namespace Neuralyzer::Transforms::V2

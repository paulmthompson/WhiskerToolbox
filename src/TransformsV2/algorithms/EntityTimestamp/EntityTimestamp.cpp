/**
 * @file EntityTimestamp.cpp
 * @brief Implementation of `EntityTimestamp` context-aware element transform and schema annotation
 */
#include "TransformsV2/algorithms/EntityTimestamp/EntityTimestamp.hpp"

#include "DataManager/detail/IPayloadProvider.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2 {

namespace {

constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMinValidTick = std::numeric_limits<std::int64_t>::min() + 1;
constexpr std::int64_t kMaxValidTick = std::numeric_limits<std::int64_t>::max();

[[nodiscard]] ClockTicks addClampedOffset(ClockTicks base, ClockTicks offset) noexcept {
    std::int64_t const a = base.getValue();
    std::int64_t const b = offset.getValue();
    if (a == kUnresolvedSentinelTick || b == kUnresolvedSentinelTick) {
        return ClockTicks{kUnresolvedSentinelTick};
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

void annotateEntityTimestampSchema(ParameterSchema & schema) {
    if (auto * fd = schema.field("offset")) {
        fd->type_name = "int";
    }
}

ClockTicks entityTimestamp(
        EntityId const & entity_id,
        EntityTimestampParams const & params,
        ComputeContext const & ctx) {
    if (ctx.payload_provider == nullptr || !entity_id.isValid()) {
        return ClockTicks{kUnresolvedSentinelTick};
    }
    auto const resolved = ctx.payload_provider->resolveEntityClockTicks(entity_id);
    if (!resolved.has_value()) {
        return ClockTicks{kUnresolvedSentinelTick};
    }
    return addClampedOffset(*resolved, params.offset);
}

}// namespace Neuralyzer::Transforms::V2

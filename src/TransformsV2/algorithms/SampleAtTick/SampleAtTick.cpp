/**
 * @file SampleAtTick.cpp
 * @brief Implementation of `SampleAtTick` strictly causal `AnalogTimeSeries` lookup
 */
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/detail/IPayloadProvider.hpp"
#include "Entity/EntityRegistry.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <variant>

namespace Neuralyzer::Transforms::V2 {

namespace {

constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMinValidTick = std::numeric_limits<std::int64_t>::min() + 1;
constexpr std::int64_t kMaxValidTick = std::numeric_limits<std::int64_t>::max();

[[nodiscard]] std::optional<ClockTicks> resolveQueryTick(
        ClockTicks const base,
        ClockTicks const offset) noexcept {
    std::int64_t const a = base.getValue();
    std::int64_t const b = offset.getValue();
    if (a == kUnresolvedSentinelTick || b == kUnresolvedSentinelTick) {
        return std::nullopt;
    }
    if (b > 0 && a > kMaxValidTick - b) {
        return ClockTicks{kMaxValidTick};
    }
    if (b < 0 && a < kMinValidTick - b) {
        return ClockTicks{kMinValidTick};
    }
    return ClockTicks{a + b};
}

[[nodiscard]] EntityId resolveTargetContainerId(
        SampleAtTickParams const & params,
        ComputeContext const & ctx) {
    if (params.resolved_source_id != 0U) {
        return EntityId{params.resolved_source_id};
    }
    if (params.source_key.empty()) {
        return EntityId{0};
    }
    EntityRegistry const * reg = ctx.entity_registry;
    if (reg == nullptr && ctx.payload_provider != nullptr) {
        reg = ctx.payload_provider->entityRegistry();
    }
    if (reg == nullptr) {
        return EntityId{0};
    }
    return reg->findContainerByKey(params.source_key);
}

[[nodiscard]] std::optional<ClockTicks> sampleTickAtArrayIndex(
        TimeIndexStorage const & time_storage,
        TimeFrame const * time_frame,
        std::size_t const array_pos) {
    TimeFrameIndex const tfi = time_storage.getTimeFrameIndexAt(array_pos);
    if (time_frame != nullptr && time_frame->getTotalFrameCount() > 0) {
        int const total_frames = time_frame->getTotalFrameCount();
        if (tfi.getValue() < 0 || tfi.getValue() >= total_frames) {
            return std::nullopt;
        }
        return time_frame->getTimeAtIndex(tfi);
    }
    return ClockTicks{tfi.getValue()};
}

[[nodiscard]] float sampleAnalogCausalPreceding(
        AnalogTimeSeries const & series,
        ClockTicks const query_tick) {
    std::size_t const n = series.getNumSamples();
    auto const & ts = series.getTimeStorage();
    if (n == 0U || !ts || ts->size() < n) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    auto const tf = series.getTimeFrame();
    TimeFrame const * tf_ptr = tf.get();

    auto const first_tick = sampleTickAtArrayIndex(*ts, tf_ptr, 0U);
    auto const last_tick = sampleTickAtArrayIndex(*ts, tf_ptr, n - 1U);
    if (!first_tick.has_value() || !last_tick.has_value() ||
        query_tick < *first_tick || query_tick > *last_tick) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    std::size_t lo = 0U;
    std::size_t hi = n;
    while (hi - lo > 1U) {
        std::size_t const mid = lo + (hi - lo) / 2U;
        auto const mid_tick = sampleTickAtArrayIndex(*ts, tf_ptr, mid);
        if (mid_tick.has_value() && *mid_tick <= query_tick) {
            lo = mid;
        } else {
            hi = mid;
        }
    }

    return series.viewValues()[lo];
}

}// namespace

void annotateSampleAtTickSchema(ParameterSchema & schema) {
    if (auto * offset_fd = schema.field("offset")) {
        offset_fd->type_name = "int";
    }
    if (auto * resolved_fd = schema.field("resolved_source_id")) {
        resolved_fd->is_hidden = true;
        resolved_fd->is_advanced = true;
    }
}

float sampleAtTick(
        ClockTicks const & tick,
        SampleAtTickParams const & params,
        ComputeContext const & ctx) {
    if (ctx.payload_provider == nullptr) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    auto const query_tick = resolveQueryTick(tick, params.offset);
    if (!query_tick.has_value()) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    EntityId const target_id = resolveTargetContainerId(params, ctx);
    if (!target_id.isValid()) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    auto const payload_opt = ctx.payload_provider->getLatestPayload(target_id);
    if (!payload_opt.has_value()) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    auto const * analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&*payload_opt);
    if (analog_ptr == nullptr || !(*analog_ptr)) {
        return std::numeric_limits<float>::quiet_NaN();
    }

    return sampleAnalogCausalPreceding(**analog_ptr, *query_tick);
}

}// namespace Neuralyzer::Transforms::V2

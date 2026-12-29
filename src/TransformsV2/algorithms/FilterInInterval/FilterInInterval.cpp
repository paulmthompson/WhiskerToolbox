/**
 * @file FilterInInterval.cpp
 * @brief Implementation of `FilterInInterval` payload-bound zero-copy view transform
 */
#include "TransformsV2/algorithms/FilterInInterval/FilterInInterval.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "DataManager/utils/ContainerConcepts.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <cstdint>
#include <limits>
#include <type_traits>
#include <variant>

namespace Neuralyzer::Transforms::V2 {

namespace {

constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();

[[nodiscard]] EntityId resolveTargetContainerId(
        FilterInIntervalParams const & params,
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

[[nodiscard]] ClockTicksInterval computeEffectiveViewWindow(
        ClockTicksInterval const & window,
        bool const half_open) noexcept {
    std::int64_t const s = window.start.getValue();
    std::int64_t const e = window.end.getValue();
    if (s > e || s == kUnresolvedSentinelTick || e == kUnresolvedSentinelTick) {
        return ClockTicksInterval{ClockTicks{1}, ClockTicks{0}};
    }
    if (!half_open) {
        return window;
    }
    if (s == e) {
        return ClockTicksInterval{ClockTicks{1}, ClockTicks{0}};
    }
    return ClockTicksInterval{window.start, ClockTicks{e - 1}};
}

}// namespace

void annotateFilterInIntervalSchema(ParameterSchema & schema) {
    if (auto * resolved_fd = schema.field("resolved_source_id")) {
        resolved_fd->is_hidden = true;
        resolved_fd->is_advanced = true;
    }
}

DataTypeVariant filterInInterval(
        ClockTicksInterval const & window,
        FilterInIntervalParams const & params,
        ComputeContext const & ctx) {
    if (ctx.payload_provider == nullptr) {
        return DataTypeVariant{};
    }

    EntityId const target_id = resolveTargetContainerId(params, ctx);
    if (!target_id.isValid()) {
        return DataTypeVariant{};
    }

    auto const payload_opt = ctx.payload_provider->getLatestPayload(target_id);
    if (!payload_opt.has_value()) {
        return DataTypeVariant{};
    }

    ClockTicksInterval const view_win = computeEffectiveViewWindow(window, params.half_open);

    return std::visit(
            [&](auto const & ptr) -> DataTypeVariant {
                using T = std::decay_t<decltype(*ptr)>;
                if (!ptr) {
                    return DataTypeVariant{};
                }
                if constexpr (Neuralyzer::Concepts::ClockTicksViewableContainer<T>) {
                    return DataTypeVariant{T::createView(ptr, view_win.start, view_win.end)};
                } else {
                    return DataTypeVariant{};
                }
            },
            *payload_opt);
}

}// namespace Neuralyzer::Transforms::V2

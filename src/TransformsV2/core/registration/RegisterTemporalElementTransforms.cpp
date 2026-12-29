/**
 * @file RegisterTemporalElementTransforms.cpp
 * @brief Static registration shard for physical `ClockTicks` and `ClockTicksInterval` element transforms
 */
#include "algorithms/EntityTimestamp/EntityTimestamp.hpp"
#include "algorithms/FilterInInterval/FilterInInterval.hpp"
#include "algorithms/IntervalMetric/IntervalMetric.hpp"
#include "algorithms/IntervalToTick/IntervalToTick.hpp"
#include "algorithms/SampleAtTick/SampleAtTick.hpp"
#include "algorithms/TickToInterval/TickToInterval.hpp"
#include "core/ElementRegistryRegistration.hpp"
#include "core/TransformCouplingCatalog.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2 {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::IntervalWindowCoupling;
using Entity::Lineage::PointwiseCoupling;
using Entity::Lineage::WindowStencil;

auto const register_interval_to_tick = RegisterTransform<
        ClockTicksInterval, ClockTicks, IntervalToTickParams>(
        "IntervalToTick",
        intervalToTick,
        TransformMetadata{
                .name = "IntervalToTick",
                .description = "Project a physical ClockTicksInterval anchor (Start, End, Center) plus offset to ClockTicks",
                .category = "Temporal",
                .input_type = typeid(ClockTicksInterval),
                .output_type = typeid(ClockTicks),
                .params_type = typeid(IntervalToTickParams),
                .input_type_name = "ClockTicksInterval",
                .output_type_name = "ClockTicks",
                .params_type_name = "IntervalToTickParams",
                .annotate_schema = annotateIntervalToTickSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        [](IntervalToTickParams const & p) -> CouplingStencil {
            std::int64_t const off = p.offset.getValue();
            std::int64_t const pre =
                    (off < 0)
                            ? ((off == std::numeric_limits<std::int64_t>::min())
                                       ? std::numeric_limits<std::int64_t>::max()
                                       : -off)
                            : 0;
            std::int64_t const post = (off > 0) ? off : 0;
            return IntervalWindowCoupling{
                    .pre_offset_ticks = ClockTicks{pre},
                    .post_offset_ticks = ClockTicks{post}};
        });

auto const register_tick_to_interval = RegisterTransform<
        ClockTicks, ClockTicksInterval, TickToIntervalParams>(
        "TickToInterval",
        tickToInterval,
        TransformMetadata{
                .name = "TickToInterval",
                .description = "Expand a physical ClockTicks timestamp into a [tick - pre, tick + post] ClockTicksInterval",
                .category = "Temporal",
                .input_type = typeid(ClockTicks),
                .output_type = typeid(ClockTicksInterval),
                .params_type = typeid(TickToIntervalParams),
                .input_type_name = "ClockTicks",
                .output_type_name = "ClockTicksInterval",
                .params_type_name = "TickToIntervalParams",
                .annotate_schema = annotateTickToIntervalSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        [](TickToIntervalParams const & p) -> CouplingStencil {
            std::int64_t const pre_val = p.pre.getValue();
            std::int64_t const post_val = p.post.getValue();
            constexpr std::int64_t kSentinel = std::numeric_limits<std::int64_t>::min();
            if (pre_val == kSentinel || post_val == kSentinel ||
                (pre_val < 0 && post_val < 0) ||
                (pre_val < 0 && -pre_val > post_val) ||
                (post_val < 0 && -post_val > pre_val)) {
                return PointwiseCoupling{};
            }
            std::int64_t const past = std::max<std::int64_t>(0, pre_val);
            std::int64_t const future = std::max<std::int64_t>(0, post_val);
            if (past == 0 && future == 0) {
                return PointwiseCoupling{};
            }
            return WindowStencil{
                    .past_extent = past,
                    .future_extent = future,
                    .in_clock_ticks = true,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

auto const register_interval_metric = RegisterTransform<
        ClockTicksInterval, float, IntervalMetricParams>(
        "IntervalMetric",
        intervalMetric,
        TransformMetadata{
                .name = "IntervalMetric",
                .description = "Extract a scalar float metric (StartTick, EndTick, DurationTicks) from a ClockTicksInterval",
                .category = "Temporal",
                .input_type = typeid(ClockTicksInterval),
                .output_type = typeid(float),
                .params_type = typeid(IntervalMetricParams),
                .input_type_name = "ClockTicksInterval",
                .output_type_name = "float",
                .params_type_name = "IntervalMetricParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        zeroIntervalWindowStencil);

auto const register_entity_timestamp = RegisterContextTransform<
        EntityId, ClockTicks, EntityTimestampParams>(
        "EntityTimestamp",
        entityTimestamp,
        TransformMetadata{
                .name = "EntityTimestamp",
                .description = "Resolve a discrete or temporal EntityId to its physical ClockTicks timestamp plus offset",
                .category = "Temporal",
                .input_type = typeid(EntityId),
                .output_type = typeid(ClockTicks),
                .params_type = typeid(EntityTimestampParams),
                .input_type_name = "EntityId",
                .output_type_name = "ClockTicks",
                .params_type_name = "EntityTimestampParams",
                .annotate_schema = annotateEntityTimestampSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        [](EntityTimestampParams const & p) -> CouplingStencil {
            std::int64_t const off = p.offset.getValue();
            if (off == 0 || off == std::numeric_limits<std::int64_t>::min()) {
                return PointwiseCoupling{};
            }
            if (off > 0) {
                return WindowStencil{
                        .past_extent = 0,
                        .future_extent = off,
                        .in_clock_ticks = true,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            }
            return WindowStencil{
                    .past_extent = -off,
                    .future_extent = 0,
                    .in_clock_ticks = true,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

auto const register_filter_in_interval = RegisterContextTransform<
        ClockTicksInterval, DataTypeVariant, FilterInIntervalParams>(
        "FilterInInterval",
        filterInInterval,
        TransformMetadata{
                .name = "FilterInInterval",
                .description = "Project a target viewable container onto a zero-copy sub-view over a physical ClockTicksInterval",
                .category = "Temporal",
                .input_type = typeid(ClockTicksInterval),
                .output_type = typeid(DataTypeVariant),
                .params_type = typeid(FilterInIntervalParams),
                .input_type_name = "ClockTicksInterval",
                .output_type_name = "DataTypeVariant",
                .params_type_name = "FilterInIntervalParams",
                .annotate_schema = annotateFilterInIntervalSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        zeroIntervalWindowStencil);

auto const register_sample_at_tick = RegisterContextTransform<
        ClockTicks, float, SampleAtTickParams>(
        "SampleAtTick",
        sampleAtTick,
        TransformMetadata{
                .name = "SampleAtTick",
                .description = "Sample a target AnalogTimeSeries at tick + offset using strictly causal preceding lookup",
                .category = "Temporal",
                .input_type = typeid(ClockTicks),
                .output_type = typeid(float),
                .params_type = typeid(SampleAtTickParams),
                .input_type_name = "ClockTicks",
                .output_type_name = "float",
                .params_type_name = "SampleAtTickParams",
                .annotate_schema = annotateSampleAtTickSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        [](SampleAtTickParams const & p) -> CouplingStencil {
            std::int64_t const off = p.offset.getValue();
            if (off == 0 || off == std::numeric_limits<std::int64_t>::min()) {
                return PointwiseCoupling{};
            }
            if (off > 0) {
                return WindowStencil{
                        .past_extent = 0,
                        .future_extent = off,
                        .in_clock_ticks = true,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            }
            return WindowStencil{
                    .past_extent = -off,
                    .future_extent = 0,
                    .in_clock_ticks = true,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

}// namespace

}// namespace Neuralyzer::Transforms::V2

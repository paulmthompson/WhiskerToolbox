/**
 * @file RegisterDigitalTransforms.cpp
 * @brief Static registration shard for `DigitalIntervalSeries` and `DigitalEventSeries` container transforms
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Tensors/TensorData.hpp"
#include "algorithms/AnalogIntervalPeak/AnalogIntervalPeak.hpp"
#include "algorithms/DigitalIntervalBoolean/DigitalIntervalBoolean.hpp"
#include "algorithms/EventToInterval/EventToInterval.hpp"
#include "algorithms/IntervalReduction/IntervalReduction.hpp"
#include "algorithms/IntervalToEvent/IntervalToEvent.hpp"
#include "algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.hpp"
#include "core/ElementRegistryRegistration.hpp"
#include "core/TransformCouplingCatalog.hpp"

#include <algorithm>
#include <cstdint>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::PointwiseCoupling;
using Entity::Lineage::WindowStencil;

auto const register_analog_interval_peak = RegisterBinaryContainerTransform<
        DigitalIntervalSeries,
        AnalogTimeSeries,
        DigitalEventSeries,
        AnalogIntervalPeakParams>(
        "AnalogIntervalPeak",
        analogIntervalPeak,
        ContainerTransformMetadata{
                .description = "Find peak (min/max) analog values within intervals",
                .category = "Signal Processing / Time Series",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        zeroIntervalWindowStencil);

auto const register_digital_interval_boolean = RegisterBinaryContainerTransform<
        DigitalIntervalSeries,
        DigitalIntervalSeries,
        DigitalIntervalSeries,
        DigitalIntervalBooleanParams>(
        "DigitalIntervalBoolean",
        digitalIntervalBoolean,
        ContainerTransformMetadata{
                .description = "Apply boolean logic between two interval series",
                .category = "Signal Processing / Logic",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

auto const register_analog_interval_reduction = RegisterBinaryContainerTransform<
        DigitalIntervalSeries,
        AnalogTimeSeries,
        TensorData,
        IntervalReductionParams>(
        "AnalogIntervalReduction",
        analogIntervalReduction,
        ContainerTransformMetadata{
                .description = "Gather analog data within intervals and reduce to a TensorData column",
                .category = "Signal Processing / Reduction",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        zeroIntervalWindowStencil);

auto const register_event_interval_reduction = RegisterBinaryContainerTransform<
        DigitalIntervalSeries,
        DigitalEventSeries,
        TensorData,
        IntervalReductionParams>(
        "EventIntervalReduction",
        eventIntervalReduction,
        ContainerTransformMetadata{
                .description = "Gather event data within intervals and reduce to a TensorData column",
                .category = "Signal Processing / Reduction",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        zeroIntervalWindowStencil);

auto const register_interval_overlap_reduction = RegisterBinaryContainerTransform<
        DigitalIntervalSeries,
        DigitalIntervalSeries,
        TensorData,
        IntervalReductionParams>(
        "IntervalOverlapReduction",
        intervalOverlapReduction,
        ContainerTransformMetadata{
                .description = "Gather overlapping intervals and reduce to a TensorData column",
                .category = "Signal Processing / Reduction",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        zeroIntervalWindowStencil);

auto const register_event_to_interval = RegisterContainerTransform<
        DigitalEventSeries, DigitalIntervalSeries, EventToIntervalParams>(
        "EventToInterval",
        eventToInterval,
        ContainerTransformMetadata{
                .description = "Expand each event into a pre/post window interval",
                .category = "Signal Processing",
                .input_type_name = "DigitalEventSeries",
                .output_type_name = "DigitalIntervalSeries",
                .params_type_name = "EventToIntervalParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](EventToIntervalParams const & p) -> CouplingStencil {
            std::int64_t const pre = std::max<std::int64_t>(0, p.pre_expansion.getValue());
            std::int64_t const post = std::max<std::int64_t>(0, p.post_expansion.getValue());
            if (pre == 0 && post == 0) {
                return PointwiseCoupling{};
            }
            return WindowStencil{
                    .past_extent = pre,
                    .future_extent = post,
                    .in_clock_ticks = false,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

auto const register_interval_to_event = RegisterContainerTransform<
        DigitalIntervalSeries, DigitalEventSeries, IntervalToEventParams>(
        "IntervalToEvent",
        intervalToEvent,
        ContainerTransformMetadata{
                .description = "Extract one event per interval at start, end, or center",
                .category = "Signal Processing",
                .input_type_name = "DigitalIntervalSeries",
                .output_type_name = "DigitalEventSeries",
                .params_type_name = "IntervalToEventParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

auto const register_prune_overlapping_intervals = RegisterContainerTransform<
        DigitalIntervalSeries, DigitalIntervalSeries, PruneOverlappingIntervalsParams>(
        "PruneOverlappingIntervals",
        pruneOverlappingIntervals,
        ContainerTransformMetadata{
                .description = "Greedy keep-first pruning of overlapping intervals",
                .category = "Signal Processing",
                .input_type_name = "DigitalIntervalSeries",
                .output_type_name = "DigitalIntervalSeries",
                .params_type_name = "PruneOverlappingIntervalsParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        globalSingleDofStencil);

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

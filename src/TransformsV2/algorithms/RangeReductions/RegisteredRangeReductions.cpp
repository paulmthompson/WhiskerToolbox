#include "RegisteredRangeReductions.hpp"

#include "algorithms/RangeReductions/EventRangeReductions.hpp"
#include "algorithms/RangeReductions/IntervalRangeReductions.hpp"
#include "algorithms/RangeReductions/ValueRangeReductions.hpp"
#include "core/RangeReductionRegistryRegistration.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/EventWithId.hpp"
#include "DigitalTimeSeries/IntervalWithId.hpp"
#include "TimeFrame/interval_data.hpp"

namespace Neuralyzer::Transforms::V2::RangeReductions {

// ============================================================================
// Initialization Function
// ============================================================================

void registerAllRangeReductions() {
    registerEventRangeReductions();
    registerValueRangeReductions();
    registerIntervalRangeReductions();
}

// ============================================================================
// Event Range Reductions Registration
// ============================================================================

void registerEventRangeReductions() {
    auto & registry = RangeReductionRegistry::instance();

    // EventCount - stateless
    registry.registerStatelessReduction<ClockTicksWithId, int>(
            "EventCount",
            [](std::span<ClockTicksWithId const> events) -> int {
                return eventCount(events);
            },
            RangeReductionMetadata{
                    .description = "Count total number of events in range",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});

    // FirstPositiveLatency - stateless
    registry.registerStatelessReduction<ClockTicksWithId, float>(
            "FirstPositiveLatency",
            [](std::span<ClockTicksWithId const> events) -> float {
                return firstPositiveLatency(events);
            },
            RangeReductionMetadata{
                    .description = "Time of first event with t > 0 (after alignment)",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});

    // LastNegativeLatency - stateless
    registry.registerStatelessReduction<ClockTicksWithId, float>(
            "LastNegativeLatency",
            [](std::span<ClockTicksWithId const> events) -> float {
                return lastNegativeLatency(events);
            },
            RangeReductionMetadata{
                    .description = "Time of last event with t < 0 (before alignment)",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});

    // EventCountInWindow - parameterized
    registry.registerReduction<ClockTicksWithId, int, TimeWindowParams>(
            "EventCountInWindow",
            [](std::span<ClockTicksWithId const> events, TimeWindowParams const & params) -> int {
                return eventCountInWindow(events, params);
            },
            RangeReductionMetadata{
                    .description = "Count events within a time window",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});

    // MeanInterEventInterval - stateless
    registry.registerStatelessReduction<ClockTicksWithId, float>(
            "MeanInterEventInterval",
            [](std::span<ClockTicksWithId const> events) -> float {
                return meanInterEventInterval(events);
            },
            RangeReductionMetadata{
                    .description = "Mean interval between consecutive events",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});

    // EventTimeSpan - stateless
    registry.registerStatelessReduction<ClockTicksWithId, float>(
            "EventTimeSpan",
            [](std::span<ClockTicksWithId const> events) -> float {
                return eventTimeSpan(events);
            },
            RangeReductionMetadata{
                    .description = "Duration from first to last event",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});
}

// ============================================================================
// Value Range Reductions Registration
// ============================================================================

void registerValueRangeReductions() {
    auto & registry = RangeReductionRegistry::instance();

    using TimeValuePoint = AnalogTimeSeries::TimeValuePoint;

    // FirstValue - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "FirstValue",
            [](std::span<TimeValuePoint const> points) -> float {
                return firstValue(points);
            },
            RangeReductionMetadata{
                    .description = "First value in range",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // MaxValue - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "MaxValue",
            [](std::span<TimeValuePoint const> points) -> float {
                return maxValue(points);
            },
            RangeReductionMetadata{
                    .description = "Maximum value in range",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // MinValue - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "MinValue",
            [](std::span<TimeValuePoint const> points) -> float {
                return minValue(points);
            },
            RangeReductionMetadata{
                    .description = "Minimum value in range",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // MeanValue - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "MeanValue",
            [](std::span<TimeValuePoint const> points) -> float {
                return meanValue(points);
            },
            RangeReductionMetadata{
                    .description = "Mean value in range",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // StdValue - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "StdValue",
            [](std::span<TimeValuePoint const> points) -> float {
                return stdValue(points);
            },
            RangeReductionMetadata{
                    .description = "Standard deviation of values in range",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // TimeOfMax - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "TimeOfMax",
            [](std::span<TimeValuePoint const> points) -> float {
                return timeOfMax(points);
            },
            RangeReductionMetadata{
                    .description = "Time at which maximum value occurs",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // TimeOfMin - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "TimeOfMin",
            [](std::span<TimeValuePoint const> points) -> float {
                return timeOfMin(points);
            },
            RangeReductionMetadata{
                    .description = "Time at which minimum value occurs",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // TimeOfThresholdCross - parameterized
    registry.registerReduction<TimeValuePoint, float, ThresholdCrossParams>(
            "TimeOfThresholdCross",
            [](std::span<TimeValuePoint const> points, ThresholdCrossParams const & params) -> float {
                return timeOfThresholdCross(points, params);
            },
            RangeReductionMetadata{
                    .description = "First time value crosses threshold",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // SumValue - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "SumValue",
            [](std::span<TimeValuePoint const> points) -> float {
                return sumValue(points);
            },
            RangeReductionMetadata{
                    .description = "Sum of all values in range",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // ValueRange - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "ValueRange",
            [](std::span<TimeValuePoint const> points) -> float {
                return valueRange(points);
            },
            RangeReductionMetadata{
                    .description = "Range of values (max - min)",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // AreaUnderCurve - stateless
    registry.registerStatelessReduction<TimeValuePoint, float>(
            "AreaUnderCurve",
            [](std::span<TimeValuePoint const> points) -> float {
                return areaUnderCurve(points);
            },
            RangeReductionMetadata{
                    .description = "Area under curve (trapezoidal integration)",
                    .category = "Value Statistics",
                    .is_expensive = true,
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // CountAboveThreshold - parameterized
    registry.registerReduction<TimeValuePoint, int, ThresholdCrossParams>(
            "CountAboveThreshold",
            [](std::span<TimeValuePoint const> points, ThresholdCrossParams const & params) -> int {
                return countAboveThreshold(points, params);
            },
            RangeReductionMetadata{
                    .description = "Count samples above threshold",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // FractionAboveThreshold - parameterized
    registry.registerReduction<TimeValuePoint, float, ThresholdCrossParams>(
            "FractionAboveThreshold",
            [](std::span<TimeValuePoint const> points, ThresholdCrossParams const & params) -> float {
                return fractionAboveThreshold(points, params);
            },
            RangeReductionMetadata{
                    .description = "Fraction of samples above threshold (0.0 to 1.0)",
                    .category = "Value Statistics",
                    .requires_time_series_element = true,
                    .requires_value_element = true});

    // ========================================================================
    // Raw Float Reductions (for direct AnalogTimeSeries data without copying)
    // ========================================================================

    // FirstValueRaw - works on raw float spans
    registry.registerStatelessReduction<float, float>(
            "FirstValueRaw",
            [](std::span<float const> values) -> float {
                return firstValueRaw(values);
            },
            RangeReductionMetadata{
                    .description = "First value from raw float data",
                    .category = "Value Statistics (Raw)",
                    .requires_time_series_element = false,
                    .requires_value_element = false});

    // MeanValueRaw - works on raw float spans
    registry.registerStatelessReduction<float, float>(
            "MeanValueRaw",
            [](std::span<float const> values) -> float {
                return meanValueRaw(values);
            },
            RangeReductionMetadata{
                    .description = "Mean value from raw float data",
                    .category = "Value Statistics (Raw)",
                    .requires_time_series_element = false,
                    .requires_value_element = false});

    // StdValueRaw - works on raw float spans
    registry.registerStatelessReduction<float, float>(
            "StdValueRaw",
            [](std::span<float const> values) -> float {
                return stdValueRaw(values);
            },
            RangeReductionMetadata{
                    .description = "Standard deviation from raw float data",
                    .category = "Value Statistics (Raw)",
                    .requires_time_series_element = false,
                    .requires_value_element = false});

    // MaxValueRaw - works on raw float spans
    registry.registerStatelessReduction<float, float>(
            "MaxValueRaw",
            [](std::span<float const> values) -> float {
                return maxValueRaw(values);
            },
            RangeReductionMetadata{
                    .description = "Maximum value from raw float data",
                    .category = "Value Statistics (Raw)",
                    .requires_time_series_element = false,
                    .requires_value_element = false});

    // MinValueRaw - works on raw float spans
    registry.registerStatelessReduction<float, float>(
            "MinValueRaw",
            [](std::span<float const> values) -> float {
                return minValueRaw(values);
            },
            RangeReductionMetadata{
                    .description = "Minimum value from raw float data",
                    .category = "Value Statistics (Raw)",
                    .requires_time_series_element = false,
                    .requires_value_element = false});
}

// ============================================================================
// Interval Range Reductions Registration
// ============================================================================

void registerIntervalRangeReductions() {
    auto & registry = RangeReductionRegistry::instance();

    // IntervalCount - stateless
    registry.registerStatelessReduction<IntervalWithId, int>(
            "IntervalCount",
            [](std::span<IntervalWithId const> intervals) -> int {
                return intervalCount(intervals);
            },
            RangeReductionMetadata{
                    .description = "Count of intervals in gathered range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    // IntervalStartExtract - stateless
    registry.registerStatelessReduction<IntervalWithId, float>(
            "IntervalStartExtract",
            [](std::span<IntervalWithId const> intervals) -> float {
                return intervalStartExtract(intervals);
            },
            RangeReductionMetadata{
                    .description = "Start time of first interval in range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    // IntervalEndExtract - stateless
    registry.registerStatelessReduction<IntervalWithId, float>(
            "IntervalEndExtract",
            [](std::span<IntervalWithId const> intervals) -> float {
                return intervalEndExtract(intervals);
            },
            RangeReductionMetadata{
                    .description = "End time of first interval in range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    // IntervalSourceIndex - stateless
    registry.registerStatelessReduction<IntervalWithId, int>(
            "IntervalSourceIndex",
            [](std::span<IntervalWithId const> intervals) -> int {
                return intervalSourceIndex(intervals);
            },
            RangeReductionMetadata{
                    .description = "Entity ID of first interval in range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    registry.registerStatelessReduction<ClockTicksIntervalWithId, int>(
            "IntervalCount",
            [](std::span<ClockTicksIntervalWithId const> intervals) -> int {
                return intervalCount(intervals);
            },
            RangeReductionMetadata{
                    .description = "Count of intervals in gathered range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    registry.registerStatelessReduction<ClockTicksIntervalWithId, float>(
            "IntervalStartExtract",
            [](std::span<ClockTicksIntervalWithId const> intervals) -> float {
                return intervalStartExtract(intervals);
            },
            RangeReductionMetadata{
                    .description = "Start time of first interval in range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    registry.registerStatelessReduction<ClockTicksIntervalWithId, float>(
            "IntervalEndExtract",
            [](std::span<ClockTicksIntervalWithId const> intervals) -> float {
                return intervalEndExtract(intervals);
            },
            RangeReductionMetadata{
                    .description = "End time of first interval in range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    registry.registerStatelessReduction<ClockTicksIntervalWithId, int>(
            "IntervalSourceIndex",
            [](std::span<ClockTicksIntervalWithId const> intervals) -> int {
                return intervalSourceIndex(intervals);
            },
            RangeReductionMetadata{
                    .description = "Entity ID of first interval in range",
                    .category = "Interval Statistics",
                    .requires_time_series_element = false,
                    .requires_entity_element = true});

    // EventPresence - stateless (ClockTicksWithId input)
    registry.registerStatelessReduction<ClockTicksWithId, int>(
            "EventPresence",
            [](std::span<ClockTicksWithId const> events) -> int {
                return eventPresence(events);
            },
            RangeReductionMetadata{
                    .description = "Whether any events exist in range (1=yes, 0=no)",
                    .category = "Event Statistics",
                    .requires_time_series_element = true,
                    .requires_entity_element = true});
}

// ============================================================================
// Static Initialization
// ============================================================================

namespace {

// Auto-register all range reductions at static initialization time
[[maybe_unused]] bool const registered = []() {
    registerAllRangeReductions();
    return true;
}();

}// anonymous namespace

}// namespace Neuralyzer::Transforms::V2::RangeReductions

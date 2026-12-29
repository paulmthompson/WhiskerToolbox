#include "algorithms/Temporal/RegisteredTemporalTransforms.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/EventWithId.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "algorithms/Temporal/NormalizeTime.hpp"
#include "core/ElementRegistryRegistration.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "extension/ParameterBindingRegistration.hpp"
#include "io/PipelineLoader.hpp"

#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2::Temporal {

// Use the registration helper from Examples namespace
using Neuralyzer::Transforms::V2::Examples::registerPipelineStepFactoryFor;

// ============================================================================
// Static Initialization
// ============================================================================

namespace {

/**
 * @brief Register binding applicator for NormalizeTimeParamsV2
 *
 * This enables parameter binding from PipelineValueStore in bindValueProjectionV2.
 */
static RegisterBindingApplicator<NormalizeTimeParamsV2> const register_binding_applicator_v2;

/**
 * @brief Register PipelineStep factories for temporal parameter types
 *
 * This enables JSON deserialization of pipelines containing temporal transforms.
 */
bool const init_pipeline_factories = []() {
    registerPipelineStepFactoryFor<NormalizeTimeParamsV2>();
    registerPipelineStepFactoryFor<ShiftDigitalEventSeriesParams>();
    return true;
}();

/**
 * @brief Registration helper for element transforms
 *
 * Uses static initialization to register transforms at program startup.
 */
template<typename In, typename Out, typename Params>
struct RegisterTransform {
    RegisterTransform(
            std::string name,
            Out (*func)(In const &, Params const &),
            TransformMetadata metadata) {
        metadata.name = name;
        metadata.input_type = typeid(In);
        metadata.output_type = typeid(Out);
        metadata.params_type = typeid(Params);

        ElementRegistry::instance().registerTransform<In, Out, Params>(
                name,
                func,
                std::move(metadata));
    }
};

// ============================================================================
// V2 Value Projection Registrations (Using param bindings)
// ============================================================================

/**
 * @brief Register NormalizeTimeValueV2 transform (value projection with bindings)
 *
 * This is the V2 version that uses NormalizeTimeParamsV2 with parameter bindings
 * instead of context injection. Use with bindValueProjectionV2().
 *
 * Pipeline JSON:
 * {
 *   "transform": "NormalizeTimeValueV2",
 *   "param_bindings": {"alignment_time": "alignment_time"}
 * }
 */
auto const register_normalize_time_value_v2 = RegisterTransform<
        TimeFrameIndex,
        float,
        NormalizeTimeParamsV2>(
        "NormalizeTimeValueV2",
        normalizeTimeValueV2,
        TransformMetadata{
                .name = "NormalizeTimeValueV2",
                .description = "Compute normalized time offset as float (V2 - uses param bindings)",
                .category = "Temporal",
                .input_type = typeid(TimeFrameIndex),
                .output_type = typeid(float),
                .params_type = typeid(NormalizeTimeParamsV2),
                .input_type_name = "TimeFrameIndex",
                .output_type_name = "float",
                .params_type_name = "NormalizeTimeParamsV2",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

/**
 * @brief Register NormalizeEventTimeValueV2 transform (value projection with bindings)
 *
 * Convenience transform for EventWithId that extracts time and normalizes.
 */
auto const register_normalize_event_time_value_v2 = RegisterTransform<
        EventWithId,
        float,
        NormalizeTimeParamsV2>(
        "NormalizeEventTimeValueV2",
        normalizeEventTimeValueV2,
        TransformMetadata{
                .name = "NormalizeEventTimeValueV2",
                .description = "Compute normalized event time as float (V2 - uses param bindings)",
                .category = "Temporal",
                .input_type = typeid(EventWithId),
                .output_type = typeid(float),
                .params_type = typeid(NormalizeTimeParamsV2),
                .input_type_name = "EventWithId",
                .output_type_name = "float",
                .params_type_name = "NormalizeTimeParamsV2",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

/**
 * @brief Register NormalizeClockTicksValueV2 transform (value projection with bindings)
 *
 * Normalizes a ClockTicks value extracted from ClockTicksWithId via bindValueProjectionV2.
 */
auto const register_normalize_clock_ticks_value_v2 = RegisterTransform<
        ClockTicks,
        ClockTicks,
        NormalizeTimeParamsV2>(
        "NormalizeClockTicksValueV2",
        normalizeClockTicksValueV2,
        TransformMetadata{
                .name = "NormalizeClockTicksValueV2",
                .description = "Compute normalized clock-tick time offset (V2 - uses param bindings)",
                .category = "Temporal",
                .input_type = typeid(ClockTicks),
                .output_type = typeid(ClockTicks),
                .params_type = typeid(NormalizeTimeParamsV2),
                .input_type_name = "ClockTicks",
                .output_type_name = "ClockTicks",
                .params_type_name = "NormalizeTimeParamsV2",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// ClockTicksWithId is intentionally not registered as an Element transform.
// ElementVariant contains ClockTicks, not ClockTicksWithId; bindValueProjectionV2
// extracts .time() from ClockTicksWithId view elements before running the
// TransformPipeline. This preserves EntityId access outside the pipeline while
// keeping the pipeline's temporal normalize transform focused on ClockTicks.

/**
 * @brief Register NormalizeSampleTimeValueV2 transform (value projection with bindings)
 *
 * V2 version for normalizing analog sample times.
 */
auto const register_normalize_sample_time_value_v2 = RegisterTransform<
        AnalogTimeSeries::TimeValuePoint,
        float,
        NormalizeTimeParamsV2>(
        "NormalizeSampleTimeValueV2",
        normalizeSampleTimeValueV2,
        TransformMetadata{
                .name = "NormalizeSampleTimeValueV2",
                .description = "Compute normalized sample time as float (V2 - uses param bindings)",
                .category = "Temporal",
                .input_type = typeid(AnalogTimeSeries::TimeValuePoint),
                .output_type = typeid(float),
                .params_type = typeid(NormalizeTimeParamsV2),
                .input_type_name = "TimeValuePoint",
                .output_type_name = "float",
                .params_type_name = "NormalizeTimeParamsV2",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

/**
 * @brief Register NormalizeDigitalEventSeriesRelative container transform.
 *
 * This materializes gathered DigitalEventSeries rows into relative ClockTicks
 * storage before a terminal range reduction is applied.
 */
auto const register_normalize_digital_event_series_relative = RegisterContainerTransform<
        DigitalEventSeries,
        DigitalEventSeries,
        NormalizeTimeParamsV2>(
        "NormalizeDigitalEventSeriesRelative",
        normalizeDigitalEventSeriesRelative,
        ContainerTransformMetadata{
                .name = "NormalizeDigitalEventSeriesRelative",
                .description = "Normalize a DigitalEventSeries to relative clock-tick event times",
                .category = "Temporal",
                .input_container_type = typeid(DigitalEventSeries),
                .output_container_type = typeid(DigitalEventSeries),
                .params_type = typeid(NormalizeTimeParamsV2),
                .input_type_name = "DigitalEventSeries",
                .output_type_name = "DigitalEventSeries",
                .params_type_name = "NormalizeTimeParamsV2",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](NormalizeTimeParamsV2 const & p) -> Entity::Lineage::CouplingStencil {
            std::int64_t const align = p.alignment_time.getValue();
            if (align == 0) {
                return Entity::Lineage::PointwiseCoupling{};
            }
            if (align > 0) {
                return Entity::Lineage::WindowStencil{
                        .past_extent = 0,
                        .future_extent = align,
                        .in_clock_ticks = true,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            }
            auto const mag = (align == std::numeric_limits<std::int64_t>::min())
                                     ? std::numeric_limits<std::int64_t>::max()
                                     : -align;
            return Entity::Lineage::WindowStencil{
                    .past_extent = mag,
                    .future_extent = 0,
                    .in_clock_ticks = true,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

auto const register_shift_digital_event_series = RegisterContainerTransform<
        DigitalEventSeries,
        DigitalEventSeries,
        ShiftDigitalEventSeriesParams>(
        "ShiftDigitalEventSeries",
        shiftDigitalEventSeries,
        ContainerTransformMetadata{
                .name = "ShiftDigitalEventSeries",
                .description = "Shift every DigitalEventSeries event by a fixed clock-tick offset",
                .category = "Temporal",
                .input_container_type = typeid(DigitalEventSeries),
                .output_container_type = typeid(DigitalEventSeries),
                .params_type = typeid(ShiftDigitalEventSeriesParams),
                .input_type_name = "DigitalEventSeries",
                .output_type_name = "DigitalEventSeries",
                .params_type_name = "ShiftDigitalEventSeriesParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](ShiftDigitalEventSeriesParams const & p) -> Entity::Lineage::CouplingStencil {
            if (p.offset == 0) {
                return Entity::Lineage::PointwiseCoupling{};
            }
            if (p.offset > 0) {
                return Entity::Lineage::WindowStencil{
                        .past_extent = p.offset,
                        .future_extent = 0,
                        .in_clock_ticks = true,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            }
            auto const mag = (p.offset == std::numeric_limits<std::int64_t>::min())
                                     ? std::numeric_limits<std::int64_t>::max()
                                     : -p.offset;
            return Entity::Lineage::WindowStencil{
                    .past_extent = 0,
                    .future_extent = mag,
                    .in_clock_ticks = true,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

}// anonymous namespace

// ============================================================================
// Public Registration Function
// ============================================================================

void registerTemporalTransforms() {
    // Transforms are already registered via static initialization above.
    // This function exists for:
    // 1. Explicit registration timing control in tests
    // 2. Documentation of what gets registered
    // 3. Forcing the translation unit to be linked

    // Force instantiation of static registrations (V1)
    (void) init_pipeline_factories;

    // Force instantiation of V2 registrations (param bindings)
    (void) register_normalize_time_value_v2;
    (void) register_normalize_event_time_value_v2;
    (void) register_normalize_clock_ticks_value_v2;
    (void) register_normalize_sample_time_value_v2;
    (void) register_normalize_digital_event_series_relative;
    (void) register_shift_digital_event_series;
    (void) register_binding_applicator_v2;
}

}// namespace Neuralyzer::Transforms::V2::Temporal

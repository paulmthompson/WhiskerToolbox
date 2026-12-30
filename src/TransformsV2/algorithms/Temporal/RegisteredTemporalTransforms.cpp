/**
 * @file RegisteredTemporalTransforms.cpp
 * @brief Static registration of temporal container transforms and parameter bindings
 */
#include "algorithms/Temporal/RegisteredTemporalTransforms.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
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
 * Enables parameter binding from `PipelineValueStore` for `NormalizeDigitalEventSeriesRelative`.
 */
RegisterBindingApplicator<NormalizeTimeParamsV2> const register_binding_applicator_v2;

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

    (void) init_pipeline_factories;
    (void) register_normalize_digital_event_series_relative;
    (void) register_shift_digital_event_series;
    (void) register_binding_applicator_v2;
}

}// namespace Neuralyzer::Transforms::V2::Temporal

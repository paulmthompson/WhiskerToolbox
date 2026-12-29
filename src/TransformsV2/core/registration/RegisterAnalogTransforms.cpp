/**
 * @file RegisterAnalogTransforms.cpp
 * @brief Static registration shard for `float` element/time-grouped and `AnalogTimeSeries` container transforms
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "algorithms/AnalogDifference/AnalogDifference.hpp"
#include "algorithms/AnalogEventThreshold/AnalogEventThreshold.hpp"
#include "algorithms/AnalogIntervalThreshold/AnalogIntervalThreshold.hpp"
#include "algorithms/AnalogToTensor/AnalogToTensor.hpp"
#include "algorithms/ImputeShortGaps/ImputeShortGaps.hpp"
#include "algorithms/SincInterpolation/SincInterpolation.hpp"
#include "algorithms/SumReduction/SumReduction.hpp"
#include "algorithms/ZScoreNormalization/ZScoreNormalizationV2.hpp"
#include "core/ElementRegistryRegistration.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "core/registration/ImputeShortGapsCoupling.hpp"
#include "extension/ParameterBindingRegistration.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::GlobalMomentCoupling;
using Entity::Lineage::PointwiseCoupling;

RegisterPipelineStepFactory<AnalogToTensorParams> const register_analog_to_tensor_step_factory{};

auto const register_sum_reduction = RegisterTimeGroupedTransform<float, float, SumReductionParams>(
        "SumReduction",
        sumReduction,
        TransformMetadata{
                .name = "SumReduction",
                .description = "Sum all float values at a time point into a single value",
                .category = "Statistics",
                .input_type = typeid(float),
                .output_type = typeid(float),
                .params_type = typeid(SumReductionParams),
                .is_time_grouped = true,
                .produces_single_output = true,
                .input_type_name = "float",
                .output_type_name = "float",
                .params_type_name = "SumReductionParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

auto const register_sum_reduction_ctx = RegisterContextTimeGroupedTransform<float, float, SumReductionParams>(
        "SumReductionWithContext",
        sumReductionWithContext,
        TransformMetadata{
                .name = "SumReductionWithContext",
                .description = "Sum all float values with progress reporting",
                .category = "Statistics",
                .input_type = typeid(float),
                .output_type = typeid(float),
                .params_type = typeid(SumReductionParams),
                .is_time_grouped = true,
                .input_type_name = "float",
                .output_type_name = "float",
                .params_type_name = "SumReductionParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

auto const register_zscore_v2_binding_applicator =
        RegisterBindingApplicator<ZScoreNormalizationParamsV2>();

auto const register_zscore_normalization_v2 = RegisterTransform<float, float, ZScoreNormalizationParamsV2>(
        "ZScoreNormalizeV2",
        zScoreNormalizationV2,
        TransformMetadata{
                .name = "ZScoreNormalizeV2",
                .description = "Normalize values to z-scores using value store bindings for mean and std_dev",
                .category = "Statistics",
                .input_type = typeid(float),
                .output_type = typeid(float),
                .params_type = typeid(ZScoreNormalizationParamsV2),
                .input_type_name = "float",
                .output_type_name = "float",
                .params_type_name = "ZScoreNormalizationParamsV2",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false},
        [](ZScoreNormalizationParamsV2 const & /*p*/) -> CouplingStencil {
            return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 2U};
        });

auto const register_analog_event_threshold = RegisterContainerTransform<
        AnalogTimeSeries, DigitalEventSeries, AnalogEventThresholdParams>(
        "AnalogEventThreshold",
        analogEventThreshold,
        ContainerTransformMetadata{
                .description = "Detect threshold crossing events with lockout period",
                .category = "Signal Processing",
                .input_type_name = "AnalogTimeSeries",
                .output_type_name = "DigitalEventSeries",
                .params_type_name = "AnalogEventThresholdParams",
                .annotate_schema = annotateAnalogEventThresholdSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](AnalogEventThresholdParams const & p) -> CouplingStencil {
            float const lockout = std::max(0.0f, p.lockout_time.value());
            if (!(lockout > 0.0f) || !std::isfinite(lockout)) {
                return PointwiseCoupling{};
            }
            return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 1U};
        });

auto const register_analog_interval_threshold = RegisterContainerTransform<
        AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
        "AnalogIntervalThreshold",
        analogIntervalThreshold,
        ContainerTransformMetadata{
                .description = "Detect intervals where signal meets threshold criteria",
                .category = "Signal Processing",
                .input_type_name = "AnalogTimeSeries",
                .output_type_name = "DigitalIntervalSeries",
                .params_type_name = "AnalogIntervalThresholdParams",
                .annotate_schema = annotateAnalogIntervalThresholdSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        globalSingleDofStencil);

auto const register_analog_difference = RegisterContainerTransform<
        AnalogTimeSeries, AnalogTimeSeries, AnalogDifferenceParams>(
        "AnalogDifference",
        analogDifference,
        ContainerTransformMetadata{
                .description = "Compute backward, central, or forward difference on an analog time series",
                .category = "Signal Processing",
                .input_type_name = "AnalogTimeSeries",
                .output_type_name = "AnalogTimeSeries",
                .params_type_name = "AnalogDifferenceParams",
                .annotate_schema = annotateAnalogDifferenceSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](AnalogDifferenceParams const & p) -> CouplingStencil {
            auto const w = static_cast<std::int64_t>(std::max(1, p.window.value()));
            switch (p.method) {
                case DifferenceMethod::Backward:
                    return buildSegmentedWindowStencil(w, 0, p.gap_policy, 2.0);
                case DifferenceMethod::Forward:
                    return buildSegmentedWindowStencil(0, w, p.gap_policy, 2.0);
                case DifferenceMethod::Central:
                default: {
                    auto const wd = static_cast<double>(w);
                    return buildSegmentedWindowStencil(w, w, p.gap_policy, 1.0 / (2.0 * wd * wd));
                }
            }
        });

auto const register_impute_short_gaps = RegisterContainerTransform<
        AnalogTimeSeries, AnalogTimeSeries, ImputeShortGapsParams>(
        "ImputeShortGaps",
        imputeShortGaps,
        ContainerTransformMetadata{
                .description = "Impute short physical ClockTicks gaps and NaN runs with PiecewiseRunMap provenance",
                .category = "Signal Processing",
                .input_type_name = "AnalogTimeSeries",
                .output_type_name = "AnalogTimeSeries",
                .params_type_name = "ImputeShortGapsParams",
                .annotate_schema = annotateImputeShortGapsSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        imputeShortGapsStencil);

auto const register_sinc_interpolation = RegisterContainerTransform<
        AnalogTimeSeries, AnalogTimeSeries, SincInterpolationParams>(
        "SincInterpolation",
        sincInterpolation,
        ContainerTransformMetadata{
                .description = "Band-limited sinc interpolation (Nyquist upsampling)",
                .category = "Signal Processing",
                .input_type_name = "AnalogTimeSeries",
                .output_type_name = "AnalogTimeSeries",
                .params_type_name = "SincInterpolationParams",
                .annotate_schema = annotateSincInterpolationSchema,
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](SincInterpolationParams const & p) -> CouplingStencil {
            if (p.upsampling_factor <= 1) {
                return PointwiseCoupling{};
            }
            auto const half_w = static_cast<std::int64_t>(std::max(1, p.kernel_half_width));
            return buildSegmentedWindowStencil(half_w, half_w, p.gap_policy, 1.0);
        });

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

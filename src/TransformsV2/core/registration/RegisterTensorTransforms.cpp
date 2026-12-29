/**
 * @file RegisterTensorTransforms.cpp
 * @brief Static registration shard for `TensorData` container transforms
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Tensors/TensorData.hpp"
#include "algorithms/ImputeShortGaps/ImputeShortGaps.hpp"
#include "algorithms/SpikeWaveformExtraction/SpikeWaveformExtraction.hpp"
#include "algorithms/SwindaleEventDetection/SwindaleEventDetection.hpp"
#include "algorithms/TensorCAR/TensorCAR.hpp"
#include "algorithms/TensorCentralDifference/TensorCentralDifference.hpp"
#include "algorithms/TensorICA/TensorICA.hpp"
#include "algorithms/TensorPCA/TensorPCA.hpp"
#include "algorithms/TensorRobustPCA/TensorRobustPCA.hpp"
#include "algorithms/TensorTSNE/TensorTSNE.hpp"
#include "algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.hpp"
#include "algorithms/TensorThreePointAngle/TensorThreePointAngle.hpp"
#include "algorithms/TensorToAnalog/TensorToAnalog.hpp"
#include "algorithms/TensorWhitening/TensorWhitening.hpp"
#include "core/ElementRegistryRegistration.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "core/registration/ImputeShortGapsCoupling.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::GlobalMomentCoupling;
using Entity::Lineage::WindowStencil;

RegisterPipelineStepFactory<TensorToAnalogParams> const register_tensor_to_analog_step_factory{};

auto const register_spike_waveform_extraction = RegisterBinaryContainerTransform<
        TensorData,
        DigitalEventSeries,
        TensorData,
        SpikeWaveformExtractionParams>(
        "SpikeWaveformExtraction",
        extractSpikeWaveforms,
        ContainerTransformMetadata{
                .description = "Extract spatio-temporal multichannel waveform snippets for detected spike events",
                .category = "Electrophysiology",
                .annotate_schema = annotateSpikeWaveformExtractionSchema,
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](SpikeWaveformExtractionParams const & p) -> CouplingStencil {
            auto const fs = static_cast<double>(p.sampling_rate_hz.value());
            double const search_pad_ms =
                    (p.alignment_mode == WaveformAlignmentMode::OriginalEventTime)
                            ? 0.0
                            : static_cast<double>(p.search_window_ms.value());
            double const pre_ms = static_cast<double>(p.pre_window_ms.value()) + search_pad_ms;
            double const post_ms = static_cast<double>(p.post_window_ms.value()) + search_pad_ms;
            auto const pre_samples = static_cast<std::int64_t>(std::ceil((pre_ms * fs) / 1000.0));
            auto const post_samples = static_cast<std::int64_t>(std::ceil((post_ms * fs) / 1000.0));
            return WindowStencil{
                    .past_extent = std::max<std::int64_t>(1, pre_samples),
                    .future_extent = std::max<std::int64_t>(1, post_samples),
                    .in_clock_ticks = false,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        });

auto const register_tensor_pca = RegisterContainerTransform<TensorData, TensorData, TensorPCAParams>(
        "TensorPCA",
        tensorPCA,
        ContainerTransformMetadata{
                .description = "Apply PCA dimensionality reduction to a TensorData",
                .category = "Dimensionality Reduction",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorPCAParams",
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](TensorPCAParams const & p) -> CouplingStencil {
            return GlobalMomentCoupling{
                    .couples_all_times = true,
                    .estimated_dofs = clampCouplingDofs(p.n_components)};
        });

auto const register_tensor_ica = RegisterContainerTransform<TensorData, TensorData, TensorICAParams>(
        "TensorICA",
        tensorICA,
        ContainerTransformMetadata{
                .description = "Apply ICA (RADICAL algorithm) to a TensorData",
                .category = "Dimensionality Reduction",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorICAParams",
                .is_expensive = true,
                .is_deterministic = false,
                .supports_cancellation = true},
        globalSingleDofStencil);

auto const register_tensor_tsne = RegisterContainerTransform<TensorData, TensorData, TensorTSNEParams>(
        "TensorTSNE",
        tensorTSNE,
        ContainerTransformMetadata{
                .description = "Apply t-SNE dimensionality reduction to a TensorData",
                .category = "Dimensionality Reduction",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorTSNEParams",
                .is_expensive = true,
                .is_deterministic = false,
                .supports_cancellation = true},
        globalSingleDofStencil);

auto const register_tensor_robust_pca = RegisterContainerTransform<TensorData, TensorData, TensorRobustPCAParams>(
        "TensorRobustPCA",
        tensorRobustPCA,
        ContainerTransformMetadata{
                .description = "Apply Robust PCA (ROSL) dimensionality reduction to a TensorData",
                .category = "Dimensionality Reduction",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorRobustPCAParams",
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](TensorRobustPCAParams const & p) -> CouplingStencil {
            return GlobalMomentCoupling{
                    .couples_all_times = true,
                    .estimated_dofs = clampCouplingDofs(p.n_components)};
        });

auto const register_tensor_car = RegisterContainerTransform<TensorData, TensorData, TensorCARParams>(
        "TensorCAR",
        tensorCAR,
        ContainerTransformMetadata{
                .description = "Apply Common Average Reference to a multi-channel TensorData",
                .category = "Signal Processing",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorCARParams",
                .annotate_schema = annotateTensorCARSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

auto const register_tensor_whitening = RegisterContainerTransform<TensorData, TensorData, TensorWhiteningParams>(
        "TensorWhitening",
        tensorWhitening,
        ContainerTransformMetadata{
                .description = "Apply robust ZCA whitening to the included channels of a multi-channel TensorData",
                .category = "Signal Processing",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorWhiteningParams",
                .annotate_schema = annotateTensorWhiteningSchema,
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true},
        globalSingleDofStencil);

auto const register_tensor_central_difference = RegisterContainerTransform<TensorData, TensorData, TensorCentralDifferenceParams>(
        "TensorCentralDifference",
        tensorCentralDifference,
        ContainerTransformMetadata{
                .description = "Append central-difference (delta) columns to a time-indexed tensor",
                .category = "Feature Engineering",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorCentralDifferenceParams",
                .annotate_schema = annotateTensorCentralDifferenceSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](TensorCentralDifferenceParams const & p) -> CouplingStencil {
            return buildSegmentedWindowStencil(1, 1, p.gap_policy, 0.5);
        });

auto const register_tensor_temporal_neighbors = RegisterContainerTransform<TensorData, TensorData, TensorTemporalNeighborParams>(
        "TensorTemporalNeighbors",
        tensorTemporalNeighbors,
        ContainerTransformMetadata{
                .description = "Augment time-indexed tensor with lag/lead feature columns",
                .category = "Feature Engineering",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "TensorTemporalNeighborParams",
                .annotate_schema = annotateTensorTemporalNeighborsSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        [](TensorTemporalNeighborParams const & p) -> CouplingStencil {
            auto const past = static_cast<std::int64_t>(std::max(0, p.lag_range));
            auto const future = static_cast<std::int64_t>(std::max(0, p.lead_range));
            return buildSegmentedWindowStencil(past, future, p.gap_policy, 1.0);
        });

auto const register_tensor_three_point_angle = RegisterContainerTransform<
        TensorData, AnalogTimeSeries, TensorThreePointAngleParams>(
        "TensorThreePointAngle",
        tensorThreePointAngle,
        ContainerTransformMetadata{
                .description = "Compute planar vertex angle (degrees) from three 2D keypoints stored as named columns of a 2D TensorData",
                .category = "Geometry",
                .input_type_name = "TensorData",
                .output_type_name = "AnalogTimeSeries",
                .params_type_name = "TensorThreePointAngleParams",
                .annotate_schema = annotateTensorThreePointAngleSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

auto const register_tensor_impute_short_gaps = RegisterContainerTransform<
        TensorData, TensorData, ImputeShortGapsParams>(
        "TensorImputeShortGaps",
        tensorImputeShortGaps,
        ContainerTransformMetadata{
                .description = "Impute short physical ClockTicks gaps and per-column NaN runs in a 2D TensorData",
                .category = "Signal Processing",
                .input_type_name = "TensorData",
                .output_type_name = "TensorData",
                .params_type_name = "ImputeShortGapsParams",
                .annotate_schema = annotateImputeShortGapsSchema,
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true},
        imputeShortGapsStencil);

auto const register_swindale_event_detection = RegisterContainerTransform<
        TensorData, DigitalEventSeries, SwindaleEventDetectionParams>(
        "SwindaleEventDetection",
        swindaleEventDetection,
        ContainerTransformMetadata{
                .description = "Detect multi-channel spike events across polytrode and MEA recording channels using Swindale's two-stage algorithm",
                .category = "Electrophysiology",
                .input_type_name = "TensorData",
                .output_type_name = "DigitalEventSeries",
                .params_type_name = "SwindaleEventDetectionParams",
                .annotate_schema = annotateSwindaleEventDetectionSchema,
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true},
        globalSingleDofStencil);

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

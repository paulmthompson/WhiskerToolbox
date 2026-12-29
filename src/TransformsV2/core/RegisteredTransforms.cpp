#include "core/RegisteredTransforms.hpp"

#include "algorithms/AnalogDifference/AnalogDifference.hpp"
#include "algorithms/AnalogEventThreshold/AnalogEventThreshold.hpp"
#include "algorithms/AnalogIntervalPeak/AnalogIntervalPeak.hpp"
#include "algorithms/AnalogIntervalThreshold/AnalogIntervalThreshold.hpp"
#include "algorithms/AnalogToTensor/AnalogToTensor.hpp"
#include "algorithms/DigitalIntervalBoolean/DigitalIntervalBoolean.hpp"
#include "algorithms/EventToInterval/EventToInterval.hpp"
#include "algorithms/ImputeShortGaps/ImputeShortGaps.hpp"
#include "algorithms/IntervalReduction/IntervalReduction.hpp"
#include "algorithms/IntervalToEvent/IntervalToEvent.hpp"
#include "algorithms/IntervalToTick/IntervalToTick.hpp"
#include "algorithms/LineAngle/LineAngle.hpp"
#include "algorithms/LineBaseFlip/LineBaseFlip.hpp"
#include "algorithms/LineClip/LineClip.hpp"
#include "algorithms/LineCurvature/LineCurvature.hpp"
#include "algorithms/LineExtend/LineExtend.hpp"
#include "algorithms/LineLength/LineLength.hpp"
#include "algorithms/LineMinPointDist/LineMinPointDist.hpp"
#include "algorithms/LinePointExtraction/LinePointExtraction.hpp"
#include "algorithms/LineResample/LineResample.hpp"
#include "algorithms/LineSubsegment/LineSubsegment.hpp"
#include "algorithms/MaskArea/MaskArea.hpp"
#include "algorithms/MaskCentroid/MaskCentroid.hpp"
#include "algorithms/MaskMedianFilter/MaskMedianFilter.hpp"
#include "algorithms/MaskSkeletonize/MaskSkeletonize.hpp"
#include "algorithms/MaskToLine/MaskToLine.hpp"
#include "algorithms/PointCoordinate/PointCoordinate.hpp"
#include "algorithms/PointCoordinateReduction/PointCoordinateReduction.hpp"
#include "algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.hpp"
#include "algorithms/RemoveLineOutliers/RemoveLineOutliers.hpp"
#include "algorithms/SincInterpolation/SincInterpolation.hpp"
#include "algorithms/SpikeWaveformExtraction/SpikeWaveformExtraction.hpp"
#include "algorithms/SumReduction/SumReduction.hpp"
#include "algorithms/SwindaleEventDetection/SwindaleEventDetection.hpp"
#include "algorithms/Temporal/NormalizeTime.hpp"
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
#include "algorithms/TickToInterval/TickToInterval.hpp"
#include "algorithms/ZScoreNormalization/ZScoreNormalizationV2.hpp"
#include "core/ElementRegistryRegistration.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "extension/ParameterBindingRegistration.hpp"
#include "io/PipelineLoader.hpp"// registerPipelineStepFactoryFor

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

namespace Neuralyzer::Transforms::V2::Examples {

// ============================================================================
// Pipeline Step Factory Registration
// ============================================================================
//
// Register PipelineStep factories for all parameter types.
// This must happen after PipelineStep is fully defined (from PipelineLoader.hpp include).
//
// Note: JSON deserializers and typed executors are registered automatically
// when transforms are registered via ElementRegistry::registerTransform().
// ============================================================================

namespace {

// Register PipelineStep factories for all parameter types used in this file
bool const init_pipeline_factories = []() {
    registerPipelineStepFactoryFor<NoParams>();
    registerPipelineStepFactoryFor<MaskAreaParams>();
    registerPipelineStepFactoryFor<MaskCentroidParams>();
    registerPipelineStepFactoryFor<MaskMedianFilterParams>();
    registerPipelineStepFactoryFor<MaskSkeletonizeParams>();
    registerPipelineStepFactoryFor<MaskToLineParams>();
    registerPipelineStepFactoryFor<RemoveLineOutliersParams>();
    registerPipelineStepFactoryFor<SumReductionParams>();
    registerPipelineStepFactoryFor<LineAngleParams>();
    registerPipelineStepFactoryFor<LineBaseFlipParams>();
    registerPipelineStepFactoryFor<LineClipParams>();
    registerPipelineStepFactoryFor<LineExtendParams>();
    registerPipelineStepFactoryFor<LineCurvatureParams>();
    registerPipelineStepFactoryFor<LineLengthParams>();
    registerPipelineStepFactoryFor<LineMinPointDistParams>();
    registerPipelineStepFactoryFor<LinePointExtractionParams>();
    registerPipelineStepFactoryFor<LineResampleParams>();
    registerPipelineStepFactoryFor<LineSubsegmentParams>();
    registerPipelineStepFactoryFor<AnalogEventThresholdParams>();
    registerPipelineStepFactoryFor<AnalogIntervalPeakParams>();
    registerPipelineStepFactoryFor<AnalogIntervalThresholdParams>();
    registerPipelineStepFactoryFor<DigitalIntervalBooleanParams>();
    registerPipelineStepFactoryFor<EventToIntervalParams>();
    registerPipelineStepFactoryFor<IntervalToEventParams>();
    registerPipelineStepFactoryFor<IntervalToTickParams>();
    registerPipelineStepFactoryFor<TickToIntervalParams>();
    registerPipelineStepFactoryFor<PruneOverlappingIntervalsParams>();
    registerPipelineStepFactoryFor<PointCoordinateParams>();
    registerPipelineStepFactoryFor<PointCoordinateReductionParams>();
    registerPipelineStepFactoryFor<IntervalReductionParams>();
    registerPipelineStepFactoryFor<ZScoreNormalizationParamsV2>();
    registerPipelineStepFactoryFor<AnalogDifferenceParams>();
    registerPipelineStepFactoryFor<ImputeShortGapsParams>();
    registerPipelineStepFactoryFor<SincInterpolationParams>();
    registerPipelineStepFactoryFor<NormalizeTimeParamsV2>();
    registerPipelineStepFactoryFor<ShiftDigitalEventSeriesParams>();
    registerPipelineStepFactoryFor<TensorPCAParams>();
    registerPipelineStepFactoryFor<TensorICAParams>();
    registerPipelineStepFactoryFor<TensorTSNEParams>();
    registerPipelineStepFactoryFor<TensorRobustPCAParams>();
    registerPipelineStepFactoryFor<TensorTemporalNeighborParams>();
    registerPipelineStepFactoryFor<TensorCentralDifferenceParams>();
    registerPipelineStepFactoryFor<TensorThreePointAngleParams>();
    registerPipelineStepFactoryFor<AnalogToTensorParams>();
    registerPipelineStepFactoryFor<TensorCARParams>();
    registerPipelineStepFactoryFor<TensorWhiteningParams>();
    registerPipelineStepFactoryFor<TensorToAnalogParams>();
    registerPipelineStepFactoryFor<SwindaleEventDetectionParams>();
    registerPipelineStepFactoryFor<SpikeWaveformExtractionParams>();
    return true;
}();

}// anonymous namespace

// ============================================================================
// Compile-Time Transform Registration
// ============================================================================

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::GlobalMomentCoupling;
using Entity::Lineage::IntervalWindowCoupling;
using Entity::Lineage::PointwiseCoupling;
using Entity::Lineage::WindowStencil;

[[nodiscard]] CouplingStencil imputeShortGapsStencil(ImputeShortGapsParams const & p) noexcept {
    bool const in_ticks = (p.max_bridge_ticks.value() > 0);
    std::int64_t const base = in_ticks ? p.max_bridge_ticks.value() : 2;
    switch (p.method) {
        case TemporalImputationMethod::ZeroOrderHold:
            return WindowStencil{
                    .past_extent = base,
                    .future_extent = 0,
                    .in_clock_ticks = in_ticks,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        case TemporalImputationMethod::CubicSpline: {
            constexpr std::int64_t kHalfMax = std::numeric_limits<std::int64_t>::max() / 2;
            std::int64_t const ext =
                    (base > kHalfMax) ? std::numeric_limits<std::int64_t>::max() : (base * 2);
            return WindowStencil{
                    .past_extent = ext,
                    .future_extent = ext,
                    .in_clock_ticks = in_ticks,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        }
        case TemporalImputationMethod::Linear:
        case TemporalImputationMethod::Nearest:
        default:
            return WindowStencil{
                    .past_extent = base,
                    .future_extent = base,
                    .in_clock_ticks = in_ticks,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
    }
}

// Register MaskAreaTransform
auto const register_mask_area = RegisterTransform<Mask2D, float, MaskAreaParams>(
        "CalculateMaskArea",
        calculateMaskArea,
        TransformMetadata{
                .name = "CalculateMaskArea",
                .description = "Calculate the area of a mask in pixels",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(float),
                .params_type = typeid(MaskAreaParams),
                .input_type_name = "Mask2D",
                .output_type_name = "float",
                .params_type_name = "MaskAreaParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version
auto const register_mask_area_ctx = RegisterContextTransform<Mask2D, float, MaskAreaParams>(
        "CalculateMaskAreaWithContext",
        calculateMaskAreaWithContext,
        TransformMetadata{
                .name = "CalculateMaskAreaWithContext",
                .description = "Calculate the area of a mask with progress reporting",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(float),
                .params_type = typeid(MaskAreaParams),
                .input_type_name = "Mask2D",
                .output_type_name = "float",
                .params_type_name = "MaskAreaParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register MaskCentroidTransform
auto const register_mask_centroid = RegisterTransform<Mask2D, Point2D<float>, MaskCentroidParams>(
        "CalculateMaskCentroid",
        calculateMaskCentroid,
        TransformMetadata{
                .name = "CalculateMaskCentroid",
                .description = "Calculate the centroid (center of mass) of a mask",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Point2D<float>),
                .params_type = typeid(MaskCentroidParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Point2D<float>",
                .params_type_name = "MaskCentroidParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of MaskCentroid
auto const register_mask_centroid_ctx = RegisterContextTransform<Mask2D, Point2D<float>, MaskCentroidParams>(
        "CalculateMaskCentroidWithContext",
        calculateMaskCentroidWithContext,
        TransformMetadata{
                .name = "CalculateMaskCentroidWithContext",
                .description = "Calculate the centroid of a mask with progress reporting",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Point2D<float>),
                .params_type = typeid(MaskCentroidParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Point2D<float>",
                .params_type_name = "MaskCentroidParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register MaskMedianFilterTransform (Unary - takes Mask2D, returns Mask2D)
auto const register_mask_median_filter = RegisterTransform<Mask2D, Mask2D, MaskMedianFilterParams>(
        "MedianFilterMask",
        applyMedianFilter,
        TransformMetadata{
                .name = "MedianFilterMask",
                .description = "Apply median filtering to smooth mask boundaries and remove noise",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Mask2D),
                .params_type = typeid(MaskMedianFilterParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Mask2D",
                .params_type_name = "MaskMedianFilterParams",
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of MaskMedianFilter
auto const register_mask_median_filter_ctx = RegisterContextTransform<Mask2D, Mask2D, MaskMedianFilterParams>(
        "MedianFilterMaskWithContext",
        applyMedianFilterWithContext,
        TransformMetadata{
                .name = "MedianFilterMaskWithContext",
                .description = "Apply median filtering to a mask with progress reporting",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Mask2D),
                .params_type = typeid(MaskMedianFilterParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Mask2D",
                .params_type_name = "MaskMedianFilterParams",
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register MaskSkeletonizeTransform (Unary - takes Mask2D, returns Mask2D)
auto const register_mask_skeletonize = RegisterTransform<Mask2D, Mask2D, MaskSkeletonizeParams>(
        "SkeletonizeMask",
        skeletonizeMask,
        TransformMetadata{
                .name = "SkeletonizeMask",
                .description = "Skeletonize a binary mask to a single-pixel-wide centerline",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Mask2D),
                .params_type = typeid(MaskSkeletonizeParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Mask2D",
                .params_type_name = "MaskSkeletonizeParams",
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of MaskSkeletonize
auto const register_mask_skeletonize_ctx = RegisterContextTransform<Mask2D, Mask2D, MaskSkeletonizeParams>(
        "SkeletonizeMaskWithContext",
        skeletonizeMaskWithContext,
        TransformMetadata{
                .name = "SkeletonizeMaskWithContext",
                .description = "Skeletonize a binary mask with progress reporting",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Mask2D),
                .params_type = typeid(MaskSkeletonizeParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Mask2D",
                .params_type_name = "MaskSkeletonizeParams",
                .is_expensive = true,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register MaskToLineTransform (Unary - takes Mask2D, returns Line2D)
auto const register_mask_to_line = RegisterTransform<Mask2D, Line2D, MaskToLineParams>(
        "MaskToLine",
        maskToLine,
        TransformMetadata{
                .name = "MaskToLine",
                .description = "Order mask points into a directed line polyline",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(MaskToLineParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Line2D",
                .params_type_name = "MaskToLineParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of MaskToLine
auto const register_mask_to_line_ctx = RegisterContextTransform<Mask2D, Line2D, MaskToLineParams>(
        "MaskToLineWithContext",
        maskToLineWithContext,
        TransformMetadata{
                .name = "MaskToLineWithContext",
                .description = "Order mask points into a line with progress reporting",
                .category = "Image Processing",
                .input_type = typeid(Mask2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(MaskToLineParams),
                .input_type_name = "Mask2D",
                .output_type_name = "Line2D",
                .params_type_name = "MaskToLineParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register RemoveLineOutliersTransform (Unary - takes Line2D, returns Line2D)
auto const register_remove_line_outliers = RegisterTransform<Line2D, Line2D, RemoveLineOutliersParams>(
        "RemoveLineOutliers",
        removeLineOutliers,
        TransformMetadata{
                .name = "RemoveLineOutliers",
                .description = "Remove geometric outlier points from an ordered line via polynomial fitting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(RemoveLineOutliersParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "RemoveLineOutliersParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of RemoveLineOutliers
auto const register_remove_line_outliers_ctx = RegisterContextTransform<Line2D, Line2D, RemoveLineOutliersParams>(
        "RemoveLineOutliersWithContext",
        removeLineOutliersWithContext,
        TransformMetadata{
                .name = "RemoveLineOutliersWithContext",
                .description = "Remove geometric outlier points from a line with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(RemoveLineOutliersParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "RemoveLineOutliersParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register SumReductionTransform (time-grouped)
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

// Register context-aware version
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

// Register LineMinPointDistTransform (Binary - takes two inputs)
auto const register_line_min_point_dist = RegisterBinaryTransform<
        Line2D,
        Point2D<float>,
        float,
        LineMinPointDistParams>(
        "CalculateLineMinPointDistance",
        calculateLineMinPointDistance,
        TransformMetadata{
                .name = "CalculateLineMinPointDistance",
                .description = "Calculate distance from a point to a line (1:1 matching)",
                .category = "Geometry",
                .input_type = typeid(std::tuple<Line2D, Point2D<float>>),
                .output_type = typeid(float),
                .params_type = typeid(LineMinPointDistParams),
                .is_multi_input = true,
                .input_arity = 2,
                .input_type_name = "std::tuple<Line2D, Point2D<float>>",
                .output_type_name = "float",
                .params_type_name = "LineMinPointDistParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false,
        });

// Register LineClipTransform (Binary - takes two Line2D inputs)
auto const register_line_clip = RegisterBinaryTransform<
        Line2D,
        Line2D,
        Line2D,
        LineClipParams>(
        "ClipLineAtReference",
        clipLineAtReference,
        TransformMetadata{
                .name = "ClipLineAtReference",
                .description = "Clip a line at its intersection with a reference line",
                .category = "Geometry",
                .input_type = typeid(std::tuple<Line2D, Line2D>),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineClipParams),
                .is_multi_input = true,
                .input_arity = 2,
                .input_type_name = "std::tuple<Line2D, Line2D>",
                .output_type_name = "Line2D",
                .params_type_name = "LineClipParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false,
        });

// Register LineExtendTransform (Binary - takes two Line2D inputs)
auto const register_line_extend = RegisterBinaryTransform<
        Line2D,
        Line2D,
        Line2D,
        LineExtendParams>(
        "ExtendLineAtReference",
        extendLineAtReference,
        TransformMetadata{
                .name = "ExtendLineAtReference",
                .description = "Extend a line along a smoothed tangent until it intersects a reference line",
                .category = "Geometry",
                .input_type = typeid(std::tuple<Line2D, Line2D>),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineExtendParams),
                .is_multi_input = true,
                .input_arity = 2,
                .input_type_name = "std::tuple<Line2D, Line2D>",
                .output_type_name = "Line2D",
                .params_type_name = "LineExtendParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false,
        });

// Register LineAngleTransform (Unary - takes Line2D, returns float)
auto const register_line_angle = RegisterTransform<Line2D, float, LineAngleParams>(
        "CalculateLineAngle",
        calculateLineAngle,
        TransformMetadata{
                .name = "CalculateLineAngle",
                .description = "Calculate the angle at a position along a line",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(float),
                .params_type = typeid(LineAngleParams),
                .input_type_name = "Line2D",
                .output_type_name = "float",
                .params_type_name = "LineAngleParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LineAngle
auto const register_line_angle_ctx = RegisterContextTransform<Line2D, float, LineAngleParams>(
        "CalculateLineAngleWithContext",
        calculateLineAngleWithContext,
        TransformMetadata{
                .name = "CalculateLineAngleWithContext",
                .description = "Calculate the angle at a position along a line with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(float),
                .params_type = typeid(LineAngleParams),
                .input_type_name = "Line2D",
                .output_type_name = "float",
                .params_type_name = "LineAngleParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register LineCurvatureTransform (Unary - takes Line2D, returns float)
auto const register_line_curvature = RegisterTransform<Line2D, float, LineCurvatureParams>(
        "CalculateLineCurvature",
        calculateLineCurvature,
        TransformMetadata{
                .name = "CalculateLineCurvature",
                .description = "Calculate the curvature at a position along a line using polynomial fit",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(float),
                .params_type = typeid(LineCurvatureParams),
                .input_type_name = "Line2D",
                .output_type_name = "float",
                .params_type_name = "LineCurvatureParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LineCurvature
auto const register_line_curvature_ctx = RegisterContextTransform<Line2D, float, LineCurvatureParams>(
        "CalculateLineCurvatureWithContext",
        calculateLineCurvatureWithContext,
        TransformMetadata{
                .name = "CalculateLineCurvatureWithContext",
                .description = "Calculate the curvature at a position along a line with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(float),
                .params_type = typeid(LineCurvatureParams),
                .input_type_name = "Line2D",
                .output_type_name = "float",
                .params_type_name = "LineCurvatureParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register LineLengthTransform (Unary — Line2D → float)
auto const register_line_length = RegisterTransform<Line2D, float, LineLengthParams>(
        "CalculateLineLength",
        calculateLineLength,
        TransformMetadata{
                .name = "CalculateLineLength",
                .description = "Calculate the total arc length of a line",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(float),
                .params_type = typeid(LineLengthParams),
                .input_type_name = "Line2D",
                .output_type_name = "float",
                .params_type_name = "LineLengthParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LineLength
auto const register_line_length_ctx = RegisterContextTransform<Line2D, float, LineLengthParams>(
        "CalculateLineLengthWithContext",
        calculateLineLengthWithContext,
        TransformMetadata{
                .name = "CalculateLineLengthWithContext",
                .description = "Calculate the total arc length of a line with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(float),
                .params_type = typeid(LineLengthParams),
                .input_type_name = "Line2D",
                .output_type_name = "float",
                .params_type_name = "LineLengthParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register LineBaseFlipTransform (Unary - takes Line2D, returns Line2D)
auto const register_line_base_flip = RegisterTransform<Line2D, Line2D, LineBaseFlipParams>(
        "FlipLineBase",
        flipLineBase,
        TransformMetadata{
                .name = "FlipLineBase",
                .description = "Flip line orientation based on distance to a reference point",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineBaseFlipParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "LineBaseFlipParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LineBaseFlip
auto const register_line_base_flip_ctx = RegisterContextTransform<Line2D, Line2D, LineBaseFlipParams>(
        "FlipLineBaseWithContext",
        flipLineBaseWithContext,
        TransformMetadata{
                .name = "FlipLineBaseWithContext",
                .description = "Flip line orientation based on distance to a reference point with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineBaseFlipParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "LineBaseFlipParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register LineResampleTransform (Unary - takes Line2D, returns Line2D)
auto const register_line_resample = RegisterTransform<Line2D, Line2D, LineResampleParams>(
        "ResampleLine",
        resampleLine,
        TransformMetadata{
                .name = "ResampleLine",
                .description = "Resample, simplify, or polynomial-smooth a line",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineResampleParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "LineResampleParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LineResample
auto const register_line_resample_ctx = RegisterContextTransform<Line2D, Line2D, LineResampleParams>(
        "ResampleLineWithContext",
        resampleLineWithContext,
        TransformMetadata{
                .name = "ResampleLineWithContext",
                .description = "Resample, simplify, or polynomial-smooth a line with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineResampleParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "LineResampleParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register LineSubsegment (Unary - takes Line2D, returns Line2D)
auto const register_line_subsegment = RegisterTransform<Line2D, Line2D, LineSubsegmentParams>(
        "ExtractLineSubsegment",
        extractLineSubsegment,
        TransformMetadata{
                .name = "ExtractLineSubsegment",
                .description = "Extract a subsegment from a line between specified fractional positions using Direct or Parametric method",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineSubsegmentParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "LineSubsegmentParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LineSubsegment
auto const register_line_subsegment_ctx = RegisterContextTransform<Line2D, Line2D, LineSubsegmentParams>(
        "ExtractLineSubsegmentWithContext",
        extractLineSubsegmentWithContext,
        TransformMetadata{
                .name = "ExtractLineSubsegmentWithContext",
                .description = "Extract a line subsegment with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Line2D),
                .params_type = typeid(LineSubsegmentParams),
                .input_type_name = "Line2D",
                .output_type_name = "Line2D",
                .params_type_name = "LineSubsegmentParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register LinePointExtraction (Unary - takes Line2D, returns Point2D<float>)
auto const register_line_point_extraction = RegisterTransform<Line2D, Point2D<float>, LinePointExtractionParams>(
        "ExtractLinePoint",
        extractLinePoint,
        TransformMetadata{
                .name = "ExtractLinePoint",
                .description = "Extract a point at a specified fractional position along a line",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Point2D<float>),
                .params_type = typeid(LinePointExtractionParams),
                .input_type_name = "Line2D",
                .output_type_name = "Point2D<float>",
                .params_type_name = "LinePointExtractionParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

// Register context-aware version of LinePointExtraction
auto const register_line_point_extraction_ctx = RegisterContextTransform<Line2D, Point2D<float>, LinePointExtractionParams>(
        "ExtractLinePointWithContext",
        extractLinePointWithContext,
        TransformMetadata{
                .name = "ExtractLinePointWithContext",
                .description = "Extract a point at a specified position along a line with progress reporting",
                .category = "Geometry",
                .input_type = typeid(Line2D),
                .output_type = typeid(Point2D<float>),
                .params_type = typeid(LinePointExtractionParams),
                .input_type_name = "Line2D",
                .output_type_name = "Point2D<float>",
                .params_type_name = "LinePointExtractionParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

// Register ZScoreNormalizationV2 (Value Store Binding Transform)
// Uses pre_reductions to compute mean/std instead of preprocessing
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

// Register AnalogEventThreshold (Container Transform)
void registerAnalogEventThreshold() {
    auto & registry = ElementRegistry::instance();
    registry.registerContainerTransform<AnalogTimeSeries, DigitalEventSeries, AnalogEventThresholdParams>(
            "AnalogEventThreshold",
            analogEventThreshold,
            ContainerTransformMetadata{
                    .description = "Detect threshold crossing events with lockout period",
                    .category = "Signal Processing",
                    .input_type_name = "AnalogTimeSeries",
                    .output_type_name = "DigitalEventSeries",
                    .params_type_name = "AnalogEventThresholdParams",
                    .annotate_schema = Examples::annotateAnalogEventThresholdSchema,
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
}

// Register AnalogIntervalPeak (Binary Container Transform)
void registerAnalogIntervalPeak() {
    auto & registry = ElementRegistry::instance();
    registry.registerBinaryContainerTransform<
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
}

// Register AnalogIntervalThreshold (Container Transform)
void registerAnalogIntervalThreshold() {
    auto & registry = ElementRegistry::instance();
    registry.registerContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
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
}

// Register DigitalIntervalBoolean (Binary Container Transform) - compile-time registration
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

// Register AnalogIntervalReduction (Binary Container Transform)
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

// Register EventIntervalReduction (Binary Container Transform)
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

// Register IntervalOverlapReduction (Binary Container Transform)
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

// Register SpikeWaveformExtraction (Binary Container Transform: TensorData + DigitalEventSeries → TensorData)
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
            double const fs = static_cast<double>(p.sampling_rate_hz.value());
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

// Register TensorPCA (Container Transform: TensorData → TensorData)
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

// Register TensorICA (Container Transform: TensorData → TensorData)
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

// Register TensorTSNE (Container Transform: TensorData → TensorData)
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

// Register TensorRobustPCA (Container Transform: TensorData → TensorData)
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

// Register TensorCAR (Container Transform: TensorData → TensorData)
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

// Register TensorWhitening (Container Transform: TensorData → TensorData)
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

// Register TensorCentralDifference (Container Transform: TensorData → TensorData)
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

// Register TensorTemporalNeighbors (Container Transform: TensorData → TensorData)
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

// Register TensorThreePointAngle (Container Transform: TensorData → AnalogTimeSeries)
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
                    double const wd = static_cast<double>(w);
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

auto const register_point_coordinate = RegisterContainerTransform<
        PointData, RaggedAnalogTimeSeries, PointCoordinateParams>(
        "PointCoordinate",
        pointCoordinate,
        ContainerTransformMetadata{
                .description = "Extract X or Y coordinate from points",
                .category = "Geometry",
                .input_type_name = "PointData",
                .output_type_name = "RaggedAnalogTimeSeries",
                .params_type_name = "PointCoordinateParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

auto const register_point_coordinate_reduction = RegisterContainerTransform<
        PointData, AnalogTimeSeries, PointCoordinateReductionParams>(
        "PointCoordinateReduction",
        pointCoordinateReduction,
        ContainerTransformMetadata{
                .description = "Extract X or Y coordinate from points and reduce ragged dimensions",
                .category = "Geometry",
                .input_type_name = "PointData",
                .output_type_name = "AnalogTimeSeries",
                .params_type_name = "PointCoordinateReductionParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = true});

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

auto const container_transform_registration = []() {
    registerAnalogEventThreshold();
    registerAnalogIntervalPeak();
    registerAnalogIntervalThreshold();
    // DigitalIntervalBoolean is now registered via compile-time RAII above
    // IntervalReduction transforms are registered via compile-time RAII above
    return true;
}();

}// anonymous namespace

}// namespace Neuralyzer::Transforms::V2::Examples

/**
 * @file RegisterLineTransforms.cpp
 * @brief Static registration shard for unary and binary `Line2D` element transforms
 */
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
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
#include "algorithms/RemoveLineOutliers/RemoveLineOutliers.hpp"
#include "core/ElementRegistryRegistration.hpp"

#include <tuple>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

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
                .supports_cancellation = false});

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
                .supports_cancellation = false});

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
                .supports_cancellation = false});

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

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

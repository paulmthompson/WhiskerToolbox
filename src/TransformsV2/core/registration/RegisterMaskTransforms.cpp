/**
 * @file RegisterMaskTransforms.cpp
 * @brief Static registration shard for `Mask2D` element transforms
 */
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "algorithms/MaskArea/MaskArea.hpp"
#include "algorithms/MaskCentroid/MaskCentroid.hpp"
#include "algorithms/MaskMedianFilter/MaskMedianFilter.hpp"
#include "algorithms/MaskSkeletonize/MaskSkeletonize.hpp"
#include "algorithms/MaskToLine/MaskToLine.hpp"
#include "core/ElementRegistryRegistration.hpp"

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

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

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

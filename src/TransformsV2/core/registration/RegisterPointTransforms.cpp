/**
 * @file RegisterPointTransforms.cpp
 * @brief Static registration shard for `Point2D<float>` element and `PointData` container transforms
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/points.hpp"
#include "Points/Point_Data.hpp"
#include "algorithms/PointCoordinate/PointCoordinate.hpp"
#include "algorithms/PointCoordinateReduction/PointCoordinateReduction.hpp"
#include "core/ElementRegistryRegistration.hpp"

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

auto const register_point_coordinate = RegisterTransform<
        Point2D<float>, float, PointCoordinateParams>(
        "PointCoordinate",
        pointCoordinate,
        TransformMetadata{
                .name = "PointCoordinate",
                .description = "Extract X or Y coordinate from points",
                .category = "Geometry",
                .input_type = typeid(Point2D<float>),
                .output_type = typeid(float),
                .params_type = typeid(PointCoordinateParams),
                .input_type_name = "Point2D<float>",
                .output_type_name = "float",
                .params_type_name = "PointCoordinateParams",
                .is_expensive = false,
                .is_deterministic = true,
                .supports_cancellation = false});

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

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

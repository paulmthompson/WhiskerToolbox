/**
 * @file RegisterPointTransforms.cpp
 * @brief Static registration shard for `PointData` container transforms
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "Points/Point_Data.hpp"
#include "algorithms/PointCoordinate/PointCoordinate.hpp"
#include "algorithms/PointCoordinateReduction/PointCoordinateReduction.hpp"
#include "core/ElementRegistryRegistration.hpp"

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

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

}// namespace

}// namespace Neuralyzer::Transforms::V2::Examples

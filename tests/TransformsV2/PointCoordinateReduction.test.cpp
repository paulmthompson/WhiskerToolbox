#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Points/Point_Data.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "algorithms/PointCoordinateReduction/PointCoordinateReduction.hpp"

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

TEST_CASE("PointCoordinateReduction FirstReduction") {
    // Setup
    auto input_builder = PointData::builder();
    input_builder.append(TimeFrameIndex(1), Point2D<float>{10.0f, 20.0f});
    input_builder.append(TimeFrameIndex(1), Point2D<float>{15.0f, 25.0f});
    input_builder.append(TimeFrameIndex(2), Point2D<float>{30.0f, 40.0f});
    auto input = std::move(input_builder).build();

    PointCoordinateReductionParams params;
    params.coordinate = PointCoordinateComponent::X;
    params.reduction = PointReductionMethod::First;

    ComputeContext ctx;
    auto output = pointCoordinateReduction(*input, params, ctx);

    REQUIRE(output != nullptr);
    REQUIRE(output->getNumSamples() == 2);

    auto ts = output->getTimeSeries();
    REQUIRE(ts[0] == TimeFrameIndex(1));
    REQUIRE(ts[1] == TimeFrameIndex(2));

    REQUIRE_THAT(output->getAtTime(TimeFrameIndex(1)).value(), Catch::Matchers::WithinAbs(10.0f, 1e-5f));
    REQUIRE_THAT(output->getAtTime(TimeFrameIndex(2)).value(), Catch::Matchers::WithinAbs(30.0f, 1e-5f));
}

TEST_CASE("PointCoordinateReduction MeanReduction") {
    auto input_builder = PointData::builder();
    input_builder.append(TimeFrameIndex(1), Point2D<float>{10.0f, 20.0f});
    input_builder.append(TimeFrameIndex(1), Point2D<float>{20.0f, 30.0f});
    input_builder.append(TimeFrameIndex(2), Point2D<float>{30.0f, 40.0f});
    auto input = std::move(input_builder).build();

    PointCoordinateReductionParams params;
    params.coordinate = PointCoordinateComponent::Y;// Test Y coordinate
    params.reduction = PointReductionMethod::Mean;

    ComputeContext ctx;
    auto output = pointCoordinateReduction(*input, params, ctx);

    REQUIRE(output != nullptr);
    REQUIRE_THAT(output->getAtTime(TimeFrameIndex(1)).value(), Catch::Matchers::WithinAbs(25.0f, 1e-5f));
    REQUIRE_THAT(output->getAtTime(TimeFrameIndex(2)).value(), Catch::Matchers::WithinAbs(40.0f, 1e-5f));
}

TEST_CASE("PointCoordinateReduction EmptyData") {
    PointData input;
    PointCoordinateReductionParams params;
    ComputeContext ctx;
    auto output = pointCoordinateReduction(input, params, ctx);

    REQUIRE(output != nullptr);
    REQUIRE(output->getNumSamples() == 0);
}

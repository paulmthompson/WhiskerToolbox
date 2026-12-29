/**
 * @file PointCoordinate.test.cpp
 * @brief Unit tests for `PointCoordinate` (`Point2D<float> -> float`) element transform,
 *        container lifting over `PointData`, cross-geometry fusion, and row type-chain resolution
 */
#include "TransformsV2/algorithms/PointCoordinate/PointCoordinate.hpp"

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <variant>
#include <vector>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

namespace {

[[nodiscard]] std::shared_ptr<TimeFrame> makeIdentityTimeFrame(int count) {
    std::vector<ClockTicks> ticks;
    ticks.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        ticks.emplace_back(i);
    }
    return std::make_shared<TimeFrame>(std::move(ticks));
}

}// namespace

TEST_CASE("PointCoordinate - Direct element evaluation for X, Y, negative, and NaN coordinates",
          "[TransformsV2][PointCoordinate]") {
    Point2D<float> const pt{-12.5f, 34.25f};
    CHECK(pointCoordinate(pt, PointCoordinateParams{.coordinate = PointCoordinateComponent::X}) == -12.5f);
    CHECK(pointCoordinate(pt, PointCoordinateParams{.coordinate = PointCoordinateComponent::Y}) == 34.25f);

    float const nan_val = std::numeric_limits<float>::quiet_NaN();
    Point2D<float> const nan_pt{nan_val, 7.0f};
    CHECK(std::isnan(pointCoordinate(nan_pt, PointCoordinateParams{.coordinate = PointCoordinateComponent::X})));
    CHECK(pointCoordinate(nan_pt, PointCoordinateParams{.coordinate = PointCoordinateComponent::Y}) == 7.0f);
}

TEST_CASE("PointCoordinate - ElementRegistry metadata, JSON loading, pointwise stencil, and batch execution",
          "[TransformsV2][PointCoordinate]") {
    auto const & reg = ElementRegistry::instance();
    auto const * meta = reg.getMetadata("PointCoordinate");
    REQUIRE(meta != nullptr);
    CHECK(meta->input_type == typeid(Point2D<float>));
    CHECK(meta->output_type == typeid(float));
    CHECK(reg.getContainerMetadata("PointCoordinate") == nullptr);

    auto const stencil = TransformCouplingCatalog::instance().resolveStencil("PointCoordinate", R"({"coordinate":"Y"})");
    CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::PointwiseCoupling>(stencil));

    auto const loaded = loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "y", "transform_name": "PointCoordinate", "parameters": { "coordinate": "Y" } }
        ]
    })");
    REQUIRE(loaded);
    REQUIRE(loaded->size() == 1U);

    auto const & step = loaded->getStep(0);
    auto exec_res = reg.createTypedExecutor(
            step.transform_name,
            TypeTriple{.input_type = meta->input_type, .output_type = meta->output_type, .params_type = meta->params_type},
            step.params);
    REQUIRE(exec_res.has_value());

    BatchVariant const batch_in = std::vector<Point2D<float>>{{1.0f, 10.0f}, {2.0f, 20.0f}, {3.0f, 30.0f}};
    BatchVariant batch_out;
    ComputeContext const ctx;
    REQUIRE((*exec_res)->executeBatchErased("PointCoordinate", batch_in, batch_out, ctx).has_value());
    auto const * floats = std::get_if<std::vector<float>>(&batch_out);
    REQUIRE(floats != nullptr);
    CHECK(*floats == std::vector<float>{10.0f, 20.0f, 30.0f});
}

TEST_CASE("PointCoordinate - Automatic container lifting over ragged PointData preserves multi-point frames",
          "[TransformsV2][PointCoordinate]") {
    auto const tf = makeIdentityTimeFrame(20);
    auto builder = PointData::builder();
    builder.append(TimeFrameIndex(2), Point2D<float>{10.0f, 100.0f});
    builder.append(TimeFrameIndex(2), Point2D<float>{20.0f, 200.0f});
    builder.append(TimeFrameIndex(7), Point2D<float>{30.0f, 300.0f});
    auto const pts = std::move(builder).build(tf);

    auto const pipe_x = loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "x", "transform_name": "PointCoordinate", "parameters": { "coordinate": "X" } }
        ]
    })");
    REQUIRE(pipe_x);

    auto const out_var = pipe_x->execute<PointData>(*pts);
    REQUIRE(out_var.has_value());
    auto const * ragged_ptr = std::get_if<std::shared_ptr<RaggedAnalogTimeSeries>>(&*out_var);
    REQUIRE(ragged_ptr != nullptr);
    REQUIRE(*ragged_ptr != nullptr);
    CHECK((*ragged_ptr)->getTimeFrame() == tf);
    REQUIRE((*ragged_ptr)->getTotalEntryCount() == 3U);

    std::vector<float> vals;
    std::vector<TimeFrameIndex> times;
    for (auto const elem: (*ragged_ptr)->elements()) {
        times.push_back(elem.time());
        vals.push_back(elem.value());
    }
    CHECK(times == std::vector<TimeFrameIndex>{TimeFrameIndex(2), TimeFrameIndex(2), TimeFrameIndex(7)});
    CHECK(vals == std::vector<float>{10.0f, 20.0f, 30.0f});
}

TEST_CASE("PointCoordinate - Composes with MaskCentroid, ExtractLinePoint, and PointEntity row type chains",
          "[TransformsV2][PointCoordinate]") {
    auto const tf = makeIdentityTimeFrame(10);

    // 1. MaskData -> CalculateMaskCentroid -> PointCoordinate(X)
    auto mask_builder = MaskData::builder();
    mask_builder.append(
            TimeFrameIndex(1),
            Mask2D(std::vector<Point2D<uint32_t>>{{2U, 6U}, {4U, 8U}}));
    auto const masks = std::move(mask_builder).build(tf);

    auto const mask_pipe = loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "c", "transform_name": "CalculateMaskCentroid", "parameters": {} },
            { "step_id": "x", "transform_name": "PointCoordinate", "parameters": { "coordinate": "X" } }
        ]
    })");
    REQUIRE(mask_pipe);
    auto const mask_out = mask_pipe->execute<MaskData>(*masks);
    REQUIRE(mask_out.has_value());
    auto const & mask_ragged = std::get<std::shared_ptr<RaggedAnalogTimeSeries>>(*mask_out);
    REQUIRE(mask_ragged != nullptr);
    REQUIRE(mask_ragged->getTotalEntryCount() == 1U);
    CHECK_THAT((*mask_ragged->elements().begin()).value(), Catch::Matchers::WithinAbs(3.0, 1e-5));

    // 2. LineData -> ExtractLinePoint(1.0) -> PointCoordinate(Y)
    auto line_builder = LineData::builder();
    line_builder.append(
            TimeFrameIndex(3),
            Line2D(std::vector<Point2D<float>>{{0.0f, 5.0f}, {10.0f, 25.0f}}));
    auto const lines = std::move(line_builder).build(tf);

    auto const line_pipe = loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "tip", "transform_name": "ExtractLinePoint", "parameters": { "position": 1.0 } },
            { "step_id": "y",   "transform_name": "PointCoordinate",  "parameters": { "coordinate": "Y" } }
        ]
    })");
    REQUIRE(line_pipe);
    auto const line_out = line_pipe->execute<LineData>(*lines);
    REQUIRE(line_out.has_value());
    auto const & line_ragged = std::get<std::shared_ptr<RaggedAnalogTimeSeries>>(*line_out);
    REQUIRE(line_ragged != nullptr);
    REQUIRE(line_ragged->getTotalEntryCount() == 1U);
    CHECK_THAT((*line_ragged->elements().begin()).value(), Catch::Matchers::WithinAbs(25.0, 1e-5));

    // 3. Static row-pipeline type-chain resolution on PointEntity, MaskEntity, and LineEntity rows
    auto const point_row_opt = rowInputDescriptorForContainer(typeid(PointData));
    REQUIRE(point_row_opt.has_value());
    auto const point_row = point_row_opt.value_or(RowInputDescriptor{});
    auto const single_coord_pipe = loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "x", "transform_name": "PointCoordinate", "parameters": { "coordinate": "X" } }
        ]
    })");
    REQUIRE(single_coord_pipe);
    CHECK(rowPipelineProducesColumnBlock(point_row, *single_coord_pipe));

    auto const mask_row = rowInputDescriptorForContainer(typeid(MaskData)).value_or(RowInputDescriptor{});
    CHECK(rowPipelineProducesColumnBlock(mask_row, *mask_pipe));

    auto const line_row = rowInputDescriptorForContainer(typeid(LineData)).value_or(RowInputDescriptor{});
    CHECK(rowPipelineProducesColumnBlock(line_row, *line_pipe));
}

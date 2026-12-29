/**
 * @file test_nonanalog_column_builders.test.cpp
 * @brief Tests for generic pipeline column builders with non-Analog source types.
 *
 * Phase 3, Step 3.8 — Verifies that `buildPipelineColumnProvider()` (Pattern A)
 * works correctly with MaskData, LineData, and PointData sources via element-
 * transform pipelines.
 *
 * Pattern B (interval-row via `buildIntervalPipelineProvider()`) supports
 * MaskData, LineData, and PointData once transformed to a float-valued ragged
 * series (e.g. `CalculateMaskArea`, `CalculateLineLength`, `PointCoordinate`)
 * followed by a terminal range reduction.
 *
 * @see TensorColumnBuilders.hpp for API documentation
 * @see tensor_column_refactor_proposal.md for design rationale
 */

#include "TransformsV2/core/TensorColumnBuilders.hpp"

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"

#include "TransformsV2/algorithms/LineLength/LineLength.hpp"
#include "TransformsV2/algorithms/MaskArea/MaskArea.hpp"
#include "TransformsV2/algorithms/PointCoordinate/PointCoordinate.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include "Observer/Observer_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

using namespace Neuralyzer::TensorBuilders;
using Catch::Matchers::WithinAbs;
using Neuralyzer::Transforms::V2::TransformPipeline;
using Neuralyzer::Transforms::V2::Examples::LineLengthParams;
using Neuralyzer::Transforms::V2::Examples::MaskAreaParams;

// =============================================================================
// Test Helpers
// =============================================================================

namespace {

/**
 * @brief Create a MaskData with masks at given timestamps.
 *        Each mask is a square of side `size` starting at (0,0).
 *        Area = size * size pixels.
 */
std::shared_ptr<MaskData> createSquareMasks(
        std::vector<std::pair<int64_t, uint32_t>> const & time_size_pairs) {
    auto builder = MaskData::builder();
    for (auto const & [t, side]: time_size_pairs) {
        std::vector<Point2D<uint32_t>> pixels;
        for (uint32_t y = 0; y < side; ++y) {
            for (uint32_t x = 0; x < side; ++x) {
                pixels.push_back(Point2D<uint32_t>{x, y});
            }
        }
        builder.append(TimeFrameIndex(t), Mask2D(pixels));
    }
    return std::move(builder).build();
}

/**
 * @brief Create a LineData with horizontal lines at given timestamps.
 *        Each line goes from (0,0) to (length,0), so arc length = length.
 */
std::shared_ptr<LineData> createHorizontalLines(
        std::vector<std::pair<int64_t, float>> const & time_length_pairs) {
    auto builder = LineData::builder();
    for (auto const & [t, length]: time_length_pairs) {
        Line2D line({Point2D<float>(0.0f, 0.0f), Point2D<float>(length, 0.0f)});
        builder.append(TimeFrameIndex(t), line);
    }
    return std::move(builder).build();
}

/**
 * @brief Create a PointData with points at given timestamps.
 */
std::shared_ptr<PointData> createPoints(
        std::vector<std::pair<int64_t, Point2D<float>>> const & time_point_pairs) {
    auto builder = PointData::builder();
    for (auto const & [t, pt]: time_point_pairs) {
        builder.append(TimeFrameIndex(t), pt);
    }
    return std::move(builder).build();
}

/**
 * @brief Create a DigitalIntervalSeries from (start, end) pairs
 */
std::shared_ptr<DigitalIntervalSeries> createIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    for (auto const & [s, e]: intervals) {
        vec.push_back(TimeFrameInterval(TimeFrameIndex(s), TimeFrameIndex(e)));
    }
    return std::make_shared<DigitalIntervalSeries>(vec);
}

/**
 * @brief Create row timestamps vector from ints
 */
std::vector<TimeFrameIndex> makeRowTimes(std::vector<int64_t> const & ts) {
    std::vector<TimeFrameIndex> result;
    result.reserve(ts.size());
    for (auto t: ts) {
        result.push_back(TimeFrameIndex(t));
    }
    return result;
}

void populateDefaultTimeFrame(DataManager & dm, int num_frames = 20) {
    std::vector<int> times(static_cast<std::size_t>(num_frames));
    std::ranges::iota(times, 0);
    dm.setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), /*overwrite=*/true);
}

}// anonymous namespace

// =============================================================================
// MaskData — Pattern A (timestamp-row, CalculateMaskArea pipeline)
// =============================================================================

TEST_CASE("MaskData - timestamp-row via CalculateMaskArea pipeline",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    // Masks at t=0 (2x2=4px), t=5 (3x3=9px), t=10 (5x5=25px)
    auto masks = createSquareMasks({{0, 2}, {5, 3}, {10, 5}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto row_times = makeRowTimes({0, 5, 10});

    TransformPipeline pipeline;
    pipeline.addStep("CalculateMaskArea", MaskAreaParams{});

    auto provider = buildPipelineColumnProvider(dm, "masks", row_times, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(4.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(9.0f, 0.01));
    CHECK_THAT(values[2], WithinAbs(25.0f, 0.01));
}

TEST_CASE("MaskData - timestamp-row with missing timestamps returns NaN",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto masks = createSquareMasks({{0, 2}, {5, 3}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    // Request timestamp beyond source range
    auto row_times = makeRowTimes({0, 5, 999});

    TransformPipeline pipeline;
    pipeline.addStep("CalculateMaskArea", MaskAreaParams{});

    auto provider = buildPipelineColumnProvider(dm, "masks", row_times, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(4.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(9.0f, 0.01));
    CHECK(std::isnan(values[2]));
}

TEST_CASE("MaskData - empty pipeline rejected (non-float source)",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    auto masks = createSquareMasks({{0, 2}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto row_times = makeRowTimes({0});

    // Empty pipeline on MaskData → pipelineProducesFloat returns false
    CHECK_FALSE(
            buildPipelineColumnProvider(dm, "masks", row_times, TransformPipeline{}).has_value());
}

// =============================================================================
// MaskData — Pattern B (interval-row, CalculateMaskArea + MeanValue)
// =============================================================================

TEST_CASE("MaskData - interval-row gathers and reduces mask areas",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    // Squares of sides 1, 2, 3 at timestamps 0, 1, 2 -> areas 1, 4, 9 (mean over [0, 2] = 14/3)
    auto masks = createSquareMasks({{0, 1}, {1, 2}, {2, 3}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 2}});
    intervals->setTimeFrame(dm.getTime(TimeKey("time")));

    TransformPipeline pipeline;
    pipeline.addStep("CalculateMaskArea", MaskAreaParams{});
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "masks", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();
    REQUIRE(values.size() == 1U);
    CHECK_THAT(values[0], WithinAbs(14.0f / 3.0f, 0.01));
}

// =============================================================================
// LineData — Pattern A (timestamp-row, CalculateLineLength pipeline)
// =============================================================================

TEST_CASE("LineData - timestamp-row via CalculateLineLength pipeline",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    // Horizontal lines: t=0 (len=10), t=5 (len=20), t=10 (len=50)
    auto lines = createHorizontalLines({{0, 10.0f}, {5, 20.0f}, {10, 50.0f}});
    dm.setData<LineData>("lines", lines, TimeKey("time"));

    auto row_times = makeRowTimes({0, 5, 10});

    TransformPipeline pipeline;
    pipeline.addStep("CalculateLineLength", LineLengthParams{});

    auto provider = buildPipelineColumnProvider(dm, "lines", row_times, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(10.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(20.0f, 0.01));
    CHECK_THAT(values[2], WithinAbs(50.0f, 0.01));
}

TEST_CASE("LineData - timestamp-row with missing timestamps returns NaN",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto lines = createHorizontalLines({{0, 10.0f}, {5, 20.0f}});
    dm.setData<LineData>("lines", lines, TimeKey("time"));

    auto row_times = makeRowTimes({0, 5, 999});

    TransformPipeline pipeline;
    pipeline.addStep("CalculateLineLength", LineLengthParams{});

    auto provider = buildPipelineColumnProvider(dm, "lines", row_times, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(10.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(20.0f, 0.01));
    CHECK(std::isnan(values[2]));
}

TEST_CASE("LineData - empty pipeline rejected (non-float source)",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    auto lines = createHorizontalLines({{0, 10.0f}});
    dm.setData<LineData>("lines", lines, TimeKey("time"));

    auto row_times = makeRowTimes({0});

    CHECK_FALSE(
            buildPipelineColumnProvider(dm, "lines", row_times, TransformPipeline{}).has_value());
}

// =============================================================================
// LineData — Pattern B (interval-row, CalculateLineLength + MeanValue)
// =============================================================================

TEST_CASE("LineData - interval-row gathers and reduces line lengths",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto lines = createHorizontalLines(
            {{0, 10.0f}, {1, 20.0f}, {2, 30.0f}});
    dm.setData<LineData>("lines", lines, TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 2}});
    intervals->setTimeFrame(dm.getTime(TimeKey("time")));

    TransformPipeline pipeline;
    pipeline.addStep("CalculateLineLength", LineLengthParams{});
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "lines", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();
    REQUIRE(values.size() == 1U);
    CHECK_THAT(values[0], WithinAbs(20.0f, 0.01));
}

// =============================================================================
// PointData — Validation Tests (no Point2D<float> → float transform exists)
// =============================================================================

TEST_CASE("PointData - empty pipeline rejected (non-float element type)",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    auto points = createPoints({{0, Point2D<float>(1.0f, 2.0f)}});
    dm.setData<PointData>("points", points, TimeKey("time"));

    auto row_times = makeRowTimes({0});

    // Empty pipeline on PointData → pipelineProducesFloat returns false
    CHECK_FALSE(
            buildPipelineColumnProvider(dm, "points", row_times, TransformPipeline{}).has_value());
}

TEST_CASE("PointData - interval-row rejects direct MeanValue without coordinate transform, succeeds with PointCoordinate",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto points = createPoints({{0, Point2D<float>(10.0f, 2.0f)}, {1, Point2D<float>(30.0f, 4.0f)}});
    dm.setData<PointData>("points", points, TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 1}});
    intervals->setTimeFrame(dm.getTime(TimeKey("time")));

    // Direct MeanValue on PointData without a coordinate projection is rejected
    TransformPipeline bad_pipeline;
    bad_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto const bad_provider =
            buildIntervalPipelineProvider(dm, "points", intervals, std::move(bad_pipeline));
    CHECK_FALSE(bad_provider.has_value());

    // PointCoordinate(X) -> MeanValue succeeds across gathered PointData view
    TransformPipeline good_pipeline;
    good_pipeline.addStep("PointCoordinate", Neuralyzer::Transforms::V2::Examples::PointCoordinateParams{});
    good_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto provider = buildIntervalPipelineProvider(dm, "points", intervals, std::move(good_pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();
    REQUIRE(values.size() == 1U);
    CHECK_THAT(values[0], WithinAbs(20.0f, 0.01));
}

// =============================================================================
// Integration — cross-type lazy tensor assembly
// =============================================================================

TEST_CASE("Integration - lazy tensor with MaskData and LineData columns",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);

    // Mask data: areas 4, 9, 16 at timestamps 0, 1, 2
    auto masks = createSquareMasks({{0, 2}, {1, 3}, {2, 4}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    // Line data: lengths 10, 20, 30 at timestamps 0, 1, 2
    auto lines = createHorizontalLines({{0, 10.0f}, {1, 20.0f}, {2, 30.0f}});
    dm.setData<LineData>("lines", lines, TimeKey("time"));

    auto row_times = makeRowTimes({0, 1, 2});

    // Column 0: mask area
    TransformPipeline pipe_mask;
    pipe_mask.addStep("CalculateMaskArea", MaskAreaParams{});
    auto col0 = buildPipelineColumnProvider(dm, "masks", row_times, std::move(pipe_mask));
    REQUIRE(col0.has_value());

    // Column 1: line length
    TransformPipeline pipe_line;
    pipe_line.addStep("CalculateLineLength", LineLengthParams{});
    auto col1 = buildPipelineColumnProvider(dm, "lines", row_times, std::move(pipe_line));
    REQUIRE(col1.has_value());

    // Assemble lazy tensor
    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{"mask_area", std::move(*col0), {}});
    columns.push_back(ColumnSource{"line_length", std::move(*col1), {}});

    auto tensor = TensorData::createFromLazyColumns(
            row_times.size(), std::move(columns), RowDescriptor::ordinal(row_times.size()));

    // Read column 0 (mask area)
    auto mask_col = tensor.getColumn(0);
    REQUIRE(mask_col.size() == 3);
    CHECK_THAT(mask_col[0], WithinAbs(4.0f, 0.01));
    CHECK_THAT(mask_col[1], WithinAbs(9.0f, 0.01));
    CHECK_THAT(mask_col[2], WithinAbs(16.0f, 0.01));

    // Read column 1 (line length)
    auto line_col = tensor.getColumn(1);
    REQUIRE(line_col.size() == 3);
    CHECK_THAT(line_col[0], WithinAbs(10.0f, 0.01));
    CHECK_THAT(line_col[1], WithinAbs(20.0f, 0.01));
    CHECK_THAT(line_col[2], WithinAbs(30.0f, 0.01));
}

// No interval-row integration test — gather not yet supported for MaskData/LineData.
// The timestamp-row integration test above demonstrates cross-type assembly.

// =============================================================================
// buildProviderFromRecipe — MaskData via JSON pipeline
// =============================================================================

TEST_CASE("MaskData - buildProviderFromRecipe with pipeline JSON",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto masks = createSquareMasks({{0, 2}, {5, 3}, {10, 5}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto row_times = makeRowTimes({0, 5, 10});

    ColumnRecipe recipe;
    recipe.column_name = "mask_area";
    recipe.source_key = "masks";
    recipe.pipeline_json = R"({
        "steps": [
            {
                "step_id": "area",
                "transform_name": "CalculateMaskArea",
                "parameters": {}
            }
        ]
    })";

    auto provider = buildProviderFromRecipe(dm, recipe, row_times, nullptr);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(4.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(9.0f, 0.01));
    CHECK_THAT(values[2], WithinAbs(25.0f, 0.01));
}

TEST_CASE("LineData - buildProviderFromRecipe with pipeline JSON",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto lines = createHorizontalLines({{0, 10.0f}, {5, 20.0f}, {10, 50.0f}});
    dm.setData<LineData>("lines", lines, TimeKey("time"));

    auto row_times = makeRowTimes({0, 5, 10});

    ColumnRecipe recipe;
    recipe.column_name = "line_length";
    recipe.source_key = "lines";
    recipe.pipeline_json = R"({
        "steps": [
            {
                "step_id": "length",
                "transform_name": "CalculateLineLength",
                "parameters": {}
            }
        ]
    })";

    auto provider = buildProviderFromRecipe(dm, recipe, row_times, nullptr);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(10.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(20.0f, 0.01));
    CHECK_THAT(values[2], WithinAbs(50.0f, 0.01));
}

TEST_CASE("MaskData - interval recipe via JSON gathers and reduces mask areas",
          "[TensorColumnBuilders][NonAnalog]") {
    DataManager dm;
    populateDefaultTimeFrame(dm);
    auto masks = createSquareMasks({{0, 1}, {1, 2}, {2, 3}});
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 2}});
    intervals->setTimeFrame(dm.getTime(TimeKey("time")));

    ColumnRecipe recipe;
    recipe.column_name = "mean_mask_area";
    recipe.source_key = "masks";
    recipe.pipeline_json = R"({
        "steps": [
            {
                "step_id": "area",
                "transform_name": "CalculateMaskArea",
                "parameters": {}
            }
        ],
        "range_reduction": {
            "reduction_name": "MeanValue"
        }
    })";

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();
    REQUIRE(values.size() == 1U);
    CHECK_THAT(values[0], WithinAbs(14.0f / 3.0f, 0.01));
}

TEST_CASE("RaggedAnalogTimeSeries - interval-row gatherAndExecutePipeline with MeanValue reduction",
          "[TensorColumnBuilders][NonAnalog][RaggedAnalogTimeSeries]") {
    DataManager dm;
    std::vector<int> times(100);
    std::ranges::iota(times, 0);
    auto tf = std::make_shared<TimeFrame>(times);
    dm.setTime(TimeKey("cam"), tf);

    auto ragged_builder = RaggedAnalogTimeSeries::builder();
    ragged_builder.appendBatch(TimeFrameIndex{0}, std::vector<float>{2.0f, 4.0f});
    ragged_builder.appendBatch(TimeFrameIndex{1}, std::vector<float>{6.0f});
    ragged_builder.appendBatch(TimeFrameIndex{10}, std::vector<float>{10.0f, 20.0f});
    auto ragged = std::move(ragged_builder).build(tf);
    dm.setData<RaggedAnalogTimeSeries>("areas", ragged, TimeKey("cam"));

    auto intervals = createIntervalSeries({{0, 2}, {10, 12}, {50, 60}});
    intervals->setTimeFrame(tf);

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "areas", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 3U);
    CHECK_THAT(values[0], WithinAbs(4.0f, 0.01));
    CHECK_THAT(values[1], WithinAbs(15.0f, 0.01));
    CHECK(std::isnan(values[2]));
}

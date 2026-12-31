/**
 * @file test_gather_pipeline_executor.test.cpp
 * @brief Unit and integration tests for `GatherPipelineExecutor` across all 7 viewable containers,
 *        multi-step element/pre-reduction pipelines, `PipelineValueStore` row stores, cross-`TimeFrame`
 *        alignment, and row-order-preserving `ClockTicksInterval` window gathers.
 */

#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"

#include "../fixtures/GatherAlignmentFixtures.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/algorithms/LineLength/LineLength.hpp"
#include "TransformsV2/algorithms/MaskArea/MaskArea.hpp"
#include "TransformsV2/algorithms/PointCoordinate/PointCoordinate.hpp"
#include "TransformsV2/algorithms/ZScoreNormalization/ZScoreNormalizationV2.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <any>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
using Neuralyzer::Gather::executeContainerPipelineToScalar;
using Neuralyzer::Gather::extractSingleFloat;
using Neuralyzer::Gather::gatherAndExecutePipeline;
using Neuralyzer::Gather::gatherAndExecutePipelineOnClockWindows;
using Neuralyzer::Gather::isFloatCompatibleReductionOutput;
using Neuralyzer::Gather::reductionElementTypeForContainer;
using Neuralyzer::Gather::supportsIntervalGather;
using Neuralyzer::Transforms::V2::PipelineValueStore;
using Neuralyzer::Transforms::V2::TransformPipeline;
using Neuralyzer::Transforms::V2::ZScoreNormalizationParamsV2;
using Neuralyzer::Transforms::V2::Examples::LineLengthParams;
using Neuralyzer::Transforms::V2::Examples::MaskAreaParams;
using Neuralyzer::Transforms::V2::Examples::PointCoordinateParams;

namespace {

using Neuralyzer::Test::GatherFixtures::createIdentityTimeFrameForMax;

std::shared_ptr<AnalogTimeSeries> createLinearAnalog(std::size_t const num_samples) {
    std::vector<float> data;
    std::vector<TimeFrameIndex> times;
    data.reserve(num_samples);
    times.reserve(num_samples);
    for (std::size_t i = 0U; i < num_samples; ++i) {
        data.push_back(static_cast<float>(i));
        times.emplace_back(static_cast<int64_t>(i));
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(data), std::move(times));
    series->setTimeFrame(createIdentityTimeFrameForMax(static_cast<int64_t>(num_samples)));
    return series;
}

std::shared_ptr<AnalogTimeSeries> createAnalogWithValues(std::vector<float> const & values) {
    std::vector<TimeFrameIndex> times;
    times.reserve(values.size());
    for (std::size_t i = 0U; i < values.size(); ++i) {
        times.emplace_back(static_cast<int64_t>(i));
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::vector<float>(values), std::move(times));
    series->setTimeFrame(createIdentityTimeFrameForMax(static_cast<int64_t>(values.size())));
    return series;
}

std::shared_ptr<DigitalIntervalSeries> createIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    int64_t max_time = 0;
    for (auto const & [s, e]: intervals) {
        vec.emplace_back(TimeFrameIndex(s), TimeFrameIndex(e));
        max_time = std::max({max_time, s, e});
    }
    auto series = std::make_shared<DigitalIntervalSeries>(vec);
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

std::shared_ptr<DigitalIntervalSeries> createOverlappingIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    int64_t max_time = 0;
    for (auto const & [s, e]: intervals) {
        vec.emplace_back(TimeFrameIndex(s), TimeFrameIndex(e));
        max_time = std::max({max_time, s, e});
    }
    return DigitalIntervalSeries::createOverlapping(
            std::move(vec), createIdentityTimeFrameForMax(max_time));
}

std::shared_ptr<DigitalEventSeries> createEventSeries(std::vector<int64_t> const & times) {
    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(times.size());
    int64_t max_time = 0;
    for (auto const t: times) {
        event_times.emplace_back(t);
        max_time = std::max(max_time, t);
    }
    auto series = std::make_shared<DigitalEventSeries>(std::move(event_times));
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

std::shared_ptr<MaskData> createSquareMasks(
        std::vector<std::pair<int64_t, uint32_t>> const & time_size_pairs,
        std::shared_ptr<TimeFrame> const & tf) {
    auto builder = MaskData::builder();
    for (auto const & [t, side]: time_size_pairs) {
        std::vector<Point2D<uint32_t>> pixels;
        pixels.reserve(static_cast<std::size_t>(side) * side);
        for (uint32_t y = 0U; y < side; ++y) {
            for (uint32_t x = 0U; x < side; ++x) {
                pixels.emplace_back(x, y);
            }
        }
        builder.append(TimeFrameIndex(t), Mask2D(pixels));
    }
    auto out = std::move(builder).build();
    out->setTimeFrame(tf);
    return out;
}

std::shared_ptr<LineData> createHorizontalLines(
        std::vector<std::pair<int64_t, float>> const & time_length_pairs,
        std::shared_ptr<TimeFrame> const & tf) {
    auto builder = LineData::builder();
    for (auto const & [t, length]: time_length_pairs) {
        Line2D const line({Point2D<float>(0.0f, 0.0f), Point2D<float>(length, 0.0f)});
        builder.append(TimeFrameIndex(t), line);
    }
    auto out = std::move(builder).build();
    out->setTimeFrame(tf);
    return out;
}

std::shared_ptr<PointData> createPoints(
        std::vector<std::pair<int64_t, Point2D<float>>> const & time_point_pairs,
        std::shared_ptr<TimeFrame> const & tf) {
    auto builder = PointData::builder();
    for (auto const & [t, pt]: time_point_pairs) {
        builder.append(TimeFrameIndex(t), pt);
    }
    auto out = std::move(builder).build();
    out->setTimeFrame(tf);
    return out;
}

}// namespace

TEST_CASE("GatherPipelineExecutor type queries and single-container scalar evaluation",
          "[GatherPipelineExecutor]") {
    CHECK(supportsIntervalGather(typeid(AnalogTimeSeries)));
    CHECK(supportsIntervalGather(typeid(RaggedAnalogTimeSeries)));
    CHECK(supportsIntervalGather(typeid(DigitalEventSeries)));
    CHECK(supportsIntervalGather(typeid(DigitalIntervalSeries)));
    CHECK(supportsIntervalGather(typeid(PointData)));
    CHECK(supportsIntervalGather(typeid(LineData)));
    CHECK(supportsIntervalGather(typeid(MaskData)));
    CHECK_FALSE(supportsIntervalGather(typeid(MediaData)));

    CHECK(reductionElementTypeForContainer(typeid(AnalogTimeSeries)).has_value());
    CHECK(reductionElementTypeForContainer(typeid(DigitalEventSeries)).has_value());
    CHECK_FALSE(reductionElementTypeForContainer(typeid(PointData)).has_value());
    CHECK_FALSE(reductionElementTypeForContainer(typeid(MaskData)).has_value());

    CHECK(isFloatCompatibleReductionOutput(typeid(float)));
    CHECK(isFloatCompatibleReductionOutput(typeid(int)));
    CHECK_FALSE(isFloatCompatibleReductionOutput(typeid(std::string)));

    auto const analog = createAnalogWithValues({10.0f, 20.0f, 30.0f});
    auto const single = extractSingleFloat(DataTypeVariant{analog});
    REQUIRE(single.has_value());
    CHECK(*single == 10.0f);

    TransformPipeline mean_pipe;
    mean_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const mean_val = executeContainerPipelineToScalar(DataTypeVariant{analog}, mean_pipe);
    REQUIRE(mean_val.has_value());
    CHECK_THAT(*mean_val, WithinAbs(20.0, 1e-5));
}

TEST_CASE("gatherAndExecutePipeline evaluates AnalogTimeSeries and DigitalEventSeries reductions",
          "[GatherPipelineExecutor]") {
    auto const analog = createLinearAnalog(100U);
    auto const intervals = createIntervalSeries({{10, 20}, {50, 60}});

    TransformPipeline mean_pipe;
    mean_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const means = gatherAndExecutePipeline(DataTypeVariant{analog}, intervals, mean_pipe);
    REQUIRE(means.has_value());
    REQUIRE(means->size() == 2U);
    CHECK_THAT((*means)[0], WithinAbs(15.0, 0.01));
    CHECK_THAT((*means)[1], WithinAbs(55.0, 0.01));

    TransformPipeline sum_pipe;
    sum_pipe.setRangeReductionErased("SumValue", std::any{});
    auto const sums = gatherAndExecutePipeline(
            DataTypeVariant{analog}, createIntervalSeries({{0, 4}}), sum_pipe);
    REQUIRE(sums.has_value());
    REQUIRE(sums->size() == 1U);
    CHECK_THAT((*sums)[0], WithinAbs(10.0, 0.01));

    TransformPipeline max_pipe;
    max_pipe.setRangeReductionErased("MaxValue", std::any{});
    auto const maxes = gatherAndExecutePipeline(
            DataTypeVariant{analog}, createIntervalSeries({{10, 20}, {90, 99}}), max_pipe);
    REQUIRE(maxes.has_value());
    REQUIRE(maxes->size() == 2U);
    CHECK_THAT((*maxes)[0], WithinAbs(20.0, 0.01));
    CHECK_THAT((*maxes)[1], WithinAbs(99.0, 0.01));

    auto const events = createEventSeries({5, 15, 25, 35, 45, 55});
    TransformPipeline count_pipe;
    count_pipe.setRangeReductionErased("EventCount", std::any{});
    auto const counts = gatherAndExecutePipeline(
            DataTypeVariant{events}, createIntervalSeries({{0, 20}, {30, 50}, {70, 90}}), count_pipe);
    REQUIRE(counts.has_value());
    REQUIRE(counts->size() == 3U);
    CHECK_THAT((*counts)[0], WithinAbs(2.0, 0.01));
    CHECK_THAT((*counts)[1], WithinAbs(2.0, 0.01));
    CHECK_THAT((*counts)[2], WithinAbs(0.0, 0.01));
}

TEST_CASE("gatherAndExecutePipeline supports container steps and per-row PipelineValueStore bindings",
          "[GatherPipelineExecutor]") {
    auto const events = createEventSeries({95, 105, 112, 190, 205, 220});
    auto const intervals = createIntervalSeries({{90, 120}, {180, 230}});

    auto const bound_pipeline = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(R"({
        "steps": [
            {
                "step_id": "normalize",
                "transform_name": "NormalizeDigitalEventSeriesRelative",
                "parameters": {"alignment_time": 0},
                "param_bindings": {"alignment_time": "row_alignment_time"}
            }
        ],
        "range_reduction": {
            "reduction_name": "EventCountInWindow",
            "parameters": {"window_start": 0.0, "window_end": 15.0}
        }
    })");
    REQUIRE(bound_pipeline);

    std::vector<PipelineValueStore> row_stores(2U);
    row_stores[0].set("row_alignment_time", ClockTicks{100});
    row_stores[1].set("row_alignment_time", ClockTicks{200});

    auto const values =
            gatherAndExecutePipeline(DataTypeVariant{events}, intervals, *bound_pipeline, row_stores);
    REQUIRE(values.has_value());
    REQUIRE(values->size() == 2U);
    CHECK_THAT((*values)[0], WithinAbs(2.0, 0.01));
    CHECK_THAT((*values)[1], WithinAbs(1.0, 0.01));

    std::vector<PipelineValueStore> const bad_stores(1U);
    CHECK_FALSE(
            gatherAndExecutePipeline(DataTypeVariant{events}, intervals, *bound_pipeline, bad_stores)
                    .has_value());
}

TEST_CASE("gatherAndExecutePipeline supports MaskData, LineData, PointData, and RaggedAnalogTimeSeries",
          "[GatherPipelineExecutor][NonAnalog]") {
    auto const tf = createIdentityTimeFrameForMax(100);
    auto const single_interval = createIntervalSeries({{0, 2}});
    single_interval->setTimeFrame(tf);

    // 1. MaskData: areas 1, 4, 9 -> mean = 14 / 3
    auto const masks = createSquareMasks({{0, 1}, {1, 2}, {2, 3}}, tf);
    TransformPipeline mask_pipe;
    mask_pipe.addStep("CalculateMaskArea", MaskAreaParams{});
    mask_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const mask_vals =
            gatherAndExecutePipeline(DataTypeVariant{masks}, single_interval, mask_pipe);
    REQUIRE(mask_vals.has_value());
    REQUIRE(mask_vals->size() == 1U);
    CHECK_THAT((*mask_vals)[0], WithinAbs(14.0 / 3.0, 0.01));

    // 2. LineData: lengths 10, 20, 30 -> mean = 20
    auto const lines = createHorizontalLines({{0, 10.0f}, {1, 20.0f}, {2, 30.0f}}, tf);
    TransformPipeline line_pipe;
    line_pipe.addStep("CalculateLineLength", LineLengthParams{});
    line_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const line_vals =
            gatherAndExecutePipeline(DataTypeVariant{lines}, single_interval, line_pipe);
    REQUIRE(line_vals.has_value());
    REQUIRE(line_vals->size() == 1U);
    CHECK_THAT((*line_vals)[0], WithinAbs(20.0, 0.01));

    // 3. PointData: direct MeanValue rejected; PointCoordinate(X) -> MeanValue succeeds
    auto const points = createPoints(
            {{0, Point2D<float>(10.0f, 2.0f)}, {1, Point2D<float>(30.0f, 4.0f)}}, tf);
    auto const pt_interval = createIntervalSeries({{0, 1}});
    pt_interval->setTimeFrame(tf);

    TransformPipeline bad_pt_pipe;
    bad_pt_pipe.setRangeReductionErased("MeanValue", std::any{});
    CHECK_FALSE(
            gatherAndExecutePipeline(DataTypeVariant{points}, pt_interval, bad_pt_pipe).has_value());

    TransformPipeline good_pt_pipe;
    good_pt_pipe.addStep("PointCoordinate", PointCoordinateParams{});
    good_pt_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const pt_vals =
            gatherAndExecutePipeline(DataTypeVariant{points}, pt_interval, good_pt_pipe);
    REQUIRE(pt_vals.has_value());
    REQUIRE(pt_vals->size() == 1U);
    CHECK_THAT((*pt_vals)[0], WithinAbs(20.0, 0.01));

    // 4. RaggedAnalogTimeSeries: multi-value per frame + empty window -> NaN
    auto ragged_builder = RaggedAnalogTimeSeries::builder();
    ragged_builder.appendBatch(TimeFrameIndex{0}, std::vector<float>{2.0f, 4.0f});
    ragged_builder.appendBatch(TimeFrameIndex{1}, std::vector<float>{6.0f});
    ragged_builder.appendBatch(TimeFrameIndex{10}, std::vector<float>{10.0f, 20.0f});
    auto const ragged = std::move(ragged_builder).build(tf);

    auto const ragged_intervals = createIntervalSeries({{0, 2}, {10, 12}, {50, 60}});
    ragged_intervals->setTimeFrame(tf);
    TransformPipeline ragged_pipe;
    ragged_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const ragged_vals =
            gatherAndExecutePipeline(DataTypeVariant{ragged}, ragged_intervals, ragged_pipe);
    REQUIRE(ragged_vals.has_value());
    REQUIRE(ragged_vals->size() == 3U);
    CHECK_THAT((*ragged_vals)[0], WithinAbs(4.0, 0.01));
    CHECK_THAT((*ragged_vals)[1], WithinAbs(15.0, 0.01));
    CHECK(std::isnan((*ragged_vals)[2]));
}

TEST_CASE("gatherAndExecutePipeline handles multi-step element transforms, pre-reductions, and edge intervals",
          "[GatherPipelineExecutor][MultiStep]") {
    auto const analog = createAnalogWithValues(
            {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 100.0f, 200.0f, 300.0f, 400.0f, 500.0f});
    auto const intervals = createOverlappingIntervalSeries({{0, 4}, {5, 9}});

    // Per-interval pre-reduction binding into ZScoreNormalizeV2 -> MaxValue
    TransformPipeline pre_red_pipe;
    pre_red_pipe.addPreReduction("MeanValueRaw", "computed_mean");
    pre_red_pipe.addStepWithBindings(
            "ZScoreNormalizeV2",
            ZScoreNormalizationParamsV2{.std_dev = 1.0f},
            {{"mean", "computed_mean"}});
    pre_red_pipe.setRangeReductionErased("MaxValue", std::any{});

    auto const per_ival = gatherAndExecutePipeline(DataTypeVariant{analog}, intervals, pre_red_pipe);
    REQUIRE(per_ival.has_value());
    REQUIRE(per_ival->size() == 2U);
    CHECK_THAT((*per_ival)[0], WithinAbs(2.0, 1e-5));
    CHECK_THAT((*per_ival)[1], WithinAbs(200.0, 1e-3));

    // Empty interval series -> empty output vector
    auto const empty_ivals = createIntervalSeries({});
    auto const empty_res =
            gatherAndExecutePipeline(DataTypeVariant{analog}, empty_ivals, pre_red_pipe);
    REQUIRE(empty_res.has_value());
    CHECK(empty_res->empty());

    // Single-tick [0, 0] interval
    auto const single_src = createAnalogWithValues({42.0f, 0.0f, 0.0f});
    TransformPipeline fixed_z_pipe;
    fixed_z_pipe.addStep(
            "ZScoreNormalizeV2", ZScoreNormalizationParamsV2{.mean = 42.0f, .std_dev = 1.0f});
    fixed_z_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const single_res = gatherAndExecutePipeline(
            DataTypeVariant{single_src}, createIntervalSeries({{0, 0}}), fixed_z_pipe);
    REQUIRE(single_res.has_value());
    REQUIRE(single_res->size() == 1U);
    CHECK_THAT((*single_res)[0], WithinAbs(0.0, 1e-5));
}

TEST_CASE("gatherAndExecutePipeline and gatherAndExecutePipelineOnClockWindows align heterogeneous clocks and preserve row order",
          "[GatherPipelineExecutor][cross_timeframe]") {
    std::vector<int> interval_times(20);
    for (int i = 0; i < 20; ++i) {
        interval_times[static_cast<std::size_t>(i)] = i * 100;
    }
    auto const interval_tf = std::make_shared<TimeFrame>(interval_times);

    std::vector<int> source_times(200);
    for (int i = 0; i < 200; ++i) {
        source_times[static_cast<std::size_t>(i)] = i * 10;
    }
    auto const source_tf = std::make_shared<TimeFrame>(source_times);

    auto ats = createLinearAnalog(200U);
    ats->setTimeFrame(source_tf);

    auto des = createEventSeries({5, 15, 25, 105, 115});
    des->setTimeFrame(source_tf);

    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);

    TransformPipeline mean_pipe;
    mean_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const analog_means = gatherAndExecutePipeline(DataTypeVariant{ats}, intervals, mean_pipe);
    REQUIRE(analog_means.has_value());
    REQUIRE(analog_means->size() == 2U);
    CHECK_THAT((*analog_means)[0], WithinAbs(20.0, 1.0));
    CHECK_THAT((*analog_means)[1], WithinAbs(120.0, 1.0));

    TransformPipeline count_pipe;
    count_pipe.setRangeReductionErased("EventCount", std::any{});
    auto const event_counts = gatherAndExecutePipeline(DataTypeVariant{des}, intervals, count_pipe);
    REQUIRE(event_counts.has_value());
    REQUIRE(event_counts->size() == 2U);
    CHECK_THAT((*event_counts)[0], WithinAbs(3.0, 0.01));
    CHECK_THAT((*event_counts)[1], WithinAbs(2.0, 0.01));

    // Out-of-order ClockTicksInterval windows preserve caller row order and half_open boundary semantics
    std::vector<ClockTicksInterval> const windows{
            ClockTicksInterval{ClockTicks{1000}, ClockTicks{1150}},
            ClockTicksInterval{ClockTicks{50}, ClockTicks{250}}};
    auto const closed_counts =
            gatherAndExecutePipelineOnClockWindows(DataTypeVariant{des}, windows, count_pipe, /*half_open=*/false);
    REQUIRE(closed_counts.has_value());
    CHECK(*closed_counts == std::vector<float>{2.0f, 3.0f});

    auto const half_open_counts =
            gatherAndExecutePipelineOnClockWindows(DataTypeVariant{des}, windows, count_pipe, /*half_open=*/true);
    REQUIRE(half_open_counts.has_value());
    // Event at tick 1150 (index 115) and tick 250 (index 25) excluded under half_open [start, end)
    CHECK(*half_open_counts == std::vector<float>{1.0f, 2.0f});
}

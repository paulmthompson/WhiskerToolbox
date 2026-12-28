/**
 * @file TensorColumnBuilders.test.cpp
 * @brief Tests for TensorColumnBuilders — generic pipeline column providers.
 *
 * Tests verify that builder-produced ColumnProviderFn closures generate correct
 * output for:
 *   - Pattern A: Generic pipeline passthrough (timestamp-row)
 *   - Pattern B: Generic interval gather + pipeline (interval-row)
 *   - Interval property extraction (Start, End, Duration)
 *   - ColumnRecipe → ColumnProviderFn dispatching
 *   - Invalidation wiring (DataManager observers → column invalidation)
 *
 * @see TensorColumnBuilders.hpp for API documentation
 */

#include "TransformsV2/core/TensorColumnBuilders.hpp"

#include "../fixtures/GatherAlignmentFixtures.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"

#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/gatherResult/RowGatherGeometry.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <any>
#include <cmath>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

using namespace Neuralyzer::TensorBuilders;
using Catch::Matchers::WithinAbs;
using Neuralyzer::Transforms::V2::TransformPipeline;

// =============================================================================
// Test Helpers
// =============================================================================

namespace {

using Neuralyzer::Test::GatherFixtures::createIdentityTimeFrameForMax;

constexpr char const * kMeanValuePipelineJson =
        R"({"steps": [], "range_reduction": {"reduction_name": "MeanValue"}})";
constexpr char const * kIdentityRowPipelineJson = R"({"steps": []})";
constexpr char const * kNonIdentityRowPipelineJson =
        R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent"}]})";
constexpr char const * kStartWindowRowPipelineJson =
        R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}, {"step_id": "start_window", "transform_name": "EventToInterval", "parameters": {"pre_expansion": 2, "post_expansion": 3}}]})";
constexpr char const * kOverlappingWindowRowPipelineJson =
        R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}, {"step_id": "start_window", "transform_name": "EventToInterval", "parameters": {"pre_expansion": 5, "post_expansion": 5}}]})";
constexpr char const * kPrunedWindowRowPipelineJson =
        R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}, {"step_id": "start_window", "transform_name": "EventToInterval", "parameters": {"pre_expansion": 5, "post_expansion": 5}}, {"step_id": "prune", "transform_name": "PruneOverlappingIntervals"}]})";

/**
 * @brief Replace DataManager's default clock with a non-empty identity TimeFrame.
 * @pre max_time must cover all source and row indices inserted under TimeKey("time").
 * @post Data registered with TimeKey("time") receives a usable TimeFrame.
 */
void setDefaultIdentityTimeFrame(DataManager & dm, int64_t max_time) {
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(max_time), true));
}

/**
 * @brief Create an AnalogTimeSeries with values = index (0, 1, 2, ..., num_samples-1)
 *        at timestamps 0, 1, 2, ...
 */
std::shared_ptr<AnalogTimeSeries> createLinearAnalog(std::size_t num_samples) {
    std::vector<float> data;
    std::vector<TimeFrameIndex> times;
    data.reserve(num_samples);
    times.reserve(num_samples);
    for (std::size_t i = 0; i < num_samples; ++i) {
        data.push_back(static_cast<float>(i));
        times.emplace_back(static_cast<int64_t>(i));
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(data), std::move(times));
    series->setTimeFrame(createIdentityTimeFrameForMax(static_cast<int64_t>(num_samples)));
    return series;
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
    auto series = std::make_shared<DigitalIntervalSeries>(vec);
    int64_t max_time = 0;
    for (auto const & [s, e]: intervals) {
        max_time = std::max({max_time, s, e});
    }
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

std::shared_ptr<DigitalIntervalSeries> createOverlappingIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    int64_t max_time = 0;
    for (auto const & [s, e]: intervals) {
        vec.push_back(TimeFrameInterval(TimeFrameIndex(s), TimeFrameIndex(e)));
        max_time = std::max({max_time, s, e});
    }
    return DigitalIntervalSeries::createOverlapping(
            std::move(vec), createIdentityTimeFrameForMax(max_time));
}

/**
 * @brief Create a DigitalEventSeries at specified times
 */
std::shared_ptr<DigitalEventSeries> createEventSeries(
        std::vector<int64_t> const & times) {
    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(times.size());
    int64_t max_time = 0;
    for (auto t: times) {
        event_times.emplace_back(t);
        max_time = std::max(max_time, t);
    }
    auto series = std::make_shared<DigitalEventSeries>(std::move(event_times));
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

/**
 * @brief Create a PointData with one point per timestamp.
 */
std::shared_ptr<PointData> createPointData(
        std::vector<std::pair<int64_t, Point2D<float>>> const & points) {
    auto builder = PointData::builder();
    for (auto const & [time, point]: points) {
        builder.append(TimeFrameIndex(time), point);
    }
    return std::move(builder).build();
}

/**
 * @brief Set up a minimal DataManager with an AnalogTimeSeries.
 * Uses a pointer since DataManager is non-copyable.
 */
std::unique_ptr<DataManager> makeDMWithAnalog(std::string const & key, std::size_t samples) {
    auto dm = std::make_unique<DataManager>();
    setDefaultIdentityTimeFrame(*dm, static_cast<int64_t>(samples));
    auto analog = createLinearAnalog(samples);
    dm->setData<AnalogTimeSeries>(key, analog, TimeKey("time"));
    return dm;
}

/**
 * @brief Create row timestamps vector from ints
 */
std::vector<TimeFrameIndex> makeRowTimes(std::vector<int64_t> const & ts) {
    std::vector<TimeFrameIndex> result;
    result.reserve(ts.size());
    for (auto t: ts) {
        result.emplace_back(t);
    }
    return result;
}

}// anonymous namespace

// =============================================================================
// buildPipelineColumnProvider — Passthrough Tests (Pattern A, empty pipeline)
// =============================================================================

TEST_CASE("buildPipelineColumnProvider - basic passthrough", "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("analog_src", 100);
    auto row_times = makeRowTimes({0, 10, 20, 50, 99});

    auto provider = buildPipelineColumnProvider(*dm, "analog_src", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 5);
    CHECK(values[0] == 0.0f);
    CHECK(values[1] == 10.0f);
    CHECK(values[2] == 20.0f);
    CHECK(values[3] == 50.0f);
    CHECK(values[4] == 99.0f);
}

TEST_CASE("buildPipelineColumnProvider - missing timestamps produce NaN", "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("analog_src", 10);
    // Request timestamps beyond the source range
    auto row_times = makeRowTimes({0, 5, 999});

    auto provider = buildPipelineColumnProvider(*dm, "analog_src", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK(values[0] == 0.0f);
    CHECK(values[1] == 5.0f);
    CHECK(std::isnan(values[2]));
}

TEST_CASE("buildPipelineColumnProvider - invalid source key throws", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto row_times = makeRowTimes({0, 1, 2});

    CHECK_FALSE(
            buildPipelineColumnProvider(dm, "nonexistent", row_times, TransformPipeline{}).has_value());
}

TEST_CASE("buildPipelineColumnProvider - reflects data changes on re-invoke", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(10);
    dm.setData<AnalogTimeSeries>("src", analog, TimeKey("time"));
    EntityId const src_id = dm.resolveDataKey("src");
    REQUIRE(src_id.isValid());

    auto row_times = makeRowTimes({0, 5});
    auto provider = buildPipelineColumnProvider(dm, "src", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());

    auto v1 = (*provider)();
    CHECK(v1[0] == 0.0f);
    CHECK(v1[1] == 5.0f);

    // Revise the same ContainerEntity in place (Mode 2) with updated values
    std::vector<float> new_data{100.0f, 101.0f, 102.0f, 103.0f, 104.0f,
                                105.0f, 106.0f, 107.0f, 108.0f, 109.0f};
    std::vector<TimeFrameIndex> new_times;
    new_times.reserve(10);
    for (int i = 0; i < 10; ++i) new_times.emplace_back(i);
    auto new_analog = std::make_shared<AnalogTimeSeries>(std::move(new_data), std::move(new_times));
    auto const rev = dm.reviseDataInPlace(
            src_id,
            new_analog,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision,
                    .allow_destructive_manual_overwrite = true});
    REQUIRE(rev.ok());

    auto v2 = (*provider)();
    CHECK(v2[0] == 100.0f);
    CHECK(v2[1] == 105.0f);

    // Mode 3 wholesale replacement retires src_id rather than silently hopping to an unrelated container;
    // the exception-free lazy closure degrades to a NaN-filled column instead of throwing.
    dm.setData<AnalogTimeSeries>("src", createLinearAnalog(10), TimeKey("time"));
    auto v3 = (*provider)();
    REQUIRE(v3.size() == 2);
    CHECK(std::isnan(v3[0]));
    CHECK(std::isnan(v3[1]));
}

TEST_CASE("buildPipelineColumnProvider - empty row times throws", "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("src", 10);
    std::vector<TimeFrameIndex> const empty_times;

    CHECK_FALSE(
            buildPipelineColumnProvider(*dm, "src", empty_times, TransformPipeline{}).has_value());
}

// =============================================================================
// buildIntervalPropertyProvider Tests
// =============================================================================

TEST_CASE("buildIntervalPropertyProvider - Start", "[TensorColumnBuilders]") {
    auto intervals = createIntervalSeries({{10, 30}, {50, 80}, {100, 200}});

    auto provider = buildIntervalPropertyProvider(intervals, IntervalProperty::Start);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK(values[0] == 10.0f);
    CHECK(values[1] == 50.0f);
    CHECK(values[2] == 100.0f);
}

TEST_CASE("buildIntervalPropertyProvider - End", "[TensorColumnBuilders]") {
    auto intervals = createIntervalSeries({{10, 30}, {50, 80}, {100, 200}});

    auto provider = buildIntervalPropertyProvider(intervals, IntervalProperty::End);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK(values[0] == 30.0f);
    CHECK(values[1] == 80.0f);
    CHECK(values[2] == 200.0f);
}

TEST_CASE("buildIntervalPropertyProvider - Duration", "[TensorColumnBuilders]") {
    auto intervals = createIntervalSeries({{10, 30}, {50, 80}, {100, 200}});

    auto provider = buildIntervalPropertyProvider(intervals, IntervalProperty::Duration);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 3);
    CHECK(values[0] == 20.0f);
    CHECK(values[1] == 30.0f);
    CHECK(values[2] == 100.0f);
}

TEST_CASE("buildIntervalPropertyProvider - null intervals throws", "[TensorColumnBuilders]") {
    CHECK_FALSE(
            buildIntervalPropertyProvider(nullptr, IntervalProperty::Start).has_value());
}

// =============================================================================
// Row gather geometry identity helpers
// =============================================================================

TEST_CASE("isIdentityRowPipelineJson recognizes empty row pipelines",
          "[TensorColumnBuilders][Phase3]") {
    auto const r_empty = Neuralyzer::Gather::isIdentityRowPipelineJson("");
    auto const r_ws = Neuralyzer::Gather::isIdentityRowPipelineJson("   \n\t  ");
    auto const r_id = Neuralyzer::Gather::isIdentityRowPipelineJson(kIdentityRowPipelineJson);
    auto const r_non = Neuralyzer::Gather::isIdentityRowPipelineJson(kNonIdentityRowPipelineJson);
    REQUIRE(r_empty.has_value());
    REQUIRE(r_ws.has_value());
    REQUIRE(r_id.has_value());
    REQUIRE(r_non.has_value());
    CHECK(*r_empty);
    CHECK(*r_ws);
    CHECK(*r_id);
    CHECK_FALSE(*r_non);
}

TEST_CASE("resolveIntervalGatherWindows returns source intervals for identity",
          "[TensorColumnBuilders][Phase3]") {
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    auto const resolved = Neuralyzer::Gather::resolveIntervalGatherWindows(
            intervals, kIdentityRowPipelineJson, intervals->size());
    REQUIRE(resolved.has_value());

    REQUIRE(*resolved == intervals);
    REQUIRE((*resolved)->size() == intervals->size());
}

TEST_CASE("resolveIntervalGatherWindows rejects DigitalEventSeries sample-time row pipelines",
          "[TensorColumnBuilders][Phase6]") {
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    CHECK_FALSE(
            Neuralyzer::Gather::resolveIntervalGatherWindows(
                    intervals, kNonIdentityRowPipelineJson, intervals->size())
                    .has_value());
}

TEST_CASE("resolveIntervalGatherWindows executes DigitalIntervalSeries row pipelines",
          "[TensorColumnBuilders][Phase4]") {
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    auto const resolved = Neuralyzer::Gather::resolveIntervalGatherWindows(
            intervals, kStartWindowRowPipelineJson, intervals->size());
    REQUIRE(resolved.has_value());

    REQUIRE(*resolved != nullptr);
    REQUIRE(*resolved != intervals);
    REQUIRE((*resolved)->size() == intervals->size());
    REQUIRE((*resolved)->layout() == IntervalLayout::Overlapping);

    std::vector<ClockTicksInterval> windows;
    for (auto const & interval_with_id: (*resolved)->view()) {
        windows.push_back(interval_with_id.interval);
    }

    REQUIRE(windows.size() == 2);
    CHECK(windows[0].start == ClockTicks(8));
    CHECK(windows[0].end == ClockTicks(13));
    CHECK(windows[1].start == ClockTicks(48));
    CHECK(windows[1].end == ClockTicks(53));
}

TEST_CASE("resolveIntervalGatherWindows preserves overlapping output windows",
          "[TensorColumnBuilders][Phase4]") {
    auto intervals = createOverlappingIntervalSeries({{10, 20}, {12, 22}});

    auto const resolved = Neuralyzer::Gather::resolveIntervalGatherWindows(
            intervals, kOverlappingWindowRowPipelineJson, intervals->size());
    REQUIRE(resolved.has_value());

    REQUIRE((*resolved)->size() == intervals->size());
    REQUIRE((*resolved)->layout() == IntervalLayout::Overlapping);

    std::vector<ClockTicksInterval> windows;
    for (auto const & interval_with_id: (*resolved)->view()) {
        windows.push_back(interval_with_id.interval);
    }

    REQUIRE(windows.size() == 2);
    CHECK(windows[0].start == ClockTicks(5));
    CHECK(windows[0].end == ClockTicks(15));
    CHECK(windows[1].start == ClockTicks(7));
    CHECK(windows[1].end == ClockTicks(17));
}

TEST_CASE("resolveIntervalGatherWindows rejects row-count-changing pipelines",
          "[TensorColumnBuilders][Phase4]") {
    auto intervals = createOverlappingIntervalSeries({{10, 20}, {12, 22}});

    CHECK_FALSE(
            Neuralyzer::Gather::resolveIntervalGatherWindows(
                    intervals, kPrunedWindowRowPipelineJson, intervals->size())
                    .has_value());
}

// =============================================================================
// buildProviderFromRecipe row-pipeline identity dispatch
// =============================================================================

TEST_CASE("buildProviderFromRecipe - empty row_pipeline_json matches interval gather",
          "[TensorColumnBuilders][Phase3]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    ColumnRecipe const recipe{
            .column_name = "mean_signal",
            .source_key = "analog",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = "",
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - explicit identity row_pipeline_json matches interval gather",
          "[TensorColumnBuilders][Phase3]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    ColumnRecipe const recipe{
            .column_name = "mean_signal",
            .source_key = "analog",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = kIdentityRowPipelineJson,
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - interval_property ignores row_pipeline_json",
          "[TensorColumnBuilders][Phase3]") {
    auto intervals = createIntervalSeries({{10, 30}, {50, 80}});
    DataManager dm;

    ColumnRecipe const recipe{
            .column_name = "start",
            .source_key = "",
            .pipeline_json = "",
            .row_pipeline_json = kNonIdentityRowPipelineJson,
            .interval_property = IntervalProperty::Start,
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(50.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - DigitalEventSeries row_pipeline_json samples analog source",
          "[TensorColumnBuilders][Phase6]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    ColumnRecipe const recipe{
            .column_name = "mean_signal",
            .source_key = "analog",
            .pipeline_json = kIdentityRowPipelineJson,
            .row_pipeline_json = kNonIdentityRowPipelineJson,
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(50.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - shifted DigitalEventSeries row_pipeline_json samples analog source",
          "[TensorColumnBuilders][Phase6]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    ColumnRecipe const recipe{
            .column_name = "signal_at_shifted_start",
            .source_key = "analog",
            .pipeline_json = "",
            .row_pipeline_json = R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}, {"step_id": "shift", "transform_name": "ShiftDigitalEventSeries", "parameters": {"offset": 2}}]})",
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(12.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(52.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - DigitalEventSeries row_pipeline_json samples PointData x at interval start",
          "[TensorColumnBuilders][Phase6][PointData]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 12);
    auto points = createPointData({
            {2, Point2D<float>{1.0f, 2.0f}},
            {7, Point2D<float>{3.0f, 4.0f}},
            {9, Point2D<float>{5.0f, 6.0f}},
    });
    dm.setData<PointData>("points", points, TimeKey("time"));
    REQUIRE(dm.getData<PointData>("points")->getTimeFrame() != nullptr);
    auto intervals = createOverlappingIntervalSeries({{2, 4}, {7, 8}, {9, 10}});

    ColumnRecipe const recipe{
            .column_name = "nose_x_at_interval_start",
            .source_key = "points",
            .pipeline_json =
                    R"({"steps": [{"step_id": "x", "transform_name": "PointCoordinate", "parameters": {"coordinate": "X"}}]})",
            .row_pipeline_json =
                    R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}]})",
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[2], WithinAbs(5.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - derived row windows gather event counts",
          "[TensorColumnBuilders][Phase4]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({9, 11, 12, 29, 31, 90});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {30, 40}});

    ColumnRecipe const recipe{
            .column_name = "onset_event_count",
            .source_key = "events",
            .pipeline_json = R"({"steps": [], "range_reduction": {"reduction_name": "EventCount"}})",
            .row_pipeline_json = kStartWindowRowPipelineJson,
    };

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - timestamp rows ignore empty row_pipeline_json",
          "[TensorColumnBuilders][Phase3]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));
    auto row_times = makeRowTimes({0, 10, 20, 50, 99});

    ColumnRecipe const recipe{
            .column_name = "sampled_signal",
            .source_key = "analog",
            .pipeline_json = "",
            .row_pipeline_json = "",
    };

    auto provider = buildProviderFromRecipe(dm, recipe, row_times, nullptr);
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == row_times.size());
    CHECK_THAT(values[0], WithinAbs(0.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(10.0, 0.01));
    CHECK_THAT(values[2], WithinAbs(20.0, 0.01));
    CHECK_THAT(values[3], WithinAbs(50.0, 0.01));
    CHECK_THAT(values[4], WithinAbs(99.0, 0.01));
}

// =============================================================================
// buildIntervalPipelineProvider Tests — AnalogTimeSeries (Pattern B)
// =============================================================================

TEST_CASE("buildIntervalPipelineProvider - Analog MeanValue", "[TensorColumnBuilders]") {
    // Linear analog: values = 0..99 at times 0..99
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));

    // Two intervals: [10, 20] and [50, 60]
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});

    // Pipeline with MeanValue reduction
    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 2);

    // Mean of [10..20] inclusive = (10+11+...+20)/11 = 165/11 = 15.0
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));

    // Mean of [50..60] inclusive = (50+51+...+60)/11 = 605/11 = 55.0
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Analog SumValue", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 4}});

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("SumValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 1);
    // Sum of [0..4] = 0+1+2+3+4 = 10
    CHECK_THAT(values[0], WithinAbs(10.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Analog MaxValue", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));

    auto intervals = createIntervalSeries({{10, 20}, {90, 99}});

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("MaxValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(20.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(99.0, 0.01));
}

// =============================================================================
// buildIntervalPipelineProvider Tests — DigitalEventSeries (Pattern B)
// =============================================================================

TEST_CASE("buildIntervalPipelineProvider - Event EventCount", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({5, 15, 25, 35, 45, 55});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));

    // Two intervals: [0,20] should contain 2 events (5,15); [30,50] should contain 2 events (35,45)
    auto intervals = createIntervalSeries({{0, 20}, {30, 50}});

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("EventCount", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "events", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Event empty interval returns zero count",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({5, 15, 25});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));

    // Interval [100, 200] has no events
    auto intervals = createIntervalSeries({{100, 200}});

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("EventCount", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "events", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 1);
    CHECK_THAT(values[0], WithinAbs(0.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - JSON container event normalize before reduction",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({95, 105, 112, 190, 205, 220});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));

    auto intervals = createIntervalSeries({{90, 120}, {180, 230}});

    auto pipeline_result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(R"({
        "steps": [
            {
                "step_id": "1",
                "transform_name": "NormalizeDigitalEventSeriesRelative",
                "parameters": {"alignment_time": 100}
            }
        ],
        "range_reduction": {
            "reduction_name": "EventCountInWindow",
            "parameters": {"window_start": 0.0, "window_end": 15.0}
        }
    })");
    REQUIRE(pipeline_result);

    auto provider = buildIntervalPipelineProvider(
            dm, "events", intervals, std::move(*pipeline_result));
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(0.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - direct event binding normalizes gathered events per row",
          "[TensorColumnBuilders][Phase5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({95, 105, 112, 190, 205, 220});
    auto alignments = createEventSeries({100, 200});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    dm.setData<DigitalEventSeries>("align", alignments, TimeKey("time"));

    auto intervals = createIntervalSeries({{90, 120}, {180, 230}});

    ColumnRecipe recipe;
    recipe.column_name = "relative_count";
    recipe.source_key = "events";
    recipe.pipeline_json = R"({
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
    })";
    recipe.pipeline_value_bindings.push_back(PipelineValueBindingRecipe{
            .source_key = "align",
            .store_key = "row_alignment_time"});

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - derived event binding normalizes gathered events per row",
          "[TensorColumnBuilders][Phase5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({95, 105, 112, 190, 205, 220});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));

    auto intervals = createIntervalSeries({{100, 120}, {200, 230}});

    ColumnRecipe recipe;
    recipe.column_name = "relative_count";
    recipe.source_key = "events";
    recipe.pipeline_json = R"({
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
    })";
    recipe.pipeline_value_bindings.push_back(PipelineValueBindingRecipe{
            .source_key = "intervals",
            .source_pipeline_json = R"({
                "steps": [
                    {
                        "step_id": "start",
                        "transform_name": "IntervalToEvent",
                        "parameters": {"point": "start"}
                    }
                ]
            })",
            .store_key = "row_alignment_time"});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    auto provider = buildProviderFromRecipe(dm, recipe, {}, intervals);
    REQUIRE(provider.has_value());
    auto values = (*provider)();

    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
}

TEST_CASE("buildProviderFromRecipe - event binding row-count mismatch throws",
          "[TensorColumnBuilders][Phase5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto events = createEventSeries({95, 105, 112});
    auto alignments = createEventSeries({100});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    dm.setData<DigitalEventSeries>("align", alignments, TimeKey("time"));

    auto intervals = createIntervalSeries({{90, 120}, {180, 230}});

    ColumnRecipe recipe;
    recipe.column_name = "relative_count";
    recipe.source_key = "events";
    recipe.pipeline_json = R"({"steps": [], "range_reduction": {"reduction_name": "EventCount"}})";
    recipe.pipeline_value_bindings.push_back(PipelineValueBindingRecipe{
            .source_key = "align",
            .store_key = "row_alignment_time"});

    CHECK_FALSE(buildProviderFromRecipe(dm, recipe, {}, intervals).has_value());
}

// =============================================================================
// buildIntervalPipelineProvider — Validation
// =============================================================================

TEST_CASE("buildIntervalPipelineProvider - null intervals throws", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(10);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    CHECK_FALSE(
            buildIntervalPipelineProvider(dm, "analog", nullptr, std::move(pipeline)).has_value());
}

TEST_CASE("buildIntervalPipelineProvider - missing reduction throws", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(10);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 5}});

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    // No range reduction set

    CHECK_FALSE(
            buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline)).has_value());
}

TEST_CASE("buildIntervalPipelineProvider - PointData with incompatible reduction throws at runtime",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    // PointData source with a MeanValue reduction — builds OK but fails at runtime
    // because MeanValue operates on TimeValuePoint, not Point2D<float>
    dm.setData<PointData>("points", TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 10}});

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    // Build-time validation rejects PointData interval gather / incompatible reduction without throwing
    auto provider = buildIntervalPipelineProvider(dm, "points", intervals, std::move(pipeline));
    CHECK_FALSE(provider.has_value());
}

// =============================================================================
// buildInvalidationWiringFn Tests
// =============================================================================

TEST_CASE("buildInvalidationWiringFn - wires observers correctly", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(10);
    dm.setData<AnalogTimeSeries>("src1", analog, TimeKey("time"));
    dm.setData<AnalogTimeSeries>("src2", createLinearAnalog(10), TimeKey("time"));

    // Build a lazy tensor with two columns
    auto row_times = makeRowTimes({0, 1, 2, 3, 4, 5, 6, 7, 8, 9});

    auto provider1 = buildPipelineColumnProvider(dm, "src1", row_times, TransformPipeline{});
    auto provider2 = buildPipelineColumnProvider(dm, "src2", row_times, TransformPipeline{});
    REQUIRE(provider1.has_value());
    REQUIRE(provider2.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "col1", .provider = std::move(*provider1), .cache = {}});
    columns.push_back(ColumnSource{.name = "col2", .provider = std::move(*provider2), .cache = {}});

    auto wiring = buildInvalidationWiringFn(dm, {"src1", "src2"});

    auto row_desc = RowDescriptor::ordinal(10);
    auto tensor = TensorData::createFromLazyColumns(10, std::move(columns), std::move(row_desc), wiring);

    // Access columns to materialize them
    auto col1_before = tensor.getColumn(0);
    auto col2_before = tensor.getColumn(1);
    REQUIRE(col1_before.size() == 10);
    REQUIRE(col2_before.size() == 10);

    // Track if tensor observers fire
    bool observer_fired = false;
    [[maybe_unused]] auto obs_id = tensor.addObserver([&observer_fired]() {
        observer_fired = true;
    });

    // Notify that src1 changed — should invalidate column 0 and fire tensor observer
    auto src1 = dm.getData<AnalogTimeSeries>("src1");
    src1->notifyObservers();

    CHECK(observer_fired);
}

TEST_CASE("buildInvalidationWiringFn - empty source key skipped", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto analog = createLinearAnalog(10);
    dm.setData<AnalogTimeSeries>("src1", analog, TimeKey("time"));

    // Column 1 has empty key (interval property — no source dependency)
    auto wiring = buildInvalidationWiringFn(dm, {"src1", ""});

    auto provider1 = buildPipelineColumnProvider(dm, "src1", makeRowTimes({0, 1, 2}), TransformPipeline{});
    REQUIRE(provider1.has_value());

    auto intervals = createOverlappingIntervalSeries({{0, 1}, {2, 3}, {4, 5}});
    auto provider2 = buildIntervalPropertyProvider(intervals, IntervalProperty::Duration);
    REQUIRE(provider2.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "values", .provider = std::move(*provider1), .cache = {}});
    columns.push_back(ColumnSource{.name = "duration", .provider = std::move(*provider2), .cache = {}});

    auto row_desc = RowDescriptor::ordinal(3);
    // Should not throw — empty key is just skipped
    auto tensor = TensorData::createFromLazyColumns(3, std::move(columns), std::move(row_desc), wiring);

    // Columns should be accessible
    auto col1 = tensor.getColumn(0);
    auto col2 = tensor.getColumn(1);
    CHECK(col1.size() == 3);
    CHECK(col2.size() == 3);
}

// =============================================================================
// Integration: End-to-end lazy tensor from builders
// =============================================================================

TEST_CASE("Integration - build lazy tensor from interval reductions", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);

    // Source: linear analog 0..99
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(100), TimeKey("time"));

    // Row intervals
    auto intervals = createOverlappingIntervalSeries({{0, 9}, {10, 19}, {20, 29}});

    // Build mean column
    auto mean_pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    mean_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(mean_pipeline));
    REQUIRE(mean_provider.has_value());

    // Build max column
    auto max_pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    max_pipeline.setRangeReductionErased("MaxValue", std::any{});
    auto max_provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(max_pipeline));
    REQUIRE(max_provider.has_value());

    // Build duration column
    auto duration_provider = buildIntervalPropertyProvider(
            intervals, IntervalProperty::Duration);
    REQUIRE(duration_provider.has_value());

    // Assemble tensor
    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "max", .provider = std::move(*max_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "duration", .provider = std::move(*duration_provider), .cache = {}});

    auto wiring = buildInvalidationWiringFn(dm, {"signal", "signal", ""});
    auto row_desc = RowDescriptor::ordinal(3);
    auto tensor = TensorData::createFromLazyColumns(3, std::move(columns), std::move(row_desc), wiring);

    // Verify shape
    CHECK(tensor.numRows() == 3);
    CHECK(tensor.numColumns() == 3);

    // Verify mean column
    auto means = tensor.getColumn(0);
    // [0..9]: mean = 4.5
    CHECK_THAT(means[0], WithinAbs(4.5, 0.01));
    // [10..19]: mean = 14.5
    CHECK_THAT(means[1], WithinAbs(14.5, 0.01));
    // [20..29]: mean = 24.5
    CHECK_THAT(means[2], WithinAbs(24.5, 0.01));

    // Verify max column
    auto maxes = tensor.getColumn(1);
    CHECK_THAT(maxes[0], WithinAbs(9.0, 0.01));
    CHECK_THAT(maxes[1], WithinAbs(19.0, 0.01));
    CHECK_THAT(maxes[2], WithinAbs(29.0, 0.01));

    // Verify duration column
    auto durations = tensor.getColumn(2);
    CHECK_THAT(durations[0], WithinAbs(9.0, 0.01));// 9 - 0
    CHECK_THAT(durations[1], WithinAbs(9.0, 0.01));// 19 - 10
    CHECK_THAT(durations[2], WithinAbs(9.0, 0.01));// 29 - 20
}

TEST_CASE("Integration - build lazy tensor from timestamp rows", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(100), TimeKey("time"));

    auto row_times = makeRowTimes({0, 25, 50, 75, 99});

    auto provider = buildPipelineColumnProvider(dm, "signal", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "value", .provider = std::move(*provider), .cache = {}});

    auto row_desc = RowDescriptor::ordinal(5);
    auto tensor = TensorData::createFromLazyColumns(5, std::move(columns), std::move(row_desc));

    CHECK(tensor.numRows() == 5);
    CHECK(tensor.numColumns() == 1);

    auto vals = tensor.getColumn(0);
    CHECK(vals[0] == 0.0f);
    CHECK(vals[1] == 25.0f);
    CHECK(vals[2] == 50.0f);
    CHECK(vals[3] == 75.0f);
    CHECK(vals[4] == 99.0f);
}

TEST_CASE("Integration - multiple columns added via appendColumn", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(50), TimeKey("time"));

    auto intervals = createOverlappingIntervalSeries({{0, 9}, {10, 19}});

    // Start with just one column
    auto mean_pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    mean_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(mean_pipeline));
    REQUIRE(mean_provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});

    auto row_desc = RowDescriptor::ordinal(2);
    auto tensor = TensorData::createFromLazyColumns(2, std::move(columns), std::move(row_desc));

    CHECK(tensor.numColumns() == 1);

    // Append a duration column
    auto dur_provider = buildIntervalPropertyProvider(intervals, IntervalProperty::Duration);
    REQUIRE(dur_provider.has_value());
    tensor.appendColumn("duration", std::move(*dur_provider));

    CHECK(tensor.numColumns() == 2);

    auto means = tensor.getColumn(0);
    auto durations = tensor.getColumn(1);

    CHECK_THAT(means[0], WithinAbs(4.5, 0.01));
    CHECK_THAT(durations[0], WithinAbs(9.0, 0.01));
}

// ============================================================================
// Cross-TimeFrame Builder Tests (Phase 3.3)
// ============================================================================

TEST_CASE("buildIntervalPipelineProvider - cross-TimeFrame analog mean",
          "[TensorColumnBuilders][cross_timeframe]") {
    DataManager dm;

    // Interval TimeFrame: 10 Hz → times [0, 100, 200, ...]
    std::vector<int> interval_times;
    interval_times.reserve(20);
    for (int i = 0; i < 20; ++i) {
        interval_times.push_back(i * 100);
    }
    auto interval_tf = std::make_shared<TimeFrame>(interval_times);
    dm.setTime(TimeKey("interval_clock"), interval_tf);

    // Source TimeFrame: 100 Hz → times [0, 10, 20, ...]
    std::vector<int> source_times;
    source_times.reserve(200);
    for (int i = 0; i < 200; ++i) {
        source_times.push_back(i * 10);
    }
    auto source_tf = std::make_shared<TimeFrame>(source_times);
    dm.setTime(TimeKey("source_clock"), source_tf);

    // Analog signal at 100 Hz: values [0, 1, 2, ..., 199]
    auto ats = createLinearAnalog(200);
    ats->setTimeFrame(source_tf);
    dm.setData<AnalogTimeSeries>("signal", ats, TimeKey("source_clock"));

    // Intervals at 10 Hz: [0,4] → [0ms, 400ms] → source [0, 40]
    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("interval_clock"));

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());

    auto values = (*provider)();
    REQUIRE(values.size() == 2);

    // [0,4] at 10Hz → [0ms,400ms] → source [0..40] → values ~[0..40], mean ≈ 20
    // [10,14] at 10Hz → [1000ms,1400ms] → source [100..140] → values ~[100..140], mean ≈ 120
    CHECK_THAT(values[0], WithinAbs(20.0, 1.0));
    CHECK_THAT(values[1], WithinAbs(120.0, 1.0));
}

TEST_CASE("buildIntervalPipelineProvider - cross-TimeFrame event count",
          "[TensorColumnBuilders][cross_timeframe]") {
    DataManager dm;

    std::vector<int> interval_times;
    interval_times.reserve(20);
    for (int i = 0; i < 20; ++i) {
        interval_times.push_back(i * 100);
    }
    auto interval_tf = std::make_shared<TimeFrame>(interval_times);
    dm.setTime(TimeKey("interval_clock"), interval_tf);

    std::vector<int> source_times;
    source_times.reserve(200);
    for (int i = 0; i < 200; ++i) {
        source_times.push_back(i * 10);
    }
    auto source_tf = std::make_shared<TimeFrame>(source_times);
    dm.setTime(TimeKey("source_clock"), source_tf);

    // Events at source indices: 5, 15, 25, 105, 115
    auto des = createEventSeries({5, 15, 25, 105, 115});
    des->setTimeFrame(source_tf);
    dm.setData<DigitalEventSeries>("events", des, TimeKey("source_clock"));

    // Intervals at 10 Hz:
    // [0,4] → [0ms,400ms] → source [0,40] → events {5,15,25} → count=3
    // [10,14] → [1000ms,1400ms] → source [100,140] → events {105,115} → count=2
    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("interval_clock"));

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("EventCount", std::any{});

    auto provider = buildIntervalPipelineProvider(
            dm, "events", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());

    auto values = (*provider)();
    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - same TimeFrame produces same results",
          "[TensorColumnBuilders][cross_timeframe]") {
    DataManager dm;

    // Both use the same TimeFrame
    auto shared_tf = std::make_shared<TimeFrame>(
            std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    dm.setTime(TimeKey("default"), shared_tf);

    auto ats = createLinearAnalog(10);
    ats->setTimeFrame(shared_tf);
    dm.setData<AnalogTimeSeries>("signal", ats, TimeKey("default"));

    auto intervals = createOverlappingIntervalSeries({{0, 4}, {5, 9}});
    intervals->setTimeFrame(shared_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("default"));

    auto pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());

    auto values = (*provider)();
    REQUIRE(values.size() == 2);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(7.0, 0.01));
}

TEST_CASE("Integration - cross-TimeFrame lazy tensor assembly",
          "[TensorColumnBuilders][cross_timeframe]") {
    DataManager dm;

    // Setup two different time bases
    std::vector<int> interval_times;
    interval_times.reserve(20);
    for (int i = 0; i < 20; ++i) {
        interval_times.push_back(i * 100);
    }
    auto interval_tf = std::make_shared<TimeFrame>(interval_times);
    dm.setTime(TimeKey("interval_clock"), interval_tf);

    std::vector<int> source_times;
    source_times.reserve(200);
    for (int i = 0; i < 200; ++i) {
        source_times.push_back(i * 10);
    }
    auto source_tf = std::make_shared<TimeFrame>(source_times);
    dm.setTime(TimeKey("source_clock"), source_tf);

    // Analog signal at 100 Hz: values [0, 1, 2, ..., 199]
    auto ats = createLinearAnalog(200);
    ats->setTimeFrame(source_tf);
    dm.setData<AnalogTimeSeries>("signal", ats, TimeKey("source_clock"));

    // Intervals at 10 Hz
    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("interval_clock"));

    // Build two columns: mean and max, both with cross-TimeFrame
    auto mean_pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    mean_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(mean_pipeline));
    REQUIRE(mean_provider.has_value());

    auto max_pipeline = Neuralyzer::Transforms::V2::TransformPipeline();
    max_pipeline.setRangeReductionErased("MaxValue", std::any{});
    auto max_provider = buildIntervalPipelineProvider(
            dm, "signal", intervals, std::move(max_pipeline));
    REQUIRE(max_provider.has_value());

    // Also add interval duration column (no cross-TF needed for properties)
    auto dur_provider = buildIntervalPropertyProvider(intervals, IntervalProperty::Duration);
    REQUIRE(dur_provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "max", .provider = std::move(*max_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "duration", .provider = std::move(*dur_provider), .cache = {}});

    auto row_desc = RowDescriptor::ordinal(2);
    auto tensor = TensorData::createFromLazyColumns(2, std::move(columns), std::move(row_desc));

    REQUIRE(tensor.numRows() == 2);
    REQUIRE(tensor.numColumns() == 3);

    auto means = tensor.getColumn(0);
    auto maxes = tensor.getColumn(1);
    auto durations = tensor.getColumn(2);

    // Row 0: interval [0,4] at 10Hz → [0ms,400ms] → source [0..40]
    CHECK_THAT(means[0], WithinAbs(20.0, 1.0));
    CHECK_THAT(maxes[0], WithinAbs(40.0, 1.0));
    CHECK_THAT(durations[0], WithinAbs(400.0, 0.01));// duration in interval CLOCK ticks

    // Row 1: interval [10,14] at 10Hz → [1000ms,1400ms] → source [100..140]
    CHECK_THAT(means[1], WithinAbs(120.0, 1.0));
    CHECK_THAT(maxes[1], WithinAbs(140.0, 1.0));
    CHECK_THAT(durations[1], WithinAbs(400.0, 0.01));
}

TEST_CASE("Interval column builders isolate lazy closures from post-build interval mutations and unbound clocks",
          "[TensorColumnBuilders][LazyRowSnapshot]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(100), TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 10}, {20, 30}});

    TransformPipeline mean_pipe;
    mean_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider = buildIntervalPipelineProvider(dm, "signal", intervals, std::move(mean_pipe));
    REQUIRE(mean_provider.has_value());

    auto dur_provider = buildIntervalPropertyProvider(intervals, IntervalProperty::Duration);
    REQUIRE(dur_provider.has_value());

    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});
    cols.push_back(ColumnSource{.name = "dur", .provider = std::move(*dur_provider), .cache = {}});
    auto tensor = TensorData::createFromLazyColumns(2U, std::move(cols), RowDescriptor::ordinal(2U));

    // Mutate caller's DigitalIntervalSeries (adding a 3rd interval, then clearing) before lazy evaluation
    (void) intervals->addEvent(ClockTicksInterval{ClockTicks{50}, ClockTicks{70}});
    REQUIRE(intervals->size() == 3U);

    auto const means = tensor.getColumn(0);
    auto const durs = tensor.getColumn(1);
    REQUIRE(means.size() == 2U);
    REQUIRE(durs.size() == 2U);
    CHECK_THAT(means[0], WithinAbs(5.0, 1e-4));
    CHECK_THAT(means[1], WithinAbs(25.0, 1e-4));
    CHECK_THAT(durs[0], WithinAbs(10.0, 1e-4));
    CHECK_THAT(durs[1], WithinAbs(10.0, 1e-4));

    // Unbound DigitalIntervalSeries without an attached TimeFrame still evaluates interval_property safely
    auto unbound_no_tf = std::make_shared<DigitalIntervalSeries>(
            std::vector<TimeFrameInterval>{
                    TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{15}},
                    TimeFrameInterval{TimeFrameIndex{25}, TimeFrameIndex{45}}});
    REQUIRE(unbound_no_tf->getTimeFrame() == nullptr);
    auto unbound_prop = buildIntervalPropertyProvider(unbound_no_tf, IntervalProperty::Duration);
    REQUIRE(unbound_prop.has_value());
    CHECK((*unbound_prop)() == std::vector<float>{10.0f, 20.0f});
}

TEST_CASE("Shared TimeIndexStorage timestamp column builders resolve bulk same-clock and cross-clock samples",
          "[TensorColumnBuilders][CrossClockTicks]") {
    DataManager dm;

    auto const slow_tf = std::make_shared<TimeFrame>(
            std::vector<ClockTicks>{ClockTicks{100}, ClockTicks{200}, ClockTicks{300}});
    REQUIRE(dm.setTime(TimeKey("slow"), slow_tf, true));
    auto slow_analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{1.0f, 2.0f, 3.0f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
    dm.setData<AnalogTimeSeries>("slow_src", slow_analog, TimeKey("slow"));

    auto const fast_tf = createIdentityTimeFrameForMax(500);
    REQUIRE(dm.setTime(TimeKey("fast"), fast_tf, true));

    // Same-clock dense TimeIndexStorage (0..2) uses direct index-space bulk copy
    auto const dense_slow_rows = TimeIndexStorageFactory::createDenseFromZero(3U);
    auto same_clk_provider = buildPipelineColumnProvider(
            dm, "slow_src", dense_slow_rows, slow_tf, TransformPipeline{});
    REQUIRE(same_clk_provider.has_value());
    CHECK((*same_clk_provider)() == std::vector<float>{1.0f, 2.0f, 3.0f});

    // Heterogeneous-clock TimeIndexStorage on fast_tf ({50, 100, 150, 290, 350}) uses causal
    // preceding-sample lookup within [100, 300] and quiet NaN outside recording bounds
    auto const fast_probe_rows = TimeIndexStorageFactory::createFromTimeIndices({TimeFrameIndex{50},
                                                                                 TimeFrameIndex{100},
                                                                                 TimeFrameIndex{150},
                                                                                 TimeFrameIndex{290},
                                                                                 TimeFrameIndex{350}});
    auto cross_clk_provider = buildPipelineColumnProvider(
            dm, "slow_src", fast_probe_rows, fast_tf, TransformPipeline{});
    REQUIRE(cross_clk_provider.has_value());
    auto const cross_vals = (*cross_clk_provider)();
    REQUIRE(cross_vals.size() == 5U);
    CHECK(std::isnan(cross_vals[0]));
    CHECK_THAT(cross_vals[1], WithinAbs(1.0, 1e-5));
    CHECK_THAT(cross_vals[2], WithinAbs(1.0, 1e-5));
    CHECK_THAT(cross_vals[3], WithinAbs(2.0, 1e-5));
    CHECK(std::isnan(cross_vals[4]));

    // buildInvalidationWiringFnForColumnEntities invalidates a column when any subscribed entity notifies
    auto aux_events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{100}});
    dm.setData<DigitalEventSeries>("aux_events", aux_events, TimeKey("fast"));
    EntityId const slow_id = dm.resolveDataKey("slow_src");
    EntityId const aux_id = dm.resolveDataKey("aux_events");
    REQUIRE(slow_id.isValid());
    REQUIRE(aux_id.isValid());

    std::size_t eval_count = 0U;
    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{
            .name = "multi_dep",
            .provider = [&eval_count]() {
                ++eval_count;
                return std::vector<float>{static_cast<float>(eval_count)};
            },
            .cache = {}});
    std::vector<std::vector<EntityId>> const per_col_ids{{slow_id, aux_id}};
    auto wired_tensor = TensorData::createFromLazyColumns(
            1U,
            std::move(cols),
            RowDescriptor::ordinal(1U),
            buildInvalidationWiringFnForColumnEntities(dm, per_col_ids));

    CHECK(wired_tensor.getColumn(0) == std::vector<float>{1.0f});
    CHECK(wired_tensor.getColumn(0) == std::vector<float>{1.0f});// cached
    aux_events->addEvent(ClockTicks{200});
    CHECK(wired_tensor.getColumn(0) == std::vector<float>{2.0f});// invalidated by secondary entity
}

/**
 * @file test_tensor_column_builders.test.cpp
 * @brief Unit and integration tests for `TensorColumnBuilders` and `TensorColumnInvalidation`.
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

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <any>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Neuralyzer::TensorBuilders;
using Catch::Matchers::WithinAbs;
using Neuralyzer::Transforms::V2::PipelineValueStore;
using Neuralyzer::Transforms::V2::TransformPipeline;

namespace {

using Neuralyzer::Test::GatherFixtures::createIdentityTimeFrameForMax;

constexpr char const * kMeanValuePipelineJson =
        R"({"steps": [], "range_reduction": {"reduction_name": "MeanValue"}})";
constexpr char const * kIdentityPipelineJson = R"({"steps": []})";

void setDefaultIdentityTimeFrame(DataManager & dm, int64_t max_time) {
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(max_time), true));
}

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

std::unique_ptr<DataManager> makeDMWithAnalog(std::string const & key, std::size_t samples) {
    auto dm = std::make_unique<DataManager>();
    setDefaultIdentityTimeFrame(*dm, static_cast<int64_t>(samples));
    auto analog = createLinearAnalog(samples);
    dm->setData<AnalogTimeSeries>(key, analog, TimeKey("time"));
    return dm;
}

std::vector<TimeFrameIndex> makeRowTimes(std::vector<int64_t> const & ts) {
    std::vector<TimeFrameIndex> result;
    result.reserve(ts.size());
    for (auto const t: ts) {
        result.emplace_back(t);
    }
    return result;
}

}// namespace

// =============================================================================
// buildAnalogSampleAtOffsetProvider & buildPipelineColumnProvider
// =============================================================================

TEST_CASE("buildAnalogSampleAtOffsetProvider samples shifted analog indices and returns NaN out of bounds",
          "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("analog_src", 20);
    auto const row_times = makeRowTimes({0, 5, 18});

    auto plus_provider = buildAnalogSampleAtOffsetProvider(*dm, "analog_src", row_times, 2);
    REQUIRE(plus_provider.has_value());
    auto const plus_vals = (*plus_provider)();
    REQUIRE(plus_vals.size() == 3U);
    CHECK(plus_vals[0] == 2.0f);
    CHECK(plus_vals[1] == 7.0f);
    CHECK(std::isnan(plus_vals[2]));

    auto minus_provider = buildAnalogSampleAtOffsetProvider(*dm, "analog_src", row_times, -3);
    REQUIRE(minus_provider.has_value());
    auto const minus_vals = (*minus_provider)();
    REQUIRE(minus_vals.size() == 3U);
    CHECK(std::isnan(minus_vals[0]));
    CHECK(minus_vals[1] == 2.0f);
    CHECK(minus_vals[2] == 15.0f);
}

TEST_CASE("buildPipelineColumnProvider - basic passthrough", "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("analog_src", 100);
    auto const row_times = makeRowTimes({0, 10, 20, 50, 99});

    auto provider = buildPipelineColumnProvider(*dm, "analog_src", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 5U);
    CHECK(values[0] == 0.0f);
    CHECK(values[1] == 10.0f);
    CHECK(values[2] == 20.0f);
    CHECK(values[3] == 50.0f);
    CHECK(values[4] == 99.0f);
}

TEST_CASE("buildPipelineColumnProvider - missing timestamps produce NaN", "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("analog_src", 10);
    auto const row_times = makeRowTimes({0, 5, 999});

    auto provider = buildPipelineColumnProvider(*dm, "analog_src", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 3U);
    CHECK(values[0] == 0.0f);
    CHECK(values[1] == 5.0f);
    CHECK(std::isnan(values[2]));
}

TEST_CASE("buildPipelineColumnProvider - invalid source key fails", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto const row_times = makeRowTimes({0, 1, 2});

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

    auto const row_times = makeRowTimes({0, 5});
    auto provider = buildPipelineColumnProvider(dm, "src", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());

    auto const v1 = (*provider)();
    CHECK(v1[0] == 0.0f);
    CHECK(v1[1] == 5.0f);

    // Revise the same ContainerEntity in place (Mode 2) with updated values
    std::vector<float> new_data{100.0f, 101.0f, 102.0f, 103.0f, 104.0f,
                                105.0f, 106.0f, 107.0f, 108.0f, 109.0f};
    std::vector<TimeFrameIndex> new_times;
    new_times.reserve(10);
    for (int i = 0; i < 10; ++i) {
        new_times.emplace_back(i);
    }
    auto new_analog = std::make_shared<AnalogTimeSeries>(std::move(new_data), std::move(new_times));
    auto const rev = dm.reviseDataInPlace(
            src_id,
            new_analog,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision,
                    .allow_destructive_manual_overwrite = true});
    REQUIRE(rev.ok());

    auto const v2 = (*provider)();
    CHECK(v2[0] == 100.0f);
    CHECK(v2[1] == 105.0f);

    // Mode 3 wholesale replacement retires src_id rather than silently hopping to an unrelated container;
    // the exception-free lazy closure degrades to a NaN-filled column instead of throwing.
    dm.setData<AnalogTimeSeries>("src", createLinearAnalog(10), TimeKey("time"));
    auto const v3 = (*provider)();
    REQUIRE(v3.size() == 2U);
    CHECK(std::isnan(v3[0]));
    CHECK(std::isnan(v3[1]));
}

TEST_CASE("buildPipelineColumnProvider - empty row times fails", "[TensorColumnBuilders]") {
    auto dm = makeDMWithAnalog("src", 10);
    std::vector<TimeFrameIndex> const empty_times;

    CHECK_FALSE(
            buildPipelineColumnProvider(*dm, "src", empty_times, TransformPipeline{}).has_value());
}

// =============================================================================
// buildProviderFromRecipe Dispatch
// =============================================================================

TEST_CASE("buildProviderFromRecipe dispatches interval gather and timestamp sample recipes",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("analog", createLinearAnalog(100), TimeKey("time"));
    auto const intervals = createIntervalSeries({{10, 20}, {50, 60}});

    ColumnRecipe const interval_recipe{
            .column_name = "mean_signal",
            .source_key = "analog",
            .pipeline_json = kMeanValuePipelineJson};

    auto interval_provider = buildProviderFromRecipe(dm, interval_recipe, {}, intervals);
    REQUIRE(interval_provider.has_value());
    auto const interval_values = (*interval_provider)();
    REQUIRE(interval_values.size() == intervals->size());
    CHECK_THAT(interval_values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(interval_values[1], WithinAbs(55.0, 0.01));

    auto const row_times = makeRowTimes({0, 10, 20, 50, 99});
    ColumnRecipe const empty_ts_recipe{
            .column_name = "sampled_signal",
            .source_key = "analog",
            .pipeline_json = ""};
    auto ts_provider = buildProviderFromRecipe(dm, empty_ts_recipe, row_times, nullptr);
    REQUIRE(ts_provider.has_value());
    CHECK((*ts_provider)() == std::vector<float>{0.0f, 10.0f, 20.0f, 50.0f, 99.0f});

    ColumnRecipe const identity_ts_recipe{
            .column_name = "sampled_signal_identity",
            .source_key = "analog",
            .pipeline_json = kIdentityPipelineJson};
    auto identity_ts_provider =
            buildProviderFromRecipe(dm, identity_ts_recipe, row_times, nullptr);
    REQUIRE(identity_ts_provider.has_value());
    CHECK((*identity_ts_provider)() == std::vector<float>{0.0f, 10.0f, 20.0f, 50.0f, 99.0f});

    // Reject missing source_key or interval recipe without range reduction
    CHECK_FALSE(buildProviderFromRecipe(
                        dm,
                        ColumnRecipe{.column_name = "bad", .source_key = "", .pipeline_json = ""},
                        row_times,
                        nullptr)
                        .has_value());
    CHECK_FALSE(buildProviderFromRecipe(dm, empty_ts_recipe, {}, intervals).has_value());
}

// =============================================================================
// buildIntervalPipelineProvider Tests
// =============================================================================

TEST_CASE("buildIntervalPipelineProvider - Analog MeanValue", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("analog", createLinearAnalog(100), TimeKey("time"));
    auto const intervals = createIntervalSeries({{10, 20}, {50, 60}});

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Analog SumValue", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("analog", createLinearAnalog(100), TimeKey("time"));
    auto const intervals = createIntervalSeries({{0, 4}});

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("SumValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 1U);
    CHECK_THAT(values[0], WithinAbs(10.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Analog MaxValue", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("analog", createLinearAnalog(100), TimeKey("time"));
    auto const intervals = createIntervalSeries({{10, 20}, {90, 99}});

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MaxValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(20.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(99.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Event EventCount", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<DigitalEventSeries>("events", createEventSeries({5, 15, 25, 35, 45, 55}), TimeKey("time"));
    auto const intervals = createIntervalSeries({{0, 20}, {30, 50}});

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("EventCount", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "events", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - Event empty interval returns zero count",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<DigitalEventSeries>("events", createEventSeries({5, 15, 25}), TimeKey("time"));
    auto const intervals = createIntervalSeries({{100, 200}});

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("EventCount", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "events", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();

    REQUIRE(values.size() == 1U);
    CHECK_THAT(values[0], WithinAbs(0.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - JSON container event normalize before reduction",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<DigitalEventSeries>(
            "events", createEventSeries({95, 105, 112, 190, 205, 220}), TimeKey("time"));
    auto const intervals = createIntervalSeries({{90, 120}, {180, 230}});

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
    auto const values = (*provider)();

    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(0.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - per-row PipelineValueStore normalizes gathered events",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<DigitalEventSeries>(
            "events", createEventSeries({95, 105, 112, 190, 205, 220}), TimeKey("time"));
    auto const intervals = createIntervalSeries({{90, 120}, {180, 230}});

    auto const pipeline_json = R"({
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
    auto pipeline_result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(pipeline_json);
    REQUIRE(pipeline_result);

    std::vector<PipelineValueStore> row_stores(2U);
    row_stores[0].set("row_alignment_time", ClockTicks{100});
    row_stores[1].set("row_alignment_time", ClockTicks{200});

    auto provider = buildIntervalPipelineProvider(
            dm, "events", intervals, *pipeline_result, std::move(row_stores));
    REQUIRE(provider.has_value());
    auto const values = (*provider)();
    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));

    // Mismatched row_stores size is rejected eagerly
    std::vector<PipelineValueStore> bad_stores(1U);
    auto const mismatch_res = buildIntervalPipelineProvider(
            dm, "events", intervals, std::move(*pipeline_result), std::move(bad_stores));
    CHECK_FALSE(mismatch_res.has_value());
}

TEST_CASE("buildIntervalPipelineProvider - null intervals fails", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("analog", createLinearAnalog(10), TimeKey("time"));

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto const res = buildIntervalPipelineProvider(dm, "analog", nullptr, std::move(pipeline));
    CHECK_FALSE(res.has_value());
}

TEST_CASE("buildIntervalPipelineProvider - missing reduction fails", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("analog", createLinearAnalog(10), TimeKey("time"));
    auto const intervals = createIntervalSeries({{0, 5}});

    TransformPipeline pipeline;

    auto const res = buildIntervalPipelineProvider(dm, "analog", intervals, std::move(pipeline));
    CHECK_FALSE(res.has_value());
}

TEST_CASE("buildIntervalPipelineProvider - PointData with incompatible reduction fails",
          "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<PointData>("points", TimeKey("time"));
    auto const intervals = createIntervalSeries({{0, 10}});

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto const res = buildIntervalPipelineProvider(dm, "points", intervals, std::move(pipeline));
    CHECK_FALSE(res.has_value());
}

// =============================================================================
// buildInvalidationWiringFn Tests
// =============================================================================

TEST_CASE("buildInvalidationWiringFn - wires observers correctly", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("src1", createLinearAnalog(10), TimeKey("time"));
    dm.setData<AnalogTimeSeries>("src2", createLinearAnalog(10), TimeKey("time"));

    auto const row_times = makeRowTimes({0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    auto provider1 = buildPipelineColumnProvider(dm, "src1", row_times, TransformPipeline{});
    auto provider2 = buildPipelineColumnProvider(dm, "src2", row_times, TransformPipeline{});
    REQUIRE(provider1.has_value());
    REQUIRE(provider2.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "col1", .provider = std::move(*provider1), .cache = {}});
    columns.push_back(ColumnSource{.name = "col2", .provider = std::move(*provider2), .cache = {}});

    auto const wiring = buildInvalidationWiringFn(dm, {"src1", "src2"});
    auto tensor = TensorData::createFromLazyColumns(
            10, std::move(columns), RowDescriptor::ordinal(10), wiring);

    REQUIRE(tensor.getColumn(0).size() == 10U);
    REQUIRE(tensor.getColumn(1).size() == 10U);

    bool observer_fired = false;
    [[maybe_unused]] auto const obs_id = tensor.addObserver([&observer_fired]() {
        observer_fired = true;
    });

    dm.getData<AnalogTimeSeries>("src1")->notifyObservers();
    CHECK(observer_fired);
}

TEST_CASE("buildInvalidationWiringFn - empty source key skipped", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("src1", createLinearAnalog(10), TimeKey("time"));

    auto const wiring = buildInvalidationWiringFn(dm, {"src1", ""});

    auto provider1 =
            buildPipelineColumnProvider(dm, "src1", makeRowTimes({0, 1, 2}), TransformPipeline{});
    REQUIRE(provider1.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "values", .provider = std::move(*provider1), .cache = {}});
    columns.push_back(ColumnSource{
            .name = "constant",
            .provider = []() { return std::vector<float>{1.0f, 2.0f, 3.0f}; },
            .cache = {}});

    auto tensor = TensorData::createFromLazyColumns(
            3, std::move(columns), RowDescriptor::ordinal(3), wiring);

    CHECK(tensor.getColumn(0).size() == 3U);
    CHECK(tensor.getColumn(1) == std::vector<float>{1.0f, 2.0f, 3.0f});
}

// =============================================================================
// Integration: End-to-end lazy tensor from builders
// =============================================================================

TEST_CASE("Integration - build lazy tensor from interval reductions", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(100), TimeKey("time"));

    auto const intervals = createOverlappingIntervalSeries({{0, 9}, {10, 19}, {20, 29}});

    TransformPipeline mean_pipeline;
    mean_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(mean_pipeline));
    REQUIRE(mean_provider.has_value());

    TransformPipeline max_pipeline;
    max_pipeline.setRangeReductionErased("MaxValue", std::any{});
    auto max_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(max_pipeline));
    REQUIRE(max_provider.has_value());

    TransformPipeline sum_pipeline;
    sum_pipeline.setRangeReductionErased("SumValue", std::any{});
    auto sum_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(sum_pipeline));
    REQUIRE(sum_provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "max", .provider = std::move(*max_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "sum", .provider = std::move(*sum_provider), .cache = {}});

    auto const wiring = buildInvalidationWiringFn(dm, {"signal", "signal", "signal"});
    auto tensor = TensorData::createFromLazyColumns(
            3, std::move(columns), RowDescriptor::ordinal(3), wiring);

    CHECK(tensor.numRows() == 3U);
    CHECK(tensor.numColumns() == 3U);

    auto const means = tensor.getColumn(0);
    CHECK_THAT(means[0], WithinAbs(4.5, 0.01));
    CHECK_THAT(means[1], WithinAbs(14.5, 0.01));
    CHECK_THAT(means[2], WithinAbs(24.5, 0.01));

    auto const maxes = tensor.getColumn(1);
    CHECK_THAT(maxes[0], WithinAbs(9.0, 0.01));
    CHECK_THAT(maxes[1], WithinAbs(19.0, 0.01));
    CHECK_THAT(maxes[2], WithinAbs(29.0, 0.01));

    auto const sums = tensor.getColumn(2);
    CHECK_THAT(sums[0], WithinAbs(45.0, 0.01));
    CHECK_THAT(sums[1], WithinAbs(145.0, 0.01));
    CHECK_THAT(sums[2], WithinAbs(245.0, 0.01));
}

TEST_CASE("Integration - build lazy tensor from timestamp rows", "[TensorColumnBuilders]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(100), TimeKey("time"));

    auto const row_times = makeRowTimes({0, 25, 50, 75, 99});
    auto provider = buildPipelineColumnProvider(dm, "signal", row_times, TransformPipeline{});
    REQUIRE(provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "value", .provider = std::move(*provider), .cache = {}});

    auto tensor =
            TensorData::createFromLazyColumns(5, std::move(columns), RowDescriptor::ordinal(5));

    CHECK(tensor.numRows() == 5U);
    CHECK(tensor.numColumns() == 1U);

    auto const vals = tensor.getColumn(0);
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

    auto const intervals = createOverlappingIntervalSeries({{0, 9}, {10, 19}});

    TransformPipeline mean_pipeline;
    mean_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(mean_pipeline));
    REQUIRE(mean_provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});

    auto tensor =
            TensorData::createFromLazyColumns(2, std::move(columns), RowDescriptor::ordinal(2));
    CHECK(tensor.numColumns() == 1U);

    TransformPipeline max_pipeline;
    max_pipeline.setRangeReductionErased("MaxValue", std::any{});
    auto max_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(max_pipeline));
    REQUIRE(max_provider.has_value());
    tensor.appendColumn("max", std::move(*max_provider));

    CHECK(tensor.numColumns() == 2U);
    CHECK_THAT(tensor.getColumn(0)[0], WithinAbs(4.5, 0.01));
    CHECK_THAT(tensor.getColumn(1)[0], WithinAbs(9.0, 0.01));
}

// ============================================================================
// Cross-TimeFrame Builder Tests
// ============================================================================

TEST_CASE("buildIntervalPipelineProvider - cross-TimeFrame analog mean",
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

    auto ats = createLinearAnalog(200);
    ats->setTimeFrame(source_tf);
    dm.setData<AnalogTimeSeries>("signal", ats, TimeKey("source_clock"));

    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("interval_clock"));

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "signal", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());

    auto const values = (*provider)();
    REQUIRE(values.size() == 2U);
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

    auto des = createEventSeries({5, 15, 25, 105, 115});
    des->setTimeFrame(source_tf);
    dm.setData<DigitalEventSeries>("events", des, TimeKey("source_clock"));

    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("interval_clock"));

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("EventCount", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "events", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());

    auto const values = (*provider)();
    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildIntervalPipelineProvider - same TimeFrame produces same results",
          "[TensorColumnBuilders][cross_timeframe]") {
    DataManager dm;

    auto shared_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    dm.setTime(TimeKey("default"), shared_tf);

    auto ats = createLinearAnalog(10);
    ats->setTimeFrame(shared_tf);
    dm.setData<AnalogTimeSeries>("signal", ats, TimeKey("default"));

    auto intervals = createOverlappingIntervalSeries({{0, 4}, {5, 9}});
    intervals->setTimeFrame(shared_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("default"));

    TransformPipeline pipeline;
    pipeline.setRangeReductionErased("MeanValue", std::any{});

    auto provider = buildIntervalPipelineProvider(dm, "signal", intervals, std::move(pipeline));
    REQUIRE(provider.has_value());

    auto const values = (*provider)();
    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(7.0, 0.01));
}

TEST_CASE("Integration - cross-TimeFrame lazy tensor assembly",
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

    auto ats = createLinearAnalog(200);
    ats->setTimeFrame(source_tf);
    dm.setData<AnalogTimeSeries>("signal", ats, TimeKey("source_clock"));

    auto intervals = createIntervalSeries({{0, 4}, {10, 14}});
    intervals->setTimeFrame(interval_tf);
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("interval_clock"));

    TransformPipeline mean_pipeline;
    mean_pipeline.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(mean_pipeline));
    REQUIRE(mean_provider.has_value());

    TransformPipeline max_pipeline;
    max_pipeline.setRangeReductionErased("MaxValue", std::any{});
    auto max_provider =
            buildIntervalPipelineProvider(dm, "signal", intervals, std::move(max_pipeline));
    REQUIRE(max_provider.has_value());

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});
    columns.push_back(ColumnSource{.name = "max", .provider = std::move(*max_provider), .cache = {}});

    auto tensor =
            TensorData::createFromLazyColumns(2, std::move(columns), RowDescriptor::ordinal(2));

    REQUIRE(tensor.numRows() == 2U);
    REQUIRE(tensor.numColumns() == 2U);

    auto const means = tensor.getColumn(0);
    auto const maxes = tensor.getColumn(1);

    CHECK_THAT(means[0], WithinAbs(20.0, 1.0));
    CHECK_THAT(maxes[0], WithinAbs(40.0, 1.0));
    CHECK_THAT(means[1], WithinAbs(120.0, 1.0));
    CHECK_THAT(maxes[1], WithinAbs(140.0, 1.0));
}

TEST_CASE("Interval column builders isolate lazy closures from post-build interval mutations",
          "[TensorColumnBuilders][LazyRowSnapshot]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(100), TimeKey("time"));

    auto intervals = createIntervalSeries({{0, 10}, {20, 30}});

    TransformPipeline mean_pipe;
    mean_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto mean_provider = buildIntervalPipelineProvider(dm, "signal", intervals, std::move(mean_pipe));
    REQUIRE(mean_provider.has_value());

    TransformPipeline max_pipe;
    max_pipe.setRangeReductionErased("MaxValue", std::any{});
    auto max_provider = buildIntervalPipelineProvider(dm, "signal", intervals, std::move(max_pipe));
    REQUIRE(max_provider.has_value());

    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{.name = "mean", .provider = std::move(*mean_provider), .cache = {}});
    cols.push_back(ColumnSource{.name = "max", .provider = std::move(*max_provider), .cache = {}});
    auto tensor = TensorData::createFromLazyColumns(2U, std::move(cols), RowDescriptor::ordinal(2U));

    // Mutate caller's DigitalIntervalSeries (adding a 3rd interval) before lazy evaluation
    (void) intervals->addEvent(ClockTicksInterval{ClockTicks{50}, ClockTicks{70}});
    REQUIRE(intervals->size() == 3U);

    auto const means = tensor.getColumn(0);
    auto const maxes = tensor.getColumn(1);
    REQUIRE(means.size() == 2U);
    REQUIRE(maxes.size() == 2U);
    CHECK_THAT(means[0], WithinAbs(5.0, 1e-4));
    CHECK_THAT(means[1], WithinAbs(25.0, 1e-4));
    CHECK_THAT(maxes[0], WithinAbs(10.0, 1e-4));
    CHECK_THAT(maxes[1], WithinAbs(30.0, 1e-4));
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
    auto same_clk_provider =
            buildPipelineColumnProvider(dm, "slow_src", dense_slow_rows, slow_tf, TransformPipeline{});
    REQUIRE(same_clk_provider.has_value());
    CHECK((*same_clk_provider)() == std::vector<float>{1.0f, 2.0f, 3.0f});

    // Heterogeneous-clock TimeIndexStorage on fast_tf ({50, 100, 150, 290, 350}) uses causal
    // preceding-sample lookup within [100, 300] and quiet NaN outside recording bounds
    auto const fast_probe_rows = TimeIndexStorageFactory::createFromTimeIndices({TimeFrameIndex{50},
                                                                                 TimeFrameIndex{100},
                                                                                 TimeFrameIndex{150},
                                                                                 TimeFrameIndex{290},
                                                                                 TimeFrameIndex{350}});
    auto cross_clk_provider =
            buildPipelineColumnProvider(dm, "slow_src", fast_probe_rows, fast_tf, TransformPipeline{});
    REQUIRE(cross_clk_provider.has_value());
    auto const cross_vals = (*cross_clk_provider)();
    REQUIRE(cross_vals.size() == 5U);
    CHECK(std::isnan(cross_vals[0]));
    CHECK_THAT(cross_vals[1], WithinAbs(1.0, 1e-5));
    CHECK_THAT(cross_vals[2], WithinAbs(1.0, 1e-5));
    CHECK_THAT(cross_vals[3], WithinAbs(2.0, 1e-5));
    CHECK(std::isnan(cross_vals[4]));

    // buildInvalidationWiringFnForColumnEntities invalidates a column when any subscribed entity notifies
    auto aux_events =
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{TimeFrameIndex{100}});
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

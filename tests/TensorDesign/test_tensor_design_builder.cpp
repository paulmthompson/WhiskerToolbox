/**
 * @file test_tensor_design_builder.cpp
 * @brief Unit tests for the Qt-free TensorDesign library.
 */

#include "TensorDesign/ColumnRecipePresetRegistry.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"

#include "../fixtures/GatherAlignmentFixtures.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/core/TensorColumnBuilders.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using DesignRowType = Neuralyzer::TensorDesign::RowType;
using Catch::Matchers::WithinAbs;
using Neuralyzer::TensorBuilders::IntervalProperty;
using Neuralyzer::TensorDesign::buildTensor;
using Neuralyzer::TensorDesign::buildTensorFromDesignJson;
using Neuralyzer::TensorDesign::ColumnRecipePresetArgs;
using Neuralyzer::TensorDesign::createBuiltInColumnRecipePresetRegistry;
using Neuralyzer::TensorDesign::parseDesignJson;
using Neuralyzer::TensorDesign::populateDataManager;
using Neuralyzer::TensorDesign::resolveOutputTimeKey;
using Neuralyzer::TensorDesign::serializeDesignJson;
using Neuralyzer::TensorDesign::TensorDesignSpec;

namespace {

using Neuralyzer::Test::GatherFixtures::createIdentityTimeFrameForMax;
using Neuralyzer::Test::GatherFixtures::createTimeFrameForRate;

constexpr char const * kMeanValuePipelineJson =
        R"({"steps": [], "range_reduction": {"reduction_name": "MeanValue"}})";
constexpr char const * kIdentityRowPipelineJson = R"({"steps": []})";

template<typename T>
T requireValue(std::optional<T> const & opt) {
    if (!opt.has_value()) {
        throw std::runtime_error("expected optional value");
    }
    return opt.value();
}

template<typename T>
T requireValue(std::optional<T> && opt) {
    if (!opt.has_value()) {
        throw std::runtime_error("expected optional value");
    }
    return std::move(*opt);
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
    return std::make_shared<AnalogTimeSeries>(std::move(data), std::move(times));
}

/**
 * @brief Replace DataManager's default clock with an identity TimeFrame.
 * @pre max_time must cover all source and row indices inserted under TimeKey("time").
 * @post Data registered with TimeKey("time") receives a non-empty identity TimeFrame.
 */
void setDefaultIdentityTimeFrame(DataManager & dm, int64_t max_time) {
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(max_time), true));
}

std::shared_ptr<DigitalIntervalSeries> createIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    for (auto const & [start, end]: intervals) {
        vec.emplace_back(TimeFrameInterval(TimeFrameIndex(start), TimeFrameIndex(end)));
    }
    return std::make_shared<DigitalIntervalSeries>(vec);
}

std::shared_ptr<DigitalIntervalSeries> createOverlappingIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    for (auto const & [start, end]: intervals) {
        vec.emplace_back(TimeFrameInterval(TimeFrameIndex(start), TimeFrameIndex(end)));
    }
    return DigitalIntervalSeries::createOverlapping(std::move(vec));
}

std::shared_ptr<DigitalEventSeries> createEventSeries(std::vector<int64_t> const & times) {
    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(times.size());
    for (auto const time: times) {
        event_times.emplace_back(time);
    }
    return std::make_shared<DigitalEventSeries>(std::move(event_times));
}

std::shared_ptr<TimeFrame> createTimeFrameFromTimes(std::vector<int> const & times) {
    return std::make_shared<TimeFrame>(times);
}

std::shared_ptr<PointData> createPointData(
        std::vector<std::pair<int64_t, Point2D<float>>> const & points) {
    auto builder = PointData::builder();
    for (auto const & [time, point]: points) {
        builder.append(TimeFrameIndex(time), point);
    }
    return std::move(builder).build();
}

}// namespace

TEST_CASE("parseDesignJson parses valid interval design", "[TensorDesign]") {
    std::string const json = R"({
        "tensor_key": "features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "mean_signal",
                "source_key": "signal",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"MeanValue\"}}"
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.tensor_key == "features");
    REQUIRE(parsed.row_source_key == "intervals");
    REQUIRE(parsed.row_type == DesignRowType::Interval);
    REQUIRE(parsed.columns.size() == 1);
    REQUIRE(parsed.columns[0].column_name == "mean_signal");
    REQUIRE(parsed.columns[0].row_pipeline_json.empty());
}

TEST_CASE("parseDesignJson parses row_pipeline_json", "[TensorDesign][Phase2]") {
    std::string const expected_row_pipeline =
            R"({"steps": [{"transform_name": "IntervalToEvent", "parameters": {"point": "start"}}]})";
    std::string const json = R"({
        "tensor_key": "features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "onset_signal",
                "source_key": "signal",
                "row_pipeline_json": "{\"steps\": [{\"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}]}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"MeanValue\"}}"
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.columns.size() == 1);
    REQUIRE(parsed.columns[0].column_name == "onset_signal");
    REQUIRE(parsed.columns[0].pipeline_json == kMeanValuePipelineJson);
    REQUIRE(parsed.columns[0].row_pipeline_json == expected_row_pipeline);
}

TEST_CASE("parseDesignJson parses TimeFrame row source", "[TensorDesign][Phase9a]") {
    std::string const json = R"({
        "tensor_key": "frame_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "name": "signal_value",
                "source_key": "signal",
                "pipeline_json": "{\"steps\": []}"
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.row_type == DesignRowType::TimeFrame);
    REQUIRE(parsed.row_time_key == "frame");
    REQUIRE(parsed.row_source_key.empty());
}

TEST_CASE("parseDesignJson rejects unknown row_type", "[TensorDesign]") {
    std::string const json = R"({
        "row_source": {
            "data_key": "intervals",
            "row_type": "unknown"
        },
        "columns": []
    })";

    REQUIRE_FALSE(parseDesignJson(json).has_value());
}

TEST_CASE("parseDesignJson expands design authoring preset to raw spec", "[TensorDesign][design-presets]") {
    std::string const json = R"({
        "tensor_key": "features",
        "preset": "whisker_contact_feature_table",
        "parameters": {
            "row_source_key": "contacts",
            "curvature_source_key": "curvature",
            "spike_source_key": "spikes",
            "angle_source_key": "angle",
            "keypoint_source_keys": ["tip"],
            "onset_pre": 2,
            "onset_post": 3
        }
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.tensor_key == "features");
    REQUIRE(parsed.row_type == DesignRowType::Interval);
    REQUIRE(parsed.row_source_key == "contacts");
    REQUIRE(parsed.columns.size() == 6);
    CHECK(parsed.columns[0].column_name == "mean_curvature");
    CHECK(parsed.columns[1].column_name == "spike_count");
    CHECK(parsed.columns[2].column_name == "spike_presence_at_onset");
    CHECK(parsed.columns[3].column_name == "angle_at_onset");
    CHECK(parsed.columns[4].column_name == "tip_x");
    CHECK(parsed.columns[5].column_name == "tip_y");

    auto const serialized = serializeDesignJson(parsed);
    CHECK(serialized.find("whisker_contact_feature_table") == std::string::npos);
    CHECK(serialized.find("\"row_source\"") != std::string::npos);
    CHECK(serialized.find("\"columns\"") != std::string::npos);
}

TEST_CASE("buildTensor builds interval-row tensor from design spec", "[TensorDesign]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    TensorDesignSpec spec;
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
    });

    auto const built = requireValue(buildTensor(dm, spec));
    REQUIRE(built.numRows() == 2);
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson counts events over full interval rows",
          "[TensorDesign][Phase1]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto events = createEventSeries({5, 15, 25, 35, 45, 55});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 20}, {30, 50}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "event_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "event_count",
                "source_key": "events",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson empty row_pipeline_json preserves event count",
          "[TensorDesign][Phase3]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto events = createEventSeries({5, 15, 25, 35, 45, 55});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 20}, {30, 50}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "event_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "event_count",
                "source_key": "events",
                "row_pipeline_json": "",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensor explicit identity row_pipeline_json preserves full-interval mean",
          "[TensorDesign][Phase3]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {50, 60}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    TensorDesignSpec spec;
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = kIdentityRowPipelineJson,
    });

    auto const built = requireValue(buildTensor(dm, spec));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildTensor converts interval-row windows across TimeFrames", "[TensorDesign][GatherResult]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("source_time"), createIdentityTimeFrameForMax(100)));
    REQUIRE(dm.setTime(TimeKey("row_time"), createTimeFrameForRate(31, 2)));

    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("source_time"));
    auto intervals = createIntervalSeries({{5, 10}, {25, 30}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("row_time"));

    TensorDesignSpec spec;
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
    });

    auto const built = requireValue(buildTensor(dm, spec));
    REQUIRE(built.numRows() == 2);
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    CHECK_THAT(values[0], WithinAbs(15.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(55.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson counts events across TimeFrames",
          "[TensorDesign][GatherResult][Phase1]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("source_time"), createIdentityTimeFrameForMax(100)));
    REQUIRE(dm.setTime(TimeKey("row_time"), createTimeFrameForRate(31, 2)));

    auto events = createEventSeries({12, 18, 22, 55, 59, 61});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("source_time"));
    auto intervals = createIntervalSeries({{5, 10}, {25, 30}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("row_time"));

    std::string const json = R"({
        "tensor_key": "cross_time_event_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "event_count",
                "source_key": "events",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson identity row_pipeline_json preserves cross-TimeFrame event count",
          "[TensorDesign][GatherResult][Phase3]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("source_time"), createIdentityTimeFrameForMax(100)));
    REQUIRE(dm.setTime(TimeKey("row_time"), createTimeFrameForRate(31, 2)));

    auto events = createEventSeries({12, 18, 22, 55, 59, 61});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("source_time"));
    auto intervals = createIntervalSeries({{5, 10}, {25, 30}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("row_time"));

    std::string const json = R"({
        "tensor_key": "cross_time_event_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "event_count",
                "source_key": "events",
                "row_pipeline_json": "{\"steps\": []}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson counts events over row-pipeline onset windows",
          "[TensorDesign][Phase4]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto events = createEventSeries({9, 11, 12, 29, 31, 90});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {30, 40}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "onset_event_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "onset_event_count",
                "source_key": "events",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"interval_start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}, {\"step_id\": \"start_window\", \"transform_name\": \"EventToInterval\", \"parameters\": {\"pre_expansion\": 2, \"post_expansion\": 3}}]}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson mixes interval properties and row-pipeline windows",
          "[TensorDesign][Phase4]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto events = createEventSeries({9, 11, 12, 29, 31, 90});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{10, 20}, {30, 40}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "mixed_onset_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "contact_start",
                "interval_property": "start"
            },
            {
                "name": "onset_event_count",
                "source_key": "events",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"interval_start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}, {\"step_id\": \"start_window\", \"transform_name\": \"EventToInterval\", \"parameters\": {\"pre_expansion\": 2, \"post_expansion\": 3}}]}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 2);

    auto const starts = built.getColumn(0);
    auto const event_counts = built.getColumn(1);
    CHECK_THAT(starts[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(starts[1], WithinAbs(30.0, 0.01));
    CHECK_THAT(event_counts[0], WithinAbs(3.0, 0.01));
    CHECK_THAT(event_counts[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson row-pipeline windows gather across TimeFrames",
          "[TensorDesign][GatherResult][Phase4]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("source_time"), createIdentityTimeFrameForMax(100)));
    REQUIRE(dm.setTime(TimeKey("row_time"), createTimeFrameForRate(31, 2)));

    auto events = createEventSeries({8, 10, 12, 48, 50, 52, 90});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("source_time"));
    auto intervals = createIntervalSeries({{5, 10}, {25, 30}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("row_time"));

    std::string const json = R"({
        "tensor_key": "cross_time_onset_event_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "onset_event_count",
                "source_key": "events",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"interval_start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}, {\"step_id\": \"start_window\", \"transform_name\": \"EventToInterval\", \"parameters\": {\"pre_expansion\": 1, \"post_expansion\": 1}}]}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(3.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson builds interval_property columns",
          "[TensorDesign][Phase1]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto intervals = createIntervalSeries({{10, 30}, {50, 80}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "interval_properties",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "contact_start",
                "interval_property": "start"
            },
            {
                "name": "contact_duration",
                "interval_property": "duration"
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.columns.size() == 2);
    REQUIRE(parsed.columns[0].interval_property == IntervalProperty::Start);
    REQUIRE(parsed.columns[1].interval_property == IntervalProperty::Duration);

    auto const built = requireValue(buildTensor(dm, parsed));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 2);

    auto const starts = built.getColumn(0);
    auto const durations = built.getColumn(1);
    CHECK_THAT(starts[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(starts[1], WithinAbs(50.0, 0.01));
    CHECK_THAT(durations[0], WithinAbs(20.0, 0.01));
    CHECK_THAT(durations[1], WithinAbs(30.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson mixes interval properties and gathered columns",
          "[TensorDesign][Phase1]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto events = createEventSeries({5, 15, 25, 35, 45, 55});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 20}, {30, 50}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "mixed_interval_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "mean_signal",
                "source_key": "signal",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"MeanValue\"}}"
            },
            {
                "name": "duration",
                "interval_property": "duration"
            },
            {
                "name": "event_count",
                "source_key": "events",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 3);

    auto const mean_signal = built.getColumn(0);
    auto const duration = built.getColumn(1);
    auto const event_count = built.getColumn(2);
    CHECK_THAT(mean_signal[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(mean_signal[1], WithinAbs(40.0, 0.01));
    CHECK_THAT(duration[0], WithinAbs(20.0, 0.01));
    CHECK_THAT(duration[1], WithinAbs(20.0, 0.01));
    CHECK_THAT(event_count[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(event_count[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson identity row_pipeline_json preserves mixed interval columns",
          "[TensorDesign][Phase3]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto events = createEventSeries({5, 15, 25, 35, 45, 55});
    dm.setData<DigitalEventSeries>("events", events, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 20}, {30, 50}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "mixed_interval_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "mean_signal",
                "source_key": "signal",
                "row_pipeline_json": "{\"steps\": []}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"MeanValue\"}}"
            },
            {
                "name": "duration",
                "interval_property": "duration"
            },
            {
                "name": "event_count",
                "source_key": "events",
                "row_pipeline_json": "",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 3);

    auto const mean_signal = built.getColumn(0);
    auto const duration = built.getColumn(1);
    auto const event_count = built.getColumn(2);
    CHECK_THAT(mean_signal[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(mean_signal[1], WithinAbs(40.0, 0.01));
    CHECK_THAT(duration[0], WithinAbs(20.0, 0.01));
    CHECK_THAT(duration[1], WithinAbs(20.0, 0.01));
    CHECK_THAT(event_count[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(event_count[1], WithinAbs(2.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson builds timestamp-row tensors",
          "[TensorDesign][Phase1]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto analog = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto row_events = createEventSeries({0, 10, 20, 50, 99});
    dm.setData<DigitalEventSeries>("row_events", row_events, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "timestamp_features",
        "row_source": {
            "data_key": "row_events",
            "row_type": "timestamp"
        },
        "columns": [
            {
                "name": "signal_at_event",
                "source_key": "signal"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == row_events->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == row_events->size());
    CHECK_THAT(values[0], WithinAbs(0.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(10.0, 0.01));
    CHECK_THAT(values[2], WithinAbs(20.0, 0.01));
    CHECK_THAT(values[3], WithinAbs(50.0, 0.01));
    CHECK_THAT(values[4], WithinAbs(99.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson builds derived-from-source row tensors",
          "[TensorDesign][Phase1]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 10);
    auto analog = createLinearAnalog(6);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "derived_timestamp_features",
        "row_source": {
            "data_key": "signal",
            "row_type": "derived_from_source"
        },
        "columns": [
            {
                "name": "signal_at_own_times",
                "source_key": "signal"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == 6);
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == 6);
    CHECK_THAT(values[0], WithinAbs(0.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
    CHECK_THAT(values[2], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[3], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[4], WithinAbs(4.0, 0.01));
    CHECK_THAT(values[5], WithinAbs(5.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson builds TimeFrame row tensors",
          "[TensorDesign][Phase9a]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("frame"), createTimeFrameFromTimes({0, 1, 2, 3, 4}), true));
    auto analog = createLinearAnalog(5);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("frame"));

    std::string const json = R"({
        "tensor_key": "frame_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "name": "signal_value",
                "source_key": "signal",
                "pipeline_json": "{\"steps\": []}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == 5);
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == 5);
    CHECK_THAT(values[0], WithinAbs(0.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
    CHECK_THAT(values[2], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[3], WithinAbs(3.0, 0.01));
    CHECK_THAT(values[4], WithinAbs(4.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson builds PointData x/y columns over TimeFrame rows",
          "[TensorDesign][Phase9b]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("frame"), createTimeFrameFromTimes({0, 1, 2}), true));
    auto points = createPointData({
            {0, Point2D<float>{1.0f, 2.0f}},
            {1, Point2D<float>{3.0f, 4.0f}},
            {2, Point2D<float>{5.0f, 6.0f}},
    });
    dm.setData<PointData>("Nose", points, TimeKey("frame"));

    std::string const json = R"({
        "tensor_key": "point_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "name": "nose_x",
                "source_key": "Nose",
                "pipeline_json": "{\"steps\": [{\"step_id\": \"x\", \"transform_name\": \"PointCoordinate\", \"parameters\": {\"coordinate\": \"X\"}}]}"
            },
            {
                "name": "nose_y",
                "source_key": "Nose",
                "pipeline_json": "{\"steps\": [{\"step_id\": \"y\", \"transform_name\": \"PointCoordinate\", \"parameters\": {\"coordinate\": \"Y\"}}]}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == 3);
    REQUIRE(built.numColumns() == 2);

    auto const x = built.getColumn(0);
    auto const y = built.getColumn(1);
    REQUIRE(x.size() == 3);
    REQUIRE(y.size() == 3);
    CHECK_THAT(x[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(x[1], WithinAbs(3.0, 0.01));
    CHECK_THAT(x[2], WithinAbs(5.0, 0.01));
    CHECK_THAT(y[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(y[1], WithinAbs(4.0, 0.01));
    CHECK_THAT(y[2], WithinAbs(6.0, 0.01));
}

TEST_CASE("parseDesignJson expands preset columns from JSON", "[TensorDesign][presets][Phase9c]") {
    std::string const json = R"({
        "tensor_key": "point_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "preset": "point_xy",
                "parameters": {
                    "source_key": "Nose",
                    "name_prefix": "nose"
                }
            },
            {
                "preset": "mean_value",
                "parameters": {
                    "output_name": "mean_signal",
                    "source_key": "signal"
                }
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.columns.size() == 3);
    CHECK(parsed.columns[0].column_name == "nose_x");
    CHECK(parsed.columns[0].source_key == "Nose");
    CHECK(parsed.columns[0].pipeline_json.find("PointCoordinate") != std::string::npos);
    CHECK(parsed.columns[1].column_name == "nose_y");
    CHECK(parsed.columns[1].source_key == "Nose");
    CHECK(parsed.columns[1].pipeline_json.find("PointCoordinate") != std::string::npos);
    CHECK(parsed.columns[2].column_name == "mean_signal");
    CHECK(parsed.columns[2].source_key == "signal");
    CHECK(parsed.columns[2].pipeline_json == kMeanValuePipelineJson);
}

TEST_CASE("buildTensorFromDesignJson expands point_xy preset JSON",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("frame"), createTimeFrameFromTimes({0, 1, 2}), true));
    auto points = createPointData({
            {0, Point2D<float>{1.0f, 2.0f}},
            {1, Point2D<float>{3.0f, 4.0f}},
            {2, Point2D<float>{5.0f, 6.0f}},
    });
    dm.setData<PointData>("Nose", points, TimeKey("frame"));

    std::string const json = R"({
        "tensor_key": "point_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "preset": "point_xy",
                "parameters": {
                    "source_key": "Nose",
                    "name_prefix": "nose"
                }
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == 3);
    REQUIRE(built.numColumns() == 2);

    auto const x = built.getColumn(0);
    auto const y = built.getColumn(1);
    REQUIRE(x.size() == 3);
    REQUIRE(y.size() == 3);
    CHECK_THAT(x[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(x[1], WithinAbs(3.0, 0.01));
    CHECK_THAT(x[2], WithinAbs(5.0, 0.01));
    CHECK_THAT(y[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(y[1], WithinAbs(4.0, 0.01));
    CHECK_THAT(y[2], WithinAbs(6.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson expands multi_point_xy preset JSON",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("frame"), createTimeFrameFromTimes({0, 1, 2}), true));
    auto nose = createPointData({
            {0, Point2D<float>{1.0f, 2.0f}},
            {1, Point2D<float>{3.0f, 4.0f}},
            {2, Point2D<float>{5.0f, 6.0f}},
    });
    auto paw = createPointData({
            {0, Point2D<float>{10.0f, 20.0f}},
            {1, Point2D<float>{30.0f, 40.0f}},
            {2, Point2D<float>{50.0f, 60.0f}},
    });
    dm.setData<PointData>("Nose", nose, TimeKey("frame"));
    dm.setData<PointData>("Paw", paw, TimeKey("frame"));

    std::string const json = R"({
        "tensor_key": "point_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "preset": "multi_point_xy",
                "parameters": {
                    "source_keys": ["Nose", "Paw"]
                }
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == 3);
    REQUIRE(built.numColumns() == 4);

    auto const nose_x = built.getColumn(0);
    auto const nose_y = built.getColumn(1);
    auto const paw_x = built.getColumn(2);
    auto const paw_y = built.getColumn(3);
    CHECK_THAT(nose_x[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(nose_x[1], WithinAbs(3.0, 0.01));
    CHECK_THAT(nose_x[2], WithinAbs(5.0, 0.01));
    CHECK_THAT(nose_y[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(nose_y[1], WithinAbs(4.0, 0.01));
    CHECK_THAT(nose_y[2], WithinAbs(6.0, 0.01));
    CHECK_THAT(paw_x[0], WithinAbs(10.0, 0.01));
    CHECK_THAT(paw_x[1], WithinAbs(30.0, 0.01));
    CHECK_THAT(paw_x[2], WithinAbs(50.0, 0.01));
    CHECK_THAT(paw_y[0], WithinAbs(20.0, 0.01));
    CHECK_THAT(paw_y[1], WithinAbs(40.0, 0.01));
    CHECK_THAT(paw_y[2], WithinAbs(60.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson handles stitched point_xy at interval_start JSON",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 12);
    auto points = createPointData({
            {2, Point2D<float>{1.0f, 2.0f}},
            {7, Point2D<float>{3.0f, 4.0f}},
            {9, Point2D<float>{5.0f, 6.0f}},
    });
    dm.setData<PointData>("Nose", points, TimeKey("time"));
    auto managed_points = dm.getData<PointData>("Nose");
    REQUIRE(managed_points != nullptr);
    REQUIRE(managed_points->getTimeFrame() != nullptr);
    auto intervals = createOverlappingIntervalSeries({{2, 4}, {7, 8}, {9, 10}});
    dm.setData<DigitalIntervalSeries>("Contact", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "contact_point_features",
        "row_source": {
            "data_key": "Contact",
            "row_type": "interval"
        },
        "columns": [
            {
                "preset": "point_xy",
                "row_modifier": "interval_start",
                "parameters": {
                    "source_key": "Nose",
                    "name_prefix": "nose"
                }
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 2);

    auto const x = built.getColumn(0);
    auto const y = built.getColumn(1);
    CHECK_THAT(x[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(x[1], WithinAbs(3.0, 0.01));
    CHECK_THAT(x[2], WithinAbs(5.0, 0.01));
    CHECK_THAT(y[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(y[1], WithinAbs(4.0, 0.01));
    CHECK_THAT(y[2], WithinAbs(6.0, 0.01));
}

TEST_CASE("point_xy preset expansion builds PointData x/y columns over TimeFrame rows",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("frame"), createTimeFrameFromTimes({0, 1, 2}), true));
    auto points = createPointData({
            {0, Point2D<float>{1.0f, 2.0f}},
            {1, Point2D<float>{3.0f, 4.0f}},
            {2, Point2D<float>{5.0f, 6.0f}},
    });
    dm.setData<PointData>("Nose", points, TimeKey("frame"));

    auto registry = createBuiltInColumnRecipePresetRegistry();
    auto expansion = requireValue(registry.expand(
            "point_xy",
            ColumnRecipePresetArgs{
                    .source_key = "Nose",
                    .name_prefix = "nose"}));

    TensorDesignSpec spec;
    spec.tensor_key = "point_features";
    spec.row_time_key = "frame";
    spec.row_type = DesignRowType::TimeFrame;
    spec.columns = std::move(expansion.columns);

    auto const built = requireValue(buildTensorFromDesignJson(dm, serializeDesignJson(spec)));
    REQUIRE(built.numRows() == 3);
    REQUIRE(built.numColumns() == 2);

    auto const x = built.getColumn(0);
    auto const y = built.getColumn(1);
    REQUIRE(x.size() == 3);
    REQUIRE(y.size() == 3);
    CHECK_THAT(x[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(x[1], WithinAbs(3.0, 0.01));
    CHECK_THAT(x[2], WithinAbs(5.0, 0.01));
    CHECK_THAT(y[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(y[1], WithinAbs(4.0, 0.01));
    CHECK_THAT(y[2], WithinAbs(6.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson handles stitched analog_sample at interval_start JSON",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 12);
    auto analog = createLinearAnalog(12);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createOverlappingIntervalSeries({{2, 4}, {7, 8}, {9, 10}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const saved_design_json = R"({
        "tensor_key": "onset_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "preset": "analog_sample",
                "row_modifier": "interval_start",
                "parameters": {
                    "output_name": "signal_at_onset",
                    "source_key": "signal"
                }
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(saved_design_json));
    REQUIRE(parsed.columns.size() == 1);
    auto const & saved = parsed.columns.front();
    CHECK(saved.column_name == "signal_at_onset");
    CHECK(saved.source_key == "signal");
    CHECK(saved.row_pipeline_json == "{\"steps\": [{\"step_id\": \"interval_start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}]}");
    CHECK(saved.pipeline_json == "{\"steps\": []}");

    auto const built = requireValue(buildTensorFromDesignJson(dm, saved_design_json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 1);

    auto const values = built.getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(7.0, 0.01));
    CHECK_THAT(values[2], WithinAbs(9.0, 0.01));
}

TEST_CASE("mean_value preset expansion builds tensor from expanded JSON",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 10);
    auto analog = createLinearAnalog(10);
    dm.setData<AnalogTimeSeries>("Curvature", analog, TimeKey("time"));
    auto intervals = createOverlappingIntervalSeries({{0, 3}, {4, 6}});
    dm.setData<DigitalIntervalSeries>("Contact", intervals, TimeKey("time"));

    auto registry = createBuiltInColumnRecipePresetRegistry();
    auto expansion = requireValue(registry.expand(
            "mean_value",
            ColumnRecipePresetArgs{
                    .output_name = "mean_curvature",
                    .source_key = "Curvature"}));

    TensorDesignSpec spec;
    spec.tensor_key = "contact_features";
    spec.row_source_key = "Contact";
    spec.row_type = DesignRowType::Interval;
    spec.columns = std::move(expansion.columns);

    auto const built = requireValue(buildTensorFromDesignJson(dm, serializeDesignJson(spec)));
    REQUIRE(built.numRows() == 2);
    REQUIRE(built.numColumns() == 1);

    auto const mean = built.getColumn(0);
    REQUIRE(mean.size() == 2);
    CHECK_THAT(mean[0], WithinAbs(1.5, 0.01));
    CHECK_THAT(mean[1], WithinAbs(5.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson leaves NaN for missing TimeFrame samples",
          "[TensorDesign][Phase9a]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("frame"), createTimeFrameFromTimes({0, 1, 2, 3, 4}), true));
    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{10.0f, 30.0f},
            std::vector<TimeFrameIndex>{TimeFrameIndex(1), TimeFrameIndex(3)});
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("frame"));

    std::string const json = R"({
        "tensor_key": "sparse_features",
        "row_source": {
            "time_key": "frame",
            "row_type": "timeframe"
        },
        "columns": [
            {
                "name": "signal_value",
                "source_key": "signal",
                "pipeline_json": "{\"steps\": []}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    auto const values = built.getColumn(0);
    REQUIRE(values.size() == 5);
    CHECK(std::isnan(values[0]));
    CHECK_THAT(values[1], WithinAbs(10.0, 0.01));
    CHECK(std::isnan(values[2]));
    CHECK_THAT(values[3], WithinAbs(30.0, 0.01));
    CHECK(std::isnan(values[4]));
}

TEST_CASE("buildTensorFromDesignJson samples analog source from DigitalEventSeries row_pipeline_json",
          "[TensorDesign][Phase6]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 12);
    auto analog = createLinearAnalog(12);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createOverlappingIntervalSeries({{2, 4}, {7, 8}, {9, 10}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "offset_features",
        "row_source": {
            "data_key": "intervals",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "signal_plus_two",
                "source_key": "signal",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}, {\"step_id\": \"shift\", \"transform_name\": \"ShiftDigitalEventSeries\", \"parameters\": {\"offset\": 2}}]}",
                "pipeline_json": "{\"steps\": []}"
            },
            {
                "name": "signal_no_offset",
                "source_key": "signal",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}]}",
                "pipeline_json": "{\"steps\": []}"
            },
            {
                "name": "signal_out_of_range",
                "source_key": "signal",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}, {\"step_id\": \"shift\", \"transform_name\": \"ShiftDigitalEventSeries\", \"parameters\": {\"offset\": 20}}]}",
                "pipeline_json": "{\"steps\": []}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    REQUIRE(built.numRows() == intervals->size());
    REQUIRE(built.numColumns() == 3);

    auto const plus_two = built.getColumn(0);
    auto const no_offset = built.getColumn(1);
    auto const out_of_range = built.getColumn(2);
    CHECK_THAT(plus_two[0], WithinAbs(4.0, 0.01));
    CHECK_THAT(plus_two[1], WithinAbs(9.0, 0.01));
    CHECK_THAT(plus_two[2], WithinAbs(11.0, 0.01));
    CHECK_THAT(no_offset[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(no_offset[1], WithinAbs(7.0, 0.01));
    CHECK_THAT(no_offset[2], WithinAbs(9.0, 0.01));
    CHECK(std::isnan(out_of_range[0]));
    CHECK(std::isnan(out_of_range[1]));
    CHECK(std::isnan(out_of_range[2]));
}

TEST_CASE("buildTensor fails when columns are empty", "[TensorDesign]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 5);
    auto intervals = createIntervalSeries({{0, 5}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    TensorDesignSpec spec;
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;

    REQUIRE_FALSE(buildTensor(dm, spec).has_value());
}

TEST_CASE("buildTensor rejects ordinal row type", "[TensorDesign]") {
    DataManager dm;

    TensorDesignSpec spec;
    spec.row_source_key = "signal";
    spec.row_type = DesignRowType::Ordinal;
    spec.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
    });

    REQUIRE_FALSE(buildTensor(dm, spec).has_value());
}

TEST_CASE("populateDataManager requires tensor_key", "[TensorDesign]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 20);
    auto analog = createLinearAnalog(20);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 5}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    TensorDesignSpec spec;
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
    });

    REQUIRE_FALSE(populateDataManager(dm, spec));
}

TEST_CASE("populateDataManager registers tensor in DataManager", "[TensorDesign]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 20);
    auto analog = createLinearAnalog(20);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 5}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    TensorDesignSpec spec;
    spec.tensor_key = "designed";
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
    });

    REQUIRE(populateDataManager(dm, spec));
    auto const tensor = dm.getData<TensorData>("designed");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == 1);
    REQUIRE(dm.getTimeKey("designed").str() == "time");
}

TEST_CASE("resolveOutputTimeKey prefers row source TimeKey over missing default", "[TensorDesign]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 20);
    auto analog = createLinearAnalog(20);
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("time"));
    auto intervals = createIntervalSeries({{0, 5}});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    TensorDesignSpec spec;
    spec.tensor_key = "designed";
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;

    auto const resolved = resolveOutputTimeKey(dm, spec);
    REQUIRE(resolved.has_value());
    REQUIRE(resolved->str() == "time");
}

TEST_CASE("populateDataManager cross-timeframe row and column sources", "[TensorDesign]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(1000), true));
    REQUIRE(dm.setTime(TimeKey("master"), createIdentityTimeFrameForMax(1000), true));

    auto intervals = createIntervalSeries({{100, 120}, {200, 230}});
    auto contacts = createIntervalSeries({{100, 120}, {200, 230}});
    auto spikes = createEventSeries({95, 105, 112, 190, 205, 220});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));
    dm.setData<DigitalIntervalSeries>("contacts", contacts, TimeKey("time"));
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("master"));

    TensorDesignSpec spec;
    spec.tensor_key = "cross_tf_features";
    spec.row_source_key = "intervals";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "early_spike_count",
            .source_key = "spikes",
            .pipeline_json =
                    R"({"steps": [{"step_id": "normalize", "transform_name": "NormalizeDigitalEventSeriesRelative", "parameters": {"alignment_time": 0}, "param_bindings": {"alignment_time": "row_alignment_time"}}], "range_reduction": {"reduction_name": "EventCountInWindow", "parameters": {"window_start": 0.0, "window_end": 15.0}}})",
            .pipeline_value_bindings = {{
                    .source_key = "contacts",
                    .source_pipeline_json =
                            R"({"steps": [{"step_id": "interval_start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}]})",
                    .store_key = "row_alignment_time",
            }},
    });

    REQUIRE(populateDataManager(dm, spec));
    auto const tensor = dm.getData<TensorData>("cross_tf_features");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == intervals->size());
    REQUIRE(dm.getTimeKey("cross_tf_features").str() == "time");

    auto const values = tensor->getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
}

TEST_CASE("populateDataManager cross-timeframe event_presence on master spikes", "[TensorDesign]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(1000), true));
    REQUIRE(dm.setTime(TimeKey("master"), createIdentityTimeFrameForMax(1000), true));

    auto intervals = createIntervalSeries({{100, 120}, {200, 230}});
    auto spikes = createEventSeries({105, 205});
    dm.setData<DigitalIntervalSeries>("contact_0", intervals, TimeKey("time"));
    dm.setData<DigitalEventSeries>("spikes_1", spikes, TimeKey("master"));

    TensorDesignSpec spec;
    spec.tensor_key = "presence_features";
    spec.row_source_key = "contact_0";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back({
            .column_name = "spike_presence",
            .source_key = "spikes_1",
            .pipeline_json =
                    R"({"steps": [], "range_reduction": {"reduction_name": "EventPresence"}})",
    });

    REQUIRE(populateDataManager(dm, spec));
    auto const tensor = dm.getData<TensorData>("presence_features");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == intervals->size());
    REQUIRE(dm.getTimeKey("presence_features").str() == "time");

    auto const values = tensor->getColumn(0);
    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(1.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
}

TEST_CASE("setData rejects unknown TimeKey without orphan data key", "[TensorDesign][DataManager]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 10);
    auto analog = createLinearAnalog(10);

    dm.setData<AnalogTimeSeries>("orphan_signal", analog, TimeKey("missing"));

    REQUIRE(dm.getData<AnalogTimeSeries>("orphan_signal") == nullptr);
    REQUIRE(dm.getTimeKey("orphan_signal").empty());
}

TEST_CASE("serializeDesignJson round-trips through parseDesignJson", "[TensorDesign]") {
    std::string const row_pipeline_json =
            R"({"steps": [{"transform_name": "IntervalToEvent", "parameters": {"point": "start"}}]})";
    TensorDesignSpec original;
    original.tensor_key = "features";
    original.output_time_key = "time";
    original.row_source_key = "intervals";
    original.row_type = DesignRowType::Interval;
    original.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = row_pipeline_json,
    });
    original.columns.push_back({
            .column_name = "contact_duration",
            .interval_property = IntervalProperty::Duration,
    });

    auto const json = serializeDesignJson(original);
    auto const roundtrip = requireValue(parseDesignJson(json));
    REQUIRE(roundtrip.tensor_key == original.tensor_key);
    REQUIRE(roundtrip.output_time_key == original.output_time_key);
    REQUIRE(roundtrip.row_source_key == original.row_source_key);
    REQUIRE(roundtrip.row_type == original.row_type);
    REQUIRE(roundtrip.columns.size() == 2);
    REQUIRE(roundtrip.columns[0].column_name == original.columns[0].column_name);
    REQUIRE(roundtrip.columns[0].row_pipeline_json == row_pipeline_json);
    REQUIRE(roundtrip.columns[1].column_name == original.columns[1].column_name);
    REQUIRE(roundtrip.columns[1].row_pipeline_json.empty());
    REQUIRE(roundtrip.columns[1].interval_property == IntervalProperty::Duration);
}

TEST_CASE("serializeDesignJson omits empty row_pipeline_json", "[TensorDesign][Phase2]") {
    TensorDesignSpec original;
    original.tensor_key = "features";
    original.row_source_key = "intervals";
    original.row_type = DesignRowType::Interval;
    original.columns.push_back({
            .column_name = "mean_signal",
            .source_key = "signal",
            .pipeline_json = kMeanValuePipelineJson,
    });

    auto const json = serializeDesignJson(original);
    REQUIRE(json.find("row_pipeline_json") == std::string::npos);

    auto const roundtrip = requireValue(parseDesignJson(json));
    REQUIRE(roundtrip.columns.size() == 1);
    REQUIRE(roundtrip.columns[0].row_pipeline_json.empty());
}

TEST_CASE("serializeDesignJson round-trips TimeFrame row source", "[TensorDesign][Phase9a]") {
    TensorDesignSpec original;
    original.tensor_key = "frame_features";
    original.row_time_key = "frame";
    original.row_type = DesignRowType::TimeFrame;
    original.columns.push_back({
            .column_name = "signal_value",
            .source_key = "signal",
            .pipeline_json = R"({"steps": []})",
    });

    auto const json = serializeDesignJson(original);
    REQUIRE(json.find("time_key") != std::string::npos);
    REQUIRE(json.find("data_key") == std::string::npos);

    auto const roundtrip = requireValue(parseDesignJson(json));
    REQUIRE(roundtrip.row_type == DesignRowType::TimeFrame);
    REQUIRE(roundtrip.row_time_key == "frame");
    REQUIRE(roundtrip.row_source_key.empty());
}

TEST_CASE("parseDesignJson parses pipeline_value_bindings", "[TensorDesign][Phase5]") {
    std::string const json = R"({
        "tensor_key": "features",
        "row_source": {"data_key": "intervals", "row_type": "interval"},
        "columns": [
            {
                "name": "relative_spikes",
                "source_key": "spikes",
                "pipeline_value_bindings": [
                    {
                        "source_key": "contacts",
                        "source_pipeline_json": "{\"steps\": [{\"step_id\": \"start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}]}",
                        "store_key": "row_alignment_time"
                    }
                ],
                "pipeline_json": "{\"steps\": []}"
            }
        ]
    })";

    auto const parsed = requireValue(parseDesignJson(json));
    REQUIRE(parsed.columns.size() == 1);
    REQUIRE(parsed.columns[0].pipeline_value_bindings.size() == 1);
    auto const & binding = parsed.columns[0].pipeline_value_bindings[0];
    REQUIRE(binding.source_key == "contacts");
    REQUIRE(binding.store_key == "row_alignment_time");
    REQUIRE(binding.source_pipeline_json.find("IntervalToEvent") != std::string::npos);
}

TEST_CASE("buildTensorFromDesignJson applies derived pipeline_value_bindings",
          "[TensorDesign][Phase5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);

    auto intervals = createIntervalSeries({{100, 120}, {200, 230}});
    auto contacts = createIntervalSeries({{100, 120}, {200, 230}});
    auto spikes = createEventSeries({95, 105, 112, 190, 205, 220});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));
    dm.setData<DigitalIntervalSeries>("contacts", contacts, TimeKey("time"));
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "features",
        "row_source": {"data_key": "intervals", "row_type": "interval"},
        "columns": [
            {
                "name": "relative_spikes",
                "source_key": "spikes",
                "pipeline_value_bindings": [
                    {
                        "source_key": "contacts",
                        "source_pipeline_json": "{\"steps\": [{\"step_id\": \"start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}]}",
                        "store_key": "row_alignment_time"
                    }
                ],
                "pipeline_json": "{\"steps\": [{\"step_id\": \"normalize\", \"transform_name\": \"NormalizeDigitalEventSeriesRelative\", \"parameters\": {\"alignment_time\": 0}, \"param_bindings\": {\"alignment_time\": \"row_alignment_time\"}}], \"range_reduction\": {\"reduction_name\": \"EventCountInWindow\", \"parameters\": {\"window_start\": 0.0, \"window_end\": 15.0}}}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    auto const values = built.getColumn(0);

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
}

TEST_CASE("buildTensorFromDesignJson handles stitched trial_relative_event_count at interval_start JSON",
          "[TensorDesign][presets][Phase9c]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);

    auto intervals = createIntervalSeries({{100, 120}, {200, 230}});
    auto contacts = createIntervalSeries({{100, 120}, {200, 230}});
    auto spikes = createEventSeries({95, 105, 112, 190, 205, 220});
    dm.setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));
    dm.setData<DigitalIntervalSeries>("contacts", contacts, TimeKey("time"));
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("time"));

    std::string const json = R"({
        "tensor_key": "features",
        "row_source": {"data_key": "intervals", "row_type": "interval"},
        "columns": [
            {
                "preset": "trial_relative_event_count",
                "row_modifier": "bind_interval_start",
                "parameters": {
                    "output_name": "relative_spikes",
                    "source_key": "spikes",
                    "binding_source_key": "contacts",
                    "store_key": "row_alignment_time",
                    "window_start": 0.0,
                    "window_end": 15.0
                }
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));
    auto const values = built.getColumn(0);

    REQUIRE(values.size() == intervals->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));
}

TEST_CASE("serializeDesignJson round-trips pipeline_value_bindings", "[TensorDesign][Phase5]") {
    TensorDesignSpec original;
    original.tensor_key = "features";
    original.row_source_key = "intervals";
    original.row_type = DesignRowType::Interval;
    Neuralyzer::TensorBuilders::ColumnRecipe recipe;
    recipe.column_name = "relative_spikes";
    recipe.source_key = "spikes";
    recipe.pipeline_json = R"({"steps": []})";
    recipe.pipeline_value_bindings.push_back(Neuralyzer::TensorBuilders::PipelineValueBindingRecipe{
            .source_key = "contacts",
            .source_pipeline_json = R"({"steps": [{"step_id": "start", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}]})",
            .store_key = "row_alignment_time"});
    original.columns.push_back(std::move(recipe));

    auto const json = serializeDesignJson(original);
    REQUIRE(json.find("pipeline_value_bindings") != std::string::npos);

    auto const roundtrip = requireValue(parseDesignJson(json));
    REQUIRE(roundtrip.columns.size() == 1);
    REQUIRE(roundtrip.columns[0].pipeline_value_bindings.size() == 1);
    REQUIRE(roundtrip.columns[0].pipeline_value_bindings[0].source_key == "contacts");
    REQUIRE(roundtrip.columns[0].pipeline_value_bindings[0].store_key == "row_alignment_time");
    REQUIRE(roundtrip.columns[0].pipeline_value_bindings[0].source_pipeline_json.find("IntervalToEvent") != std::string::npos);
}

// =============================================================================
// Lazy TensorColumnBuilders ContainerEntity Binding & Overlay Evaluation
// =============================================================================

namespace {

std::shared_ptr<AnalogTimeSeries> createConstantAnalog(
        std::size_t num_samples,
        float constant_value) {
    std::vector<float> data(num_samples, constant_value);
    std::vector<TimeFrameIndex> times;
    times.reserve(num_samples);
    for (std::size_t i = 0; i < num_samples; ++i) {
        times.emplace_back(static_cast<int64_t>(i));
    }
    return std::make_shared<AnalogTimeSeries>(std::move(data), std::move(times));
}

}// namespace

TEST_CASE("Lazy analog offset column survives upstream container rename",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<AnalogTimeSeries>("signal", createLinearAnalog(20), TimeKey("time"));

    EntityId const signal_id = dm.resolveDataKey("signal");
    REQUIRE(signal_id.isValid());

    std::vector<TimeFrameIndex> const row_times{
            TimeFrameIndex{0}, TimeFrameIndex{5}, TimeFrameIndex{10}};
    auto provider = Neuralyzer::TensorBuilders::buildAnalogSampleAtOffsetProvider(
            dm, "signal", row_times, /*offset=*/2);
    REQUIRE(provider.has_value());

    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{.name = "sig_plus_2", .provider = std::move(*provider), .cache = {}});
    auto tensor = TensorData::createFromLazyColumns(
            row_times.size(), std::move(cols), RowDescriptor::ordinal(row_times.size()));

    // Rename upstream container BEFORE lazy materialization
    REQUIRE(dm.getEntityRegistry()->renameContainer(
            signal_id, "signal_renamed", NotifyObservers::Yes));
    REQUIRE_FALSE(dm.hasData("signal"));
    REQUIRE(dm.hasData("signal_renamed"));

    auto const values = tensor.getColumn(0);
    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(2.0, 1e-4));
    CHECK_THAT(values[1], WithinAbs(7.0, 1e-4));
    CHECK_THAT(values[2], WithinAbs(12.0, 1e-4));
}

TEST_CASE("Lazy timestamp pipeline columns survive upstream container rename",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<AnalogTimeSeries>("trace", createLinearAnalog(20), TimeKey("time"));
    dm.setData<DigitalEventSeries>("triggers", createEventSeries({2, 6, 10}), TimeKey("time"));

    auto kb = PointData::builder();
    kb.append(TimeFrameIndex{2}, Point2D<float>{20.0f, 1.0f});
    kb.append(TimeFrameIndex{6}, Point2D<float>{60.0f, 2.0f});
    kb.append(TimeFrameIndex{10}, Point2D<float>{100.0f, 3.0f});
    auto keypoints = std::move(kb).build();
    dm.setData<PointData>("keypoints", keypoints, TimeKey("time"));

    EntityId const trace_id = dm.resolveDataKey("trace");
    EntityId const keypoints_id = dm.resolveDataKey("keypoints");
    REQUIRE(trace_id.isValid());
    REQUIRE(keypoints_id.isValid());

    std::string const json = R"({
        "row_source": {
            "data_key": "triggers",
            "row_type": "timestamp"
        },
        "columns": [
            {
                "name": "raw_trace",
                "source_key": "trace",
                "pipeline_json": ""
            },
            {
                "name": "keypoint_x",
                "source_key": "keypoints",
                "pipeline_json": "{\"steps\": [{\"step_id\": \"x\", \"transform_name\": \"PointCoordinate\", \"parameters\": {\"coordinate\": \"X\"}}]}"
            }
        ]
    })";

    auto const built = requireValue(buildTensorFromDesignJson(dm, json));

    // Rename BOTH upstream containers BEFORE lazy materialization
    REQUIRE(dm.getEntityRegistry()->renameContainer(
            trace_id, "trace_renamed", NotifyObservers::Yes));
    REQUIRE(dm.getEntityRegistry()->renameContainer(
            keypoints_id, "keypoints_renamed", NotifyObservers::Yes));

    auto const raw_col = built.getColumn(0);
    auto const kp_x_col = built.getColumn(1);
    REQUIRE(raw_col.size() == 3);
    REQUIRE(kp_x_col.size() == 3);
    CHECK_THAT(raw_col[0], WithinAbs(2.0, 1e-4));
    CHECK_THAT(raw_col[1], WithinAbs(6.0, 1e-4));
    CHECK_THAT(raw_col[2], WithinAbs(10.0, 1e-4));
    CHECK_THAT(kp_x_col[0], WithinAbs(20.0, 1e-4));
    CHECK_THAT(kp_x_col[1], WithinAbs(60.0, 1e-4));
    CHECK_THAT(kp_x_col[2], WithinAbs(100.0, 1e-4));
}

TEST_CASE("Lazy interval-gather column survives upstream container rename",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<DigitalIntervalSeries>(
            "contacts", createIntervalSeries({{0, 4}, {6, 9}}), TimeKey("time"));
    dm.setData<AnalogTimeSeries>("curvature", createLinearAnalog(20), TimeKey("time"));

    EntityId const curvature_id = dm.resolveDataKey("curvature");
    REQUIRE(curvature_id.isValid());

    TensorDesignSpec spec;
    spec.row_source_key = "contacts";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back(Neuralyzer::TensorBuilders::ColumnRecipe{
            .column_name = "mean_curvature",
            .source_key = "curvature",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = {},
            .interval_property = std::nullopt,
            .pipeline_value_bindings = {}});

    auto const built = requireValue(buildTensor(dm, spec));

    // Rename upstream container BEFORE lazy materialization
    REQUIRE(dm.getEntityRegistry()->renameContainer(
            curvature_id, "whisker_curvature", NotifyObservers::Yes));

    auto const col = built.getColumn(0);
    REQUIRE(col.size() == 2);
    CHECK_THAT(col[0], WithinAbs(2.0, 1e-4));// mean of [0, 1, 2, 3, 4]
    CHECK_THAT(col[1], WithinAbs(7.5, 1e-4));// mean of [6, 7, 8, 9]
}

TEST_CASE("Lazy column stays bound to original ContainerEntity when old key name is reused",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<DigitalIntervalSeries>(
            "contacts", createIntervalSeries({{0, 4}, {6, 9}}), TimeKey("time"));
    dm.setData<AnalogTimeSeries>("curvature", createConstantAnalog(20, 10.0f), TimeKey("time"));

    EntityId const original_curvature_id = dm.resolveDataKey("curvature");
    REQUIRE(original_curvature_id.isValid());

    TensorDesignSpec spec;
    spec.row_source_key = "contacts";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back(Neuralyzer::TensorBuilders::ColumnRecipe{
            .column_name = "mean_curvature",
            .source_key = "curvature",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = {},
            .interval_property = std::nullopt,
            .pipeline_value_bindings = {}});

    auto const built = requireValue(buildTensor(dm, spec));

    // Rename original ContainerEntity away from "curvature", then register an
    // unrelated container under the vacated name "curvature".
    REQUIRE(dm.getEntityRegistry()->renameContainer(
            original_curvature_id, "whisker_curvature", NotifyObservers::Yes));
    dm.setData<AnalogTimeSeries>("curvature", createConstantAnalog(20, 999.0f), TimeKey("time"));
    REQUIRE(dm.resolveDataKey("curvature") != original_curvature_id);

    // Must read 10.0f from original_curvature_id, NOT 999.0f from the new "curvature" squatter!
    auto const col = built.getColumn(0);
    REQUIRE(col.size() == 2);
    CHECK_THAT(col[0], WithinAbs(10.0, 1e-4));
    CHECK_THAT(col[1], WithinAbs(10.0, 1e-4));
}

TEST_CASE("Mixed interval_property and data columns invalidate and re-materialize after rename",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<DigitalIntervalSeries>(
            "contacts", createIntervalSeries({{0, 4}, {10, 14}}), TimeKey("time"));
    auto spikes = createEventSeries({1, 11});
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("time"));

    EntityId const spikes_id = dm.resolveDataKey("spikes");
    REQUIRE(spikes_id.isValid());

    TensorDesignSpec spec;
    spec.row_source_key = "contacts";
    spec.row_type = DesignRowType::Interval;
    // Column 0 has no source_key (interval_property); Column 1 depends on spikes_id.
    spec.columns.push_back(Neuralyzer::TensorBuilders::ColumnRecipe{
            .column_name = "duration",
            .source_key = "",
            .pipeline_json = {},
            .row_pipeline_json = {},
            .interval_property = IntervalProperty::Duration,
            .pipeline_value_bindings = {}});
    spec.columns.push_back(Neuralyzer::TensorBuilders::ColumnRecipe{
            .column_name = "spike_count",
            .source_key = "spikes",
            .pipeline_json = R"({"steps": [], "range_reduction": {"reduction_name": "EventCount"}})",
            .row_pipeline_json = {},
            .interval_property = std::nullopt,
            .pipeline_value_bindings = {}});

    auto built = requireValue(buildTensor(dm, spec));

    // Materialize initial cache: 1 spike in [0, 4], 1 spike in [10, 14]
    REQUIRE_THAT(built.getColumn(0)[0], WithinAbs(4.0, 1e-4));
    REQUIRE_THAT(built.getColumn(1)[0], WithinAbs(1.0, 1e-4));
    REQUIRE_THAT(built.getColumn(1)[1], WithinAbs(1.0, 1e-4));

    // Rename source container, then add an event in place (firing observers on spikes_id)
    REQUIRE(dm.getEntityRegistry()->renameContainer(
            spikes_id, "unit_01_spikes", NotifyObservers::Yes));
    spikes->addEvent(ClockTicks{2});

    // Column 1 must have been invalidated (not Column 0!) and must re-materialize from spikes_id
    auto const updated_col1 = built.getColumn(1);
    REQUIRE(updated_col1.size() == 2);
    CHECK_THAT(updated_col1[0], WithinAbs(2.0, 1e-4));
    CHECK_THAT(updated_col1[1], WithinAbs(1.0, 1e-4));
}

TEST_CASE("populateDataManager lazy tensor survives move, rename, invalidation, and deletion",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<DigitalIntervalSeries>(
            "contacts", createIntervalSeries({{0, 4}, {10, 14}}), TimeKey("time"));
    auto spikes = createEventSeries({1, 11});
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("time"));
    EntityId const spikes_id = dm.resolveDataKey("spikes");

    TensorDesignSpec spec;
    spec.tensor_key = "hosted_lazy";
    spec.output_time_key = "time";
    spec.row_source_key = "contacts";
    spec.row_type = DesignRowType::Interval;
    spec.columns.push_back(Neuralyzer::TensorBuilders::ColumnRecipe{
            .column_name = "spike_count",
            .source_key = "spikes",
            .pipeline_json = R"({"steps": [], "range_reduction": {"reduction_name": "EventCount"}})",
            .row_pipeline_json = {},
            .interval_property = std::nullopt,
            .pipeline_value_bindings = {}});

    REQUIRE(populateDataManager(dm, spec));
    auto hosted = dm.getData<TensorData>("hosted_lazy");
    REQUIRE(hosted != nullptr);
    REQUIRE_THAT(hosted->getColumn(0)[0], WithinAbs(1.0, 1e-4));

    int notify_count = 0;
    (void) hosted->addObserver([&notify_count]() { ++notify_count; });

    REQUIRE(dm.getEntityRegistry()->renameContainer(
            spikes_id, "renamed_spikes", NotifyObservers::Yes));
    spikes->addEvent(ClockTicks{3});
    CHECK(notify_count == 1);
    CHECK_THAT(hosted->getColumn(0)[0], WithinAbs(2.0, 1e-4));

    // Drop our local shared_ptr and delete from DataManager -> ~TensorData() must unregister cleanly
    hosted.reset();
    REQUIRE(dm.deleteData("hosted_lazy"));
    spikes->addEvent(ClockTicks{4});// Must not touch destroyed TensorData
    CHECK(notify_count == 1);
}

TEST_CASE("buildProviderFromRecipe evaluates against OverlayPayloadProvider without DataManager lookup",
          "[TensorDesign][RenameData][Step2_5]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    auto const intervals = createIntervalSeries({{0, 4}, {6, 9}});
    dm.setData<DigitalIntervalSeries>("contacts", intervals, TimeKey("time"));
    dm.setData<AnalogTimeSeries>("curvature", createConstantAnalog(20, 10.0f), TimeKey("time"));
    EntityId const curvature_id = dm.resolveDataKey("curvature");

    auto perturbed = createConstantAnalog(20, 77.0f);
    perturbed->setTimeFrame(dm.getTime(TimeKey("time")));

    OverlayPayloadProvider overlay(&dm);
    overlay.putPayload(
            VersionedEntityId{.id = curvature_id, .version = 2U},
            DataTypeVariant{perturbed});

    Neuralyzer::TensorBuilders::ColumnRecipe const recipe{
            .column_name = "mean_curvature",
            .source_key = "curvature",
            .pipeline_json = kMeanValuePipelineJson,
            .row_pipeline_json = {},
            .interval_property = std::nullopt,
            .pipeline_value_bindings = {}};

    auto provider = Neuralyzer::TensorBuilders::buildProviderFromRecipe(
            overlay, *dm.getEntityRegistry(), recipe, {}, intervals);
    REQUIRE(provider.has_value());

    REQUIRE(dm.getEntityRegistry()->renameContainer(
            curvature_id, "whisker_curvature", NotifyObservers::Yes));

    auto const overlay_col = (*provider)();
    REQUIRE(overlay_col.size() == 2);
    CHECK_THAT(overlay_col[0], WithinAbs(77.0, 1e-4));
    CHECK_THAT(overlay_col[1], WithinAbs(77.0, 1e-4));
    CHECK_THAT(requireValue(dm.getData<AnalogTimeSeries>(curvature_id)->getAtTime(ClockTicks{0})),
               WithinAbs(10.0, 1e-4));
}

TEST_CASE("resolveEntityClockTicks is container-authoritative across clock and element-timestamp overlays",
          "[TensorDesign][Entity][Overlay]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("camera_clk"), createTimeFrameFromTimes({0, 60, 120, 180, 240}), true));
    EntityId const camera_clock_id = dm.resolveTimeKey(TimeKey("camera_clk"));
    REQUIRE(camera_clock_id.isValid());

    auto pb = PointData::builder();
    pb.append(TimeFrameIndex{2}, Point2D<float>{1.0f, 2.0f});
    pb.append(TimeFrameIndex{3}, Point2D<float>{3.0f, 4.0f});
    auto pts = std::move(pb).build();
    dm.setData<PointData>("pts", pts, TimeKey("camera_clk"));

    auto hosted_pts = dm.getData<PointData>("pts");
    REQUIRE(hosted_pts != nullptr);
    EntityId const pts_container_id = hosted_pts->containerId();
    EntityId const pt_frame2_id = *hosted_pts->getEntityIdsAtTime(ClockTicks{120}).begin();
    EntityId const pt_frame3_id = *hosted_pts->getEntityIdsAtTime(ClockTicks{180}).begin();
    auto * reg = dm.getEntityRegistry();

    // Live element resolves to physical ClockTicks via owning container (frame 2 -> 120 ticks, frame 3 -> 180 ticks)
    REQUIRE(dm.resolveEntityClockTicks(pt_frame2_id) == ClockTicks{120});
    REQUIRE(dm.resolveEntityClockTicks(pt_frame3_id) == ClockTicks{180});

    // ContainerEntity and TimeFrameEntity NEVER masquerade as frame 0 / ClockTicks{0}
    CHECK_FALSE(dm.resolveEntityClockTicks(pts_container_id).has_value());
    CHECK_FALSE(dm.resolveEntityClockTicks(camera_clock_id).has_value());
    CHECK_FALSE(reg->findLiveTimeEntity(pts_container_id).has_value());
    CHECK_FALSE(reg->findLiveTimeEntity(camera_clock_id).has_value());
    auto const container_hist = requireValue(reg->getHistorical(pts_container_id));
    CHECK(container_hist.is_alive);
    CHECK_FALSE(container_hist.time_entity_frame.has_value());

    // 1. Perturbed clock in OverlayPayloadProvider returns perturbed ClockTicks without touching dm
    OverlayPayloadProvider overlay(&dm);
    overlay.putClock(camera_clock_id, createTimeFrameFromTimes({0, 60, 125, 185, 245}));
    CHECK(overlay.resolveEntityClockTicks(pt_frame3_id) == ClockTicks{185});
    CHECK(dm.resolveEntityClockTicks(pt_frame3_id) == ClockTicks{180});

    // 2. Jittered/realigned element timestamps in an overlay container (preserving
    //    the exact same EntityIds) resolve perturbed ClockTicks on the overlay while leaving BOTH dm
    //    and EntityRegistry 100% untouched (0 mutex locks for mutation, 0 new slots)!
    std::size_t const slots_before_overlay = reg->slotCount();
    auto jittered_pts = std::make_shared<PointData>();
    jittered_pts->setTimeFrame(dm.getTime(TimeKey("camera_clk")));
    jittered_pts->addEntryAtTime(
            TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f}, pt_frame2_id, NotifyObservers::No);
    jittered_pts->addEntryAtTime(
            TimeFrameIndex{4}, Point2D<float>{3.0f, 4.0f}, pt_frame3_id, NotifyObservers::No);
    OverlayPayloadProvider jitter_elem_overlay(&dm);
    jitter_elem_overlay.putPayload(
            VersionedEntityId{.id = pts_container_id, .version = hosted_pts->version() + 1U},
            DataTypeVariant{jittered_pts});
    CHECK(jitter_elem_overlay.resolveEntityClockTicks(pt_frame2_id) == ClockTicks{60}); // frame 1 -> 60
    CHECK(jitter_elem_overlay.resolveEntityClockTicks(pt_frame3_id) == ClockTicks{240});// frame 4 -> 240
    CHECK(dm.resolveEntityClockTicks(pt_frame2_id) == ClockTicks{120});                 // dm untouched!
    CHECK(dm.resolveEntityClockTicks(pt_frame3_id) == ClockTicks{180});                 // dm untouched!
    CHECK(reg->slotCount() == slots_before_overlay);

    // Tombstoned element returns nullopt on all live APIs, while explicit getHistorical retains origin
    REQUIRE(hosted_pts->clearByEntityIdsWithReceipt({pt_frame2_id}, NotifyObservers::No).removed_count == 1);
    CHECK_FALSE(reg->findLiveOwnerKeyId(pt_frame2_id).has_value());
    CHECK_FALSE(reg->getSlotIfAlive(pt_frame2_id).has_value());
    CHECK_FALSE(reg->findLiveOwnership(pt_frame2_id).has_value());
    CHECK_FALSE(dm.resolveEntityClockTicks(pt_frame2_id).has_value());

    auto const dead_hist = requireValue(reg->getHistorical(pt_frame2_id));
    CHECK_FALSE(dead_hist.is_alive);
    CHECK_FALSE(dead_hist.time_entity_frame.has_value());
    CHECK(dead_hist.owner_container_id == pts_container_id);
    CHECK(dead_hist.clock_entity_id == camera_clock_id);
}

TEST_CASE("TensorDesign - buildTensor skips OpNode when unbound while populateDataManager commits slot-indexed OpNode",
          "[TensorDesign][Provenance][Entity]") {
    using namespace Neuralyzer::Entity::Lineage;

    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("session_clk"), createIdentityTimeFrameForMax(100)));

    auto contact = createIntervalSeries({{10, 20}, {40, 50}, {70, 80}});
    dm.setData<DigitalIntervalSeries>("Contact", contact, TimeKey("session_clk"));

    auto curvature = createLinearAnalog(100);
    dm.setData<AnalogTimeSeries>("Curvature", curvature, TimeKey("session_clk"));

    auto spikes = createEventSeries({12, 15, 45, 72, 75, 79});
    dm.setData<DigitalEventSeries>("Spikes", spikes, TimeKey("session_clk"));

    TensorDesignSpec spec;
    spec.tensor_key = "contact_table";
    spec.row_type = DesignRowType::Interval;
    spec.row_source_key = "Contact";
    spec.columns.push_back({.column_name = "mean_curv",
                            .source_key = "Curvature",
                            .pipeline_json = kMeanValuePipelineJson});
    spec.columns.push_back({.column_name = "spike_count",
                            .source_key = "Spikes",
                            .pipeline_json = R"({"steps":[],"range_reduction":{"reduction_name":"EventCount"}})"});

    auto * reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);
    REQUIRE(reg->opNodeCount() == 0U);

    // 1. Unbound buildTensor allocates 0 OpNodes
    auto const unbound_tensor = buildTensor(dm, spec);
    REQUIRE(unbound_tensor.has_value());
    if (unbound_tensor.has_value()) {
        CHECK_FALSE(unbound_tensor->containerIdentity().isBound());
    }
    CHECK(reg->opNodeCount() == 0U);

    // 2. Bound populateDataManager registers ContainerOrigin::Derived and commits 1 OpNode
    REQUIRE(populateDataManager(dm, spec));
    REQUIRE(reg->opNodeCount() == 1U);

    EntityId const tensor_cid = dm.resolveDataKey("contact_table");
    EntityId const contact_cid = dm.resolveDataKey("Contact");
    EntityId const curv_cid = dm.resolveDataKey("Curvature");
    EntityId const spikes_cid = dm.resolveDataKey("Spikes");
    REQUIRE(tensor_cid.isValid());
    CHECK(reg->containerOrigin(tensor_cid) == ContainerOrigin::Derived);

    auto const op = reg->findProducerOp(VersionedEntityId{.id = tensor_cid, .version = 0U});
    REQUIRE(op.has_value());
    if (op.has_value()) {
        REQUIRE(op->steps.size() == 1U);
        CHECK(op->steps[0].operation_name == "TensorDesign");

        // Slot 0 = Contact (row_source), Slot 1 = Curvature, Slot 2 = Spikes, plus TimeFrameClock
        REQUIRE(op->inputs.size() == 4U);
        CHECK(op->inputs[0].kind == OpInputKind::DataContainer);
        CHECK(op->inputs[0].source.id == contact_cid);
        CHECK(op->inputs[0].input_slot_idx == 0U);

        CHECK(op->inputs[1].kind == OpInputKind::DataContainer);
        CHECK(op->inputs[1].source.id == curv_cid);
        CHECK(op->inputs[1].input_slot_idx == 1U);

        CHECK(op->inputs[2].kind == OpInputKind::DataContainer);
        CHECK(op->inputs[2].source.id == spikes_cid);
        CHECK(op->inputs[2].input_slot_idx == 2U);

        CHECK(op->inputs[3].kind == OpInputKind::TimeFrameClock);

        REQUIRE(op->outputs.size() == 1U);
        CHECK(op->outputs[0].mapping_input_slot == 0U);
        CHECK(std::holds_alternative<IntervalWindowCoupling>(op->outputs[0].stencil));
    }

    // Row flat-index resolution traverses only slot 0 (Contact intervals), skipping Curvature and Spikes
    auto const roots_row2 = reg->resolveElementToRoots(
            VersionedEntityId{.id = tensor_cid, .version = 0U}, 2U);
    REQUIRE(roots_row2.size() == 1U);
    CHECK(roots_row2[0].first.id == contact_cid);
    CHECK(roots_row2[0].second == 2U);
}

TEST_CASE("Lazy interval-row tensor snapshots row intervals across live mutations and row-source deletion",
          "[TensorDesign][LazyRowSnapshot]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);

    dm.setData<AnalogTimeSeries>("curvature", createLinearAnalog(100), TimeKey("time"));
    auto spikes = createEventSeries({12, 15, 45});
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("time"));

    auto contacts = createIntervalSeries({{10, 20}, {40, 50}});
    dm.setData<DigitalIntervalSeries>("contacts", contacts, TimeKey("time"));
    std::weak_ptr<DigitalIntervalSeries> const weak_contacts = contacts;

    // Mix all three interval-row column forms: interval_property, full-interval gather, and row_pipeline_json
    std::string const design_json = R"({
        "tensor_key": "frozen_row_table",
        "row_source": {
            "data_key": "contacts",
            "row_type": "interval"
        },
        "columns": [
            {
                "name": "duration",
                "interval_property": "duration"
            },
            {
                "name": "spike_count",
                "source_key": "spikes",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"EventCount\"}}"
            },
            {
                "name": "onset_curvature",
                "source_key": "curvature",
                "row_pipeline_json": "{\"steps\": [{\"step_id\": \"start\", \"transform_name\": \"IntervalToEvent\", \"parameters\": {\"point\": \"start\"}}, {\"step_id\": \"win\", \"transform_name\": \"EventToInterval\", \"parameters\": {\"pre_expansion\": 1, \"post_expansion\": 1}}]}",
                "pipeline_json": "{\"steps\": [], \"range_reduction\": {\"reduction_name\": \"MeanValue\"}}"
            }
        ]
    })";

    auto const spec = requireValue(parseDesignJson(design_json));
    std::size_t const slots_before_unbound = dm.getEntityRegistry()->slotCount();
    auto unbound_lazy = requireValue(buildTensor(dm, spec));
    CHECK(dm.getEntityRegistry()->slotCount() == slots_before_unbound);

    REQUIRE(populateDataManager(dm, spec));
    auto hosted = dm.getData<TensorData>("frozen_row_table");
    REQUIRE(hosted != nullptr);
    REQUIRE(hosted->numRows() == 2U);
    REQUIRE(hosted->numColumns() == 3U);

    // 1. Mutate live row-source DigitalIntervalSeries BEFORE first lazy evaluation:
    //    grow from 2 -> 3 intervals; all three columns must evaluate cleanly at 2 rows without throwing.
    (void) contacts->addEvent(ClockTicksInterval{ClockTicks{70}, ClockTicks{85}});
    REQUIRE(contacts->size() == 3U);

    CHECK(unbound_lazy.getColumn(0) == std::vector<float>{10.0f, 10.0f});
    CHECK(unbound_lazy.getColumn(1) == std::vector<float>{2.0f, 1.0f});
    CHECK_THAT(unbound_lazy.getColumn(2)[0], WithinAbs(10.0, 1e-4));
    CHECK_THAT(unbound_lazy.getColumn(2)[1], WithinAbs(40.0, 1e-4));

    CHECK(hosted->getColumn(0) == std::vector<float>{10.0f, 10.0f});
    CHECK(hosted->getColumn(1) == std::vector<float>{2.0f, 1.0f});
    CHECK_THAT(hosted->getColumn(2)[0], WithinAbs(10.0, 1e-4));
    CHECK_THAT(hosted->getColumn(2)[1], WithinAbs(40.0, 1e-4));

    // 2. Shrink live row-source DigitalIntervalSeries to 0 intervals AND mutate spikes in place
    //    (triggering LazyInvalidationRelay on column 1): re-materialization must reflect the new
    //    spike over the frozen 2-row geometry without throwing std::runtime_error.
    (void) contacts->removeIntervals({ClockTicksInterval{ClockTicks{10}, ClockTicks{20}},
                                      ClockTicksInterval{ClockTicks{40}, ClockTicks{50}},
                                      ClockTicksInterval{ClockTicks{70}, ClockTicks{85}}});
    REQUIRE(contacts->size() == 0U);
    spikes->addEvent(ClockTicks{42});

    CHECK(hosted->getColumn(0) == std::vector<float>{10.0f, 10.0f});
    CHECK(hosted->getColumn(1) == std::vector<float>{2.0f, 2.0f});
    auto const flat = hosted->materializeFlat();
    REQUIRE(flat.size() == 6U);

    // 3. Deleting the row source from DataManager releases the live DigitalIntervalSeries
    //    (lazy column closures hold only their detached snapshot, not the live ObserverData object).
    contacts.reset();
    REQUIRE(dm.deleteData("contacts"));
    CHECK(weak_contacts.expired());
}

TEST_CASE("Cross-clock Timestamp, DerivedFromSource, TimeFrame, and sample-time row_pipeline_json sample physical ClockTicks",
          "[TensorDesign][CrossClockTicks]") {
    DataManager dm;

    // 30 Hz camera clock: 4 frames at physical ticks {0, 1000, 2000, 3000}
    auto const camera_tf = std::make_shared<TimeFrame>(
            std::vector<ClockTicks>{ClockTicks{0}, ClockTicks{1000}, ClockTicks{2000}, ClockTicks{3000}});
    REQUIRE(dm.setTime(TimeKey("camera_30hz"), camera_tf, true));

    // 30 kHz ephys clock: 3500 frames at physical ticks {0 .. 3499}, value[k] == float(k)
    REQUIRE(dm.setTime(TimeKey("ephys_30khz"), createIdentityTimeFrameForMax(3500), true));
    dm.setData<AnalogTimeSeries>("ephys", createLinearAnalog(3500), TimeKey("ephys_30khz"));

    // Sparse PointData on 30 kHz clock at physical ticks 1000 and 2000 (produces RaggedAnalogTimeSeries via PointCoordinate)
    auto ephys_pts = createPointData({
            {1000, Point2D<float>{10.5f, 1.0f}},
            {2000, Point2D<float>{20.5f, 2.0f}},
    });
    dm.setData<PointData>("ephys_pts", ephys_pts, TimeKey("ephys_30khz"));

    // Offset 1 Hz slow signal: recording span [500, 2500] with values {50, 150, 250}
    auto const slow_tf = std::make_shared<TimeFrame>(
            std::vector<ClockTicks>{ClockTicks{500}, ClockTicks{1500}, ClockTicks{2500}});
    REQUIRE(dm.setTime(TimeKey("slow_clock"), slow_tf, true));
    auto slow_analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{50.0f, 150.0f, 250.0f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
    dm.setData<AnalogTimeSeries>("slow_signal", slow_analog, TimeKey("slow_clock"));

    constexpr char const * kPointXPipelineJson =
            R"({"steps": [{"step_id": "x", "transform_name": "PointCoordinate", "parameters": {"coordinate": "X"}}]})";

    // 1. RowType::Timestamp on camera_30hz ({0, 1000, 2000, 3000})
    dm.setData<DigitalEventSeries>("cam_events", createEventSeries({0, 1, 2, 3}), TimeKey("camera_30hz"));
    {
        TensorDesignSpec spec;
        spec.row_type = DesignRowType::Timestamp;
        spec.row_source_key = "cam_events";
        spec.columns = {
                {.column_name = "ephys_at_cam", .source_key = "ephys", .pipeline_json = ""},
                {.column_name = "pt_x_at_cam", .source_key = "ephys_pts", .pipeline_json = kPointXPipelineJson},
                {.column_name = "slow_held", .source_key = "slow_signal", .pipeline_json = ""},
        };

        auto const tensor = requireValue(buildTensor(dm, spec));
        REQUIRE(tensor.numRows() == 4U);

        auto const ephys_col = tensor.getColumn(0);
        CHECK_THAT(ephys_col[0], WithinAbs(0.0, 1e-4));
        CHECK_THAT(ephys_col[1], WithinAbs(1000.0, 1e-4));
        CHECK_THAT(ephys_col[2], WithinAbs(2000.0, 1e-4));
        CHECK_THAT(ephys_col[3], WithinAbs(3000.0, 1e-4));

        auto const pt_col = tensor.getColumn(1);
        CHECK(std::isnan(pt_col[0]));
        CHECK_THAT(pt_col[1], WithinAbs(10.5, 1e-4));
        CHECK_THAT(pt_col[2], WithinAbs(20.5, 1e-4));
        CHECK(std::isnan(pt_col[3]));

        // Tick 0 < 500 -> NaN; tick 1000 -> held 50.0 (at 500); tick 2000 -> held 150.0 (at 1500); tick 3000 > 2500 -> NaN
        auto const slow_col = tensor.getColumn(2);
        CHECK(std::isnan(slow_col[0]));
        CHECK_THAT(slow_col[1], WithinAbs(50.0, 1e-4));
        CHECK_THAT(slow_col[2], WithinAbs(150.0, 1e-4));
        CHECK(std::isnan(slow_col[3]));
    }

    // 2. RowType::DerivedFromSource on camera_30hz PointData at frames {1, 2} -> ticks {1000, 2000}
    auto cam_pts = createPointData({
            {1, Point2D<float>{1.0f, 2.0f}},
            {2, Point2D<float>{3.0f, 4.0f}},
    });
    dm.setData<PointData>("cam_pts", cam_pts, TimeKey("camera_30hz"));
    {
        TensorDesignSpec spec;
        spec.row_type = DesignRowType::DerivedFromSource;
        spec.row_source_key = "cam_pts";
        spec.columns = {
                {.column_name = "ephys_at_pts", .source_key = "ephys", .pipeline_json = ""},
                {.column_name = "slow_at_pts", .source_key = "slow_signal", .pipeline_json = ""},
        };

        auto const tensor = requireValue(buildTensor(dm, spec));
        REQUIRE(tensor.numRows() == 2U);
        CHECK_THAT(tensor.getColumn(0)[0], WithinAbs(1000.0, 1e-4));
        CHECK_THAT(tensor.getColumn(0)[1], WithinAbs(2000.0, 1e-4));
        CHECK_THAT(tensor.getColumn(1)[0], WithinAbs(50.0, 1e-4));
        CHECK_THAT(tensor.getColumn(1)[1], WithinAbs(150.0, 1e-4));
    }

    // 3. RowType::TimeFrame on camera_30hz ({0, 1000, 2000, 3000})
    {
        TensorDesignSpec spec;
        spec.row_type = DesignRowType::TimeFrame;
        spec.row_time_key = "camera_30hz";
        spec.columns = {
                {.column_name = "ephys_at_tf", .source_key = "ephys", .pipeline_json = ""},
                {.column_name = "slow_at_tf", .source_key = "slow_signal", .pipeline_json = ""},
        };

        auto const tensor = requireValue(buildTensor(dm, spec));
        REQUIRE(tensor.numRows() == 4U);
        CHECK_THAT(tensor.getColumn(0)[0], WithinAbs(0.0, 1e-4));
        CHECK_THAT(tensor.getColumn(0)[1], WithinAbs(1000.0, 1e-4));
        CHECK_THAT(tensor.getColumn(0)[2], WithinAbs(2000.0, 1e-4));
        CHECK_THAT(tensor.getColumn(0)[3], WithinAbs(3000.0, 1e-4));
        CHECK(std::isnan(tensor.getColumn(1)[0]));
        CHECK_THAT(tensor.getColumn(1)[1], WithinAbs(50.0, 1e-4));
        CHECK_THAT(tensor.getColumn(1)[2], WithinAbs(150.0, 1e-4));
        CHECK(std::isnan(tensor.getColumn(1)[3]));
    }

    // 4. RowType::Interval with IntervalToEvent row_pipeline_json across heterogeneous clocks
    dm.setData<DigitalIntervalSeries>(
            "cam_intervals",
            createOverlappingIntervalSeries({{0, 1}, {1, 2}, {2, 3}, {3, 3}}),
            TimeKey("camera_30hz"));
    {
        TensorDesignSpec spec;
        spec.row_type = DesignRowType::Interval;
        spec.row_source_key = "cam_intervals";
        spec.columns = {
                {.column_name = "slow_at_onset",
                 .source_key = "slow_signal",
                 .pipeline_json = "",
                 .row_pipeline_json = R"({"steps": [{"step_id": "onset", "transform_name": "IntervalToEvent", "parameters": {"point": "start"}}]})"},
        };

        auto const tensor = requireValue(buildTensor(dm, spec));
        REQUIRE(tensor.numRows() == 4U);
        auto const onset_vals = tensor.getColumn(0);
        CHECK(std::isnan(onset_vals[0]));
        CHECK_THAT(onset_vals[1], WithinAbs(50.0, 1e-4));
        CHECK_THAT(onset_vals[2], WithinAbs(150.0, 1e-4));
        CHECK(std::isnan(onset_vals[3]));
    }
}

TEST_CASE("Dynamic EntityId pipeline_value_bindings survive rename, invalidate on binding edits, and default omitted preset store_key",
          "[TensorDesign][PipelineValueBindings]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);

    auto trials = createIntervalSeries({{80, 130}, {180, 240}});
    auto cues = createEventSeries({100, 200});
    auto spikes = createEventSeries({95, 105, 112, 195, 205, 215});
    dm.setData<DigitalIntervalSeries>("trials", trials, TimeKey("time"));
    dm.setData<DigitalEventSeries>("cues", cues, TimeKey("time"));
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("time"));

    // 1. Omitted store_key and binding_source_key in trial_relative_event_count + bind_interval_start JSON
    std::string const omitted_keys_json = R"({
        "tensor_key": "trial_start_counts",
        "row_source": {"data_key": "trials", "row_type": "interval"},
        "columns": [
            {
                "preset": "trial_relative_event_count",
                "row_modifier": "bind_interval_start",
                "parameters": {
                    "output_name": "onset_spikes",
                    "source_key": "spikes",
                    "window_start": 0.0,
                    "window_end": 20.0
                }
            }
        ]
    })";
    auto const preset_tensor = requireValue(buildTensorFromDesignJson(dm, omitted_keys_json));
    // Trial 0 start=80 -> [80, 100]: spike at 95 (1); Trial 1 start=180 -> [180, 200]: spike at 195 (1)
    CHECK(preset_tensor.getColumn(0) == std::vector<float>{1.0f, 1.0f});

    // 2. Dynamic EntityId binding against external "cues" DigitalEventSeries:
    //    RenameData + in-place cue edit invalidates column cache and recomputes with fresh alignment ticks
    std::string const cue_aligned_json = R"({
        "tensor_key": "cue_aligned_counts",
        "row_source": {"data_key": "trials", "row_type": "interval"},
        "columns": [
            {
                "name": "post_cue_spikes",
                "source_key": "spikes",
                "pipeline_json": "{\"steps\": [{\"step_id\": \"norm\", \"transform_name\": \"NormalizeDigitalEventSeriesRelative\", \"parameters\": {\"alignment_time\": 0}, \"param_bindings\": {\"alignment_time\": \"cue_time\"}}], \"range_reduction\": {\"reduction_name\": \"EventCountInWindow\", \"parameters\": {\"window_start\": 0.0, \"window_end\": 15.0}}}",
                "pipeline_value_bindings": [
                    {
                        "source_key": "cues",
                        "store_key": "cue_time"
                    }
                ]
            }
        ]
    })";
    auto const cue_spec = requireValue(parseDesignJson(cue_aligned_json));
    REQUIRE(populateDataManager(dm, cue_spec));
    auto hosted = dm.getData<TensorData>("cue_aligned_counts");
    REQUIRE(hosted != nullptr);

    // Initial cues {100, 200} with half-open [0, 15):
    // row 0 [100, 115) -> {105, 112} (2); row 1 [200, 215) -> {205} (1; 215 is at upper bound)
    CHECK(hosted->getColumn(0) == std::vector<float>{2.0f, 1.0f});

    EntityId const cues_id = dm.resolveDataKey("cues");
    REQUIRE(cues_id.isValid());
    REQUIRE(dm.getEntityRegistry()->renameContainer(cues_id, "cues_renamed", NotifyObservers::Yes));

    // Shift cues in place from {100, 200} -> {90, 220} without touching "spikes"
    auto revised_cues = createEventSeries({90, 220});
    revised_cues->setTimeFrame(dm.getTime(TimeKey("time")));
    auto const rev = dm.reviseDataInPlace(
            cues_id,
            revised_cues,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision,
                    .allow_destructive_manual_overwrite = true});
    REQUIRE(rev.ok());

    // Row 0 [90, 105) -> {95} (1); Row 1 [220, 235) -> {} (0)
    CHECK(hosted->getColumn(0) == std::vector<float>{1.0f, 0.0f});

    // Post-build binding row-count mismatch (1 cue != 2 rows) degrades gracefully to NaN without throwing
    (void) revised_cues->removeEvent(ClockTicks{220});
    REQUIRE(revised_cues->size() == 1U);
    auto const nan_col = hosted->getColumn(0);
    REQUIRE(nan_col.size() == 2U);
    CHECK(std::isnan(nan_col[0]));
    CHECK(std::isnan(nan_col[1]));
}

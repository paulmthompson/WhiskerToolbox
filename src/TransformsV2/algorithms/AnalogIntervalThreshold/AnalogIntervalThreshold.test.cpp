#include "AnalogIntervalThreshold.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager.hpp"
#include "DataManager/DerivedPropertyCache.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/io/ParameterIO.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include "fixtures/pipeline/pipeline_json_test_helpers.hpp"
#include "fixtures/scenarios/analog/interval_threshold_scenarios.hpp"

#include <iostream>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

// ============================================================================
// Tests: Algorithm Correctness (using shared fixture)
// ============================================================================

TEST_CASE(
        "V2 Container Transform: Analog Interval Threshold - Happy Path",
        "[transforms][v2][container][analog_interval_threshold]") {

    auto & registry = ElementRegistry::instance();
    std::shared_ptr<DigitalIntervalSeries> result_intervals;
    AnalogIntervalThresholdParams params;
    ComputeContext ctx;

    // Progress tracking
    int progress_val = -1;
    int call_count = 0;
    ctx.progress = [&](int p) {
        progress_val = p;
        call_count++;
    };

    SECTION("Positive threshold - simple case") {
        auto ats = analog_scenarios::positive_simple();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 2);// Two intervals: [200-400] and [600-700]

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));

        // Check progress was reported
        REQUIRE(progress_val == 100);
        REQUIRE(call_count > 0);
    }

    SECTION("Negative threshold") {
        auto ats = analog_scenarios::negative_threshold();
        params.threshold_value = -1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::negative;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 2);// Two intervals: [200-400] and [600-700]

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));
    }

    SECTION("Absolute threshold") {
        auto ats = analog_scenarios::absolute_threshold();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::absolute;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 2);// Two intervals: [200-400] and [600-700]

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));
    }

    SECTION("With lockout time") {
        auto ats = analog_scenarios::with_lockout();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 100.0f;// 100 time units lockout
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 3);// Three separate intervals - lockout prevents starting too soon

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(200));
        REQUIRE(intervals[1].value().start == ClockTicks(300));
        REQUIRE(intervals[1].value().end == ClockTicks(300));
        REQUIRE(intervals[2].value().start == ClockTicks(450));
        REQUIRE(intervals[2].value().end == ClockTicks(450));
    }

    SECTION("With minimum duration") {
        auto ats = analog_scenarios::with_min_duration();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 150.0f;// Minimum 150 time units
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 1);// Only one interval meets minimum duration

        REQUIRE(intervals[0].value().start == ClockTicks(300));
        REQUIRE(intervals[0].value().end == ClockTicks(500));
    }

    SECTION("Signal ends while above threshold") {
        auto ats = analog_scenarios::ends_above_threshold();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 1);

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(500));// Should extend to end of signal
    }

    SECTION("No intervals detected") {
        auto ats = analog_scenarios::no_intervals();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(intervals.empty());
    }

    SECTION("Complex signal with multiple parameters") {
        auto ats = analog_scenarios::complex_signal();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 50.0f;
        params.min_duration = 100.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 2);// Two intervals that meet minimum duration

        REQUIRE(intervals[0].value().start == ClockTicks(100));
        REQUIRE(intervals[0].value().end == ClockTicks(200));
        REQUIRE(intervals[1].value().start == ClockTicks(400));
        REQUIRE(intervals[1].value().end == ClockTicks(500));
    }
}

TEST_CASE(
        "V2 Container Transform: Analog Interval Threshold - Edge Cases",
        "[transforms][v2][container][analog_interval_threshold]") {

    auto & registry = ElementRegistry::instance();
    std::shared_ptr<DigitalIntervalSeries> result_intervals;
    AnalogIntervalThresholdParams params;
    ComputeContext ctx;

    SECTION("Empty analog time series") {
        auto ats = analog_scenarios::empty_signal();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        REQUIRE(result_intervals->view().empty());
    }

    SECTION("Single sample above threshold") {
        auto ats = analog_scenarios::single_above();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 1);
        REQUIRE(intervals[0].value().start == ClockTicks(100));
        REQUIRE(intervals[0].value().end == ClockTicks(100));
    }

    SECTION("Single sample below threshold") {
        auto ats = analog_scenarios::single_below();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        REQUIRE(result_intervals->view().empty());
    }

    SECTION("All values above threshold") {
        auto ats = analog_scenarios::all_above();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 1);
        REQUIRE(intervals[0].value().start == ClockTicks(100));
        REQUIRE(intervals[0].value().end == ClockTicks(500));
    }

    SECTION("Cancellation support") {
        auto ats = analog_scenarios::positive_simple();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;

        // Set cancellation flag
        bool should_cancel = true;
        ctx.is_cancelled = [&]() { return should_cancel; };

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        // Should return empty due to cancellation
        REQUIRE(result_intervals->view().empty());
    }

    SECTION("Very large lockout time") {
        auto ats = analog_scenarios::large_lockout();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 10000.0f;// Much larger than series
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        // Should only get first interval since lockout is so large
        REQUIRE(result_intervals->size() == 1);
    }

    SECTION("Very large minimum duration") {
        auto ats = analog_scenarios::large_min_duration();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 10000.0f;// Much larger than any interval
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        REQUIRE(result_intervals->view().empty());
    }
}

TEST_CASE(
        "V2 Container Transform: Analog Interval Threshold - Missing Data",
        "[transforms][v2][container][analog_interval_threshold]") {

    auto & registry = ElementRegistry::instance();
    std::shared_ptr<DigitalIntervalSeries> result_intervals;
    AnalogIntervalThresholdParams params;
    ComputeContext const ctx;

    SECTION("Missing data treated as zero - positive threshold") {
        auto ats = analog_scenarios::missing_data_positive();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::treat_as_zero;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        // With treat_as_zero, the gap should break the interval
        REQUIRE(result_intervals->size() == 2);
    }

    SECTION("Missing data ignore mode") {
        auto ats = analog_scenarios::missing_data_ignore();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        // With ignore mode, the gap doesn't break the interval
        REQUIRE(result_intervals->size() == 2);
    }

    SECTION("No gaps in data") {
        auto ats = analog_scenarios::no_gaps();
        params.threshold_value = 1.0f;
        params.direction = AnalogIntervalThresholdParams::Direction::positive;
        params.lockout_time = 0.0f;
        params.min_duration = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::treat_as_zero;

        result_intervals = registry.executeContainerTransform<AnalogTimeSeries, DigitalIntervalSeries, AnalogIntervalThresholdParams>(
                "AnalogIntervalThreshold", *ats, params, ctx);

        REQUIRE(result_intervals != nullptr);
        // Should detect intervals normally when there are no gaps
        REQUIRE(result_intervals->size() == 2);
    }
}

// ============================================================================
// Tests: JSON Parameter Rejection
// ============================================================================

TEST_CASE("V2 Container Transform: AnalogIntervalThresholdParams - JSON Rejection",
          "[transforms][v2][params][json]") {

    SECTION("Reject negative lockout time") {
        std::string const json = R"({"lockout_time": -10.0})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogIntervalThresholdParams>(json));
    }

    SECTION("Reject negative min_duration") {
        std::string const json = R"({"min_duration": -5.0})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogIntervalThresholdParams>(json));
    }

    SECTION("Reject unknown direction") {
        std::string const json = R"({"direction": "invalid"})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogIntervalThresholdParams>(json));
    }

    SECTION("Reject wrong casing for direction") {
        std::string const json = R"({"direction": "Positive"})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogIntervalThresholdParams>(json));
    }

    SECTION("Reject unknown missing_data_mode") {
        std::string const json = R"({"missing_data_mode": "invalid"})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogIntervalThresholdParams>(json));
    }

    SECTION("Reject non-string direction") {
        std::string const json = R"({"direction": 1})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogIntervalThresholdParams>(json));
    }
}

// ============================================================================
// Tests: Registry Integration
// ============================================================================

TEST_CASE("V2 Container Transform: AnalogIntervalThreshold - Registry Integration",
          "[transforms][v2][registry][container][analog_interval_threshold]") {

    auto & registry = ElementRegistry::instance();

    SECTION("Transform is registered as container transform") {
        REQUIRE(registry.isContainerTransform("AnalogIntervalThreshold"));
        REQUIRE_FALSE(registry.hasElementTransform("AnalogIntervalThreshold"));// Not an element transform
    }

    SECTION("Can retrieve container metadata") {
        auto const * metadata = registry.getContainerMetadata("AnalogIntervalThreshold");
        REQUIRE(metadata != nullptr);
        REQUIRE(metadata->name == "AnalogIntervalThreshold");
        REQUIRE(metadata->category == "Signal Processing");
        REQUIRE(metadata->supports_cancellation == true);
    }

    SECTION("Can find transform by input type") {
        auto transforms = registry.getContainerTransformsForInputType(typeid(AnalogTimeSeries));
        REQUIRE_FALSE(transforms.empty());
        REQUIRE(std::find(transforms.begin(), transforms.end(), "AnalogIntervalThreshold") != transforms.end());
    }
}

// ============================================================================
// Tests: DataManager Pipeline Integration (V2 JSON format)
// ============================================================================

#include "TransformsV2/core/DataManagerIntegration.hpp"

namespace {

struct IntervalThresholdTestParams {
    float threshold;
    AnalogIntervalThresholdParams::Direction direction = AnalogIntervalThresholdParams::Direction::positive;
    float lockout = 0.0f;
    float min_duration = 0.0f;
    AnalogIntervalThresholdParams::MissingDataMode missing_data_mode =
            AnalogIntervalThresholdParams::MissingDataMode::ignore;
};

AnalogIntervalThresholdParams toIntervalThresholdParams(IntervalThresholdTestParams const & cfg) {
    AnalogIntervalThresholdParams params;
    params.threshold_value = cfg.threshold;
    params.direction = cfg.direction;
    params.lockout_time = cfg.lockout;
    params.min_duration = cfg.min_duration;
    params.missing_data_mode = cfg.missing_data_mode;
    return params;
}

}// namespace

TEST_CASE(
        "V2 Container Transform: AnalogIntervalThreshold - DataManagerPipelineExecutor",
        "[transforms][v2][container][analog_interval_threshold][json]") {

    using namespace pipeline_json_test;

    SECTION("Execute pipeline via DataManagerPipelineExecutor") {
        DataManager dm;
        auto ats = analog_scenarios::positive_simple();
        auto time_frame = ats->getTimeFrame();
        dm.setTime(TimeKey("default"), time_frame);
        dm.setData("positive_simple", ats, TimeKey("default"));

        auto const params = toIntervalThresholdParams({.threshold = 1.0f, .direction = AnalogIntervalThresholdParams::Direction::positive});
        auto const pipeline = makeSingleStepPipeline(
                "AnalogIntervalThreshold",
                "positive_simple",
                "detected_intervals",
                params,
                "interval_threshold_step_1");

        auto const exec_result = executeViaExecutor(dm, pipeline);
        REQUIRE(exec_result.load_ok);
        REQUIRE(exec_result.execution.success);

        auto interval_series = dm.getData<DigitalIntervalSeries>("detected_intervals");
        REQUIRE(interval_series != nullptr);

        auto const & intervals = interval_series->view();
        REQUIRE(interval_series->size() == 2);

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));
    }

    SECTION("Execute pipeline with lockout and min_duration parameters") {
        DataManager dm;
        auto ats = analog_scenarios::complex_signal();
        auto time_frame = ats->getTimeFrame();
        dm.setTime(TimeKey("default"), time_frame);
        dm.setData("complex_signal", ats, TimeKey("default"));

        auto const params = toIntervalThresholdParams(
                {.threshold = 1.0f, .direction = AnalogIntervalThresholdParams::Direction::positive, .lockout = 50.0f, .min_duration = 100.0f});
        auto const pipeline = makeSingleStepPipeline(
                "AnalogIntervalThreshold",
                "complex_signal",
                "detected_intervals_advanced",
                params,
                "interval_threshold_advanced");

        auto const exec_result = executeViaExecutor(dm, pipeline);
        REQUIRE(exec_result.load_ok);
        REQUIRE(exec_result.execution.success);

        auto interval_series = dm.getData<DigitalIntervalSeries>("detected_intervals_advanced");
        REQUIRE(interval_series != nullptr);

        auto const & intervals = interval_series->view();
        REQUIRE(interval_series->size() == 2);

        REQUIRE(intervals[0].value().start == ClockTicks(100));
        REQUIRE(intervals[0].value().end == ClockTicks(200));
        REQUIRE(intervals[1].value().start == ClockTicks(400));
        REQUIRE(intervals[1].value().end == ClockTicks(500));
    }

    SECTION("Execute pipeline with absolute threshold") {
        DataManager dm;
        auto ats = analog_scenarios::absolute_threshold();
        auto time_frame = ats->getTimeFrame();
        dm.setTime(TimeKey("default"), time_frame);
        dm.setData("absolute_threshold", ats, TimeKey("default"));

        auto const params = toIntervalThresholdParams({.threshold = 1.0f, .direction = AnalogIntervalThresholdParams::Direction::absolute});
        auto const pipeline = makeSingleStepPipeline(
                "AnalogIntervalThreshold",
                "absolute_threshold",
                "detected_intervals_absolute",
                params,
                "interval_threshold_absolute");

        auto const exec_result = executeViaExecutor(dm, pipeline);
        REQUIRE(exec_result.load_ok);
        REQUIRE(exec_result.execution.success);

        auto interval_series = dm.getData<DigitalIntervalSeries>("detected_intervals_absolute");
        REQUIRE(interval_series != nullptr);

        auto const & intervals = interval_series->view();
        REQUIRE(interval_series->size() == 2);

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));
    }

    SECTION("Execute pipeline with negative threshold") {
        DataManager dm;
        auto ats = analog_scenarios::negative_threshold();
        auto time_frame = ats->getTimeFrame();
        dm.setTime(TimeKey("default"), time_frame);
        dm.setData("negative_threshold", ats, TimeKey("default"));

        auto const params = toIntervalThresholdParams({.threshold = -1.0f, .direction = AnalogIntervalThresholdParams::Direction::negative});
        auto const pipeline = makeSingleStepPipeline(
                "AnalogIntervalThreshold",
                "negative_threshold",
                "detected_intervals_negative",
                params,
                "interval_threshold_negative");

        auto const exec_result = executeViaExecutor(dm, pipeline);
        REQUIRE(exec_result.load_ok);
        REQUIRE(exec_result.execution.success);

        auto interval_series = dm.getData<DigitalIntervalSeries>("detected_intervals_negative");
        REQUIRE(interval_series != nullptr);

        auto const & intervals = interval_series->view();
        REQUIRE(interval_series->size() == 2);

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));
    }
}

TEST_CASE(
        "V2 Container Transform: AnalogIntervalThreshold - load_data_from_json_config_v2",
        "[transforms][v2][container][analog_interval_threshold][json_config]") {

    using namespace pipeline_json_test;

    SECTION("Execute V2 pipeline via load_data_from_json_config_v2") {
        DataManager dm;
        auto test_analog = analog_scenarios::test_signal();
        auto time_frame = test_analog->getTimeFrame();
        dm.setTime(TimeKey("default"), time_frame);
        dm.setData("test_signal", test_analog, TimeKey("default"));

        auto const params = toIntervalThresholdParams({.threshold = 1.0f, .direction = AnalogIntervalThresholdParams::Direction::positive});
        auto const pipeline = makeSingleStepPipeline(
                "AnalogIntervalThreshold", "test_signal", "v2_detected_intervals", params);

        executeViaLoadDataFromJsonConfigV2(dm, pipeline);

        auto result_intervals = dm.getData<DigitalIntervalSeries>("v2_detected_intervals");
        REQUIRE(result_intervals != nullptr);

        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 2);

        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
        REQUIRE(intervals[1].value().start == ClockTicks(600));
        REQUIRE(intervals[1].value().end == ClockTicks(700));
    }

    SECTION("Execute V2 pipeline with advanced parameters") {
        DataManager dm;
        auto test_analog = analog_scenarios::test_signal();
        auto time_frame = test_analog->getTimeFrame();
        dm.setTime(TimeKey("default"), time_frame);
        dm.setData("test_signal", test_analog, TimeKey("default"));

        auto const params = toIntervalThresholdParams(
                {.threshold = 1.0f, .direction = AnalogIntervalThresholdParams::Direction::positive, .lockout = 100.0f, .min_duration = 150.0f});
        auto const pipeline = makeSingleStepPipeline(
                "AnalogIntervalThreshold",
                "test_signal",
                "v2_detected_intervals_advanced",
                params);

        executeViaLoadDataFromJsonConfigV2(dm, pipeline);

        auto result_intervals = dm.getData<DigitalIntervalSeries>("v2_detected_intervals_advanced");
        REQUIRE(result_intervals != nullptr);

        auto const & intervals = result_intervals->view();
        REQUIRE(result_intervals->size() == 1);
        REQUIRE(intervals[0].value().start == ClockTicks(200));
        REQUIRE(intervals[0].value().end == ClockTicks(400));
    }
}

TEST_CASE(
        "V2 Container Transform: AnalogIntervalThreshold - Physical ClockTicks and Hardware Dropouts",
        "[transforms][v2][container][analog_interval_threshold][clockticks][gaps]") {
    ComputeContext const ctx;

    SECTION("lockout_time and min_duration are evaluated in physical ClockTicks") {
        // 10 ticks/frame: frames 0..7 -> ticks 0, 10, 20, 30, 40, 50, 60, 70
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70});
        // Above threshold at frames [1,2] (ticks 10..20, inclusive dur=11) and [4,6] (ticks 40..60, dur=21)
        auto ats = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{0.f, 2.f, 2.f, 0.f, 2.f, 2.f, 2.f, 0.f}, 8U);
        ats->setTimeFrame(tf);

        // min_duration=15 ticks drops [1,2] (11 ticks) and keeps [4,6] (21 ticks)
        AnalogIntervalThresholdParams params;
        params.threshold_value = 1.0f;
        params.min_duration = 15.0f;
        params.lockout_time = 0.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::treat_as_zero;

        auto res = analogIntervalThreshold(*ats, params, ctx);
        REQUIRE(res != nullptr);
        REQUIRE(res->size() == 1U);
        CHECK(res->view()[0].value().start == ClockTicks(40));
        CHECK(res->view()[0].value().end == ClockTicks(60));

        // lockout_time=25 ticks suppresses frame 4 (40 - 20 = 20 < 25) and starts at frame 5 (50 - 20 = 30 >= 25)
        params.min_duration = 0.0f;
        params.lockout_time = 25.0f;
        auto res_partial_lock = analogIntervalThreshold(*ats, params, ctx);
        REQUIRE(res_partial_lock != nullptr);
        REQUIRE(res_partial_lock->size() == 2U);
        CHECK(res_partial_lock->view()[0].value().start == ClockTicks(10));
        CHECK(res_partial_lock->view()[0].value().end == ClockTicks(20));
        CHECK(res_partial_lock->view()[1].value().start == ClockTicks(50));
        CHECK(res_partial_lock->view()[1].value().end == ClockTicks(60));

        // lockout_time=45 ticks suppresses the entire [40, 60] burst (60 - 20 = 40 < 45)
        params.lockout_time = 45.0f;
        auto res_locked = analogIntervalThreshold(*ats, params, ctx);
        REQUIRE(res_locked != nullptr);
        REQUIRE(res_locked->size() == 1U);
        CHECK(res_locked->view()[0].value().start == ClockTicks(10));
        CHECK(res_locked->view()[0].value().end == ClockTicks(20));

        // lockout_time=20 ticks allows [40, 60] starting at frame 4 (40 - 20 = 20 >= 20)
        params.lockout_time = 20.0f;
        auto res_allowed = analogIntervalThreshold(*ats, params, ctx);
        REQUIRE(res_allowed != nullptr);
        REQUIRE(res_allowed->size() == 2U);
        CHECK(res_allowed->view()[1].value().start == ClockTicks(40));
        CHECK(res_allowed->view()[1].value().end == ClockTicks(60));
    }

    SECTION("Hardware clock dropout in dense TimeFrame splits interval under treat_as_zero") {
        // Dense storage (frames 0..5) with hardware dropout between frame 2 (20) and frame 3 (200)
        DataManager dm;
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 200, 210, 220});
        REQUIRE(dm.setTime(TimeKey("cam"), tf));
        auto ats = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{2.f, 2.f, 2.f, 2.f, 2.f, 2.f}, 6U);
        dm.setData<AnalogTimeSeries>("sig", ats, TimeKey("cam"));

        ComputeContext cached_ctx;
        cached_ctx.property_cache = &dm.propertyCache();

        AnalogIntervalThresholdParams params;
        params.threshold_value = 1.0f;
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::treat_as_zero;

        auto res_split = analogIntervalThreshold(*ats, params, cached_ctx);
        REQUIRE(res_split != nullptr);
        REQUIRE(res_split->size() == 2U);
        CHECK(res_split->view()[0].value().start == ClockTicks(0));
        CHECK(res_split->view()[0].value().end == ClockTicks(20));
        CHECK(res_split->view()[1].value().start == ClockTicks(200));
        CHECK(res_split->view()[1].value().end == ClockTicks(220));
        CHECK(dm.propertyCache().entryCount() == 1U);

        // ignore mode bridges across the dropout into a single interval
        params.missing_data_mode = AnalogIntervalThresholdParams::MissingDataMode::ignore;
        auto res_ignore = analogIntervalThreshold(*ats, params, cached_ctx);
        REQUIRE(res_ignore != nullptr);
        REQUIRE(res_ignore->size() == 1U);
        CHECK(res_ignore->view()[0].value().start == ClockTicks(0));
        CHECK(res_ignore->view()[0].value().end == ClockTicks(220));
    }

    SECTION("ParameterSchema exposes ClockTicks hints and nested gap_policy") {
        auto const * schema = ElementRegistry::instance().getParameterSchema("AnalogIntervalThreshold");
        REQUIRE(schema != nullptr);
        auto const * lockout = schema->field("lockout_time");
        auto const * min_dur = schema->field("min_duration");
        auto const * gap_policy = schema->field("gap_policy");
        REQUIRE(lockout != nullptr);
        REQUIRE(min_dur != nullptr);
        REQUIRE(gap_policy != nullptr);
        REQUIRE(static_cast<bool>(gap_policy->nested_schema));
        CHECK_FALSE(lockout->tooltip.empty());
        CHECK_FALSE(min_dur->tooltip.empty());
    }
}

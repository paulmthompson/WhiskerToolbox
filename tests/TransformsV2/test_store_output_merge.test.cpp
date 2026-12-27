/**
 * @file test_store_output_merge.test.cpp
 * @brief Tests for storeOutputData overwrite-merge when output_key already exists.
 */

#include "TransformsV2/algorithms/LineResample/LineResample.hpp"
#include "TransformsV2/algorithms/MaskArea/MaskArea.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "DataManager.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "utils/DataManagerMerge.hpp"

#include "fixtures/builders/LineDataBuilder.hpp"
#include "fixtures/scenarios/line/resample_scenarios.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <nlohmann/json.hpp>
#include <numeric>
#include <vector>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

namespace {

[[nodiscard]] Line2D get_first_line_at(LineData const * line_data, TimeFrameIndex time) {
    for (auto const & line: line_data->getAtTime(ClockTicks{time.getValue()})) {
        return line;
    }
    return Line2D{};
}


[[nodiscard]] Mask2D make_mask(int point_count) {
    std::vector<Point2D<uint32_t>> points;
    points.reserve(static_cast<size_t>(point_count));
    for (int i = 0; i < point_count; ++i) {
        points.emplace_back(static_cast<uint32_t>(i), 0u);
    }
    return Mask2D(points);
}

struct TestSetup {
    std::unique_ptr<DataManager> dm;
    std::string time_key_name;
};

TestSetup createTestData(std::string const & time_key_name = "camera_time") {
    auto dm = std::make_unique<DataManager>();

    std::vector<int> times;
    times.reserve(100);
    for (int i = 0; i < 100; ++i) {
        times.push_back(i * 100);
    }
    auto const time_frame = std::make_shared<TimeFrame>(times);
    dm->setTime(TimeKey(time_key_name), time_frame);

    auto mask_builder = MaskData::builder();
    for (int i = 0; i < 5; ++i) {
        mask_builder.append(TimeFrameIndex(i), make_mask(i + 1));
    }
    auto mask_data = std::move(mask_builder).build(time_frame);

    dm->setData<MaskData>("input_masks", mask_data, TimeKey(time_key_name));

    return {std::move(dm), time_key_name};
}

}// namespace

TEST_CASE("Pipeline store path merges into existing MaskData output key",
          "[transforms][v2][executor][merge]") {
    auto dm = std::make_unique<DataManager>();
    auto const time_frame = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400});
    dm->setTime(TimeKey("camera_time"), time_frame);

    auto existing = std::make_shared<MaskData>();
    existing->setTimeFrame(time_frame);
    existing->addAtTime(ClockTicks{0}, make_mask(1), NotifyObservers::No);
    existing->addAtTime(ClockTicks{100}, make_mask(2), NotifyObservers::No);
    existing->addAtTime(ClockTicks{200}, make_mask(3), NotifyObservers::No);
    dm->setData<MaskData>("output_masks", existing, TimeKey("camera_time"));

    auto pipeline_output = std::make_shared<MaskData>();
    pipeline_output->setTimeFrame(time_frame);
    pipeline_output->addAtTime(ClockTicks{100}, make_mask(9), NotifyObservers::No);
    pipeline_output->addAtTime(ClockTicks{400}, make_mask(4), NotifyObservers::No);

    std::string error;
    auto const merged =
            mergeOverwriteData(*dm, "output_masks", DataTypeVariant{pipeline_output}, error);

    REQUIRE(merged.has_value());
    REQUIRE(error.empty());

    auto const result = dm->getData<MaskData>("output_masks");
    REQUIRE(result.get() == existing.get());
    REQUIRE(result->getAtTime(ClockTicks{0}).size() == 1);
    REQUIRE(result->getAtTime(ClockTicks{100}).size() == 1);
    REQUIRE(result->getAtTime(ClockTicks{200}).size() == 1);
    REQUIRE(result->getAtTime(ClockTicks{400}).size() == 1);
    REQUIRE((*result->getAtTime(ClockTicks{100}).begin()).size() == 9);
}

TEST_CASE("executeStep merge-overwrites existing RaggedAnalogTimeSeries output key",
          "[transforms][v2][executor][merge]") {
    auto [dm, tk_name] = createTestData();
    auto const time_frame = dm->getTime(TimeKey(tk_name));

    auto existing_builder = RaggedAnalogTimeSeries::builder();
    existing_builder.appendBatch(TimeFrameIndex(0), std::vector<float>{99.0f});
    existing_builder.appendBatch(TimeFrameIndex(99), std::vector<float>{77.0f});
    auto const existing_output = std::move(existing_builder).build(time_frame);
    dm->setData<RaggedAnalogTimeSeries>("mask_areas", existing_output, TimeKey(tk_name));
    auto const old_ptr = dm->getData<RaggedAnalogTimeSeries>("mask_areas");

    nlohmann::json const config = {
            {"steps",
             {{{"step_id", "areas"},
               {"transform_name", "CalculateMaskArea"},
               {"input_key", "input_masks"},
               {"output_key", "mask_areas"},
               {"parameters", {{"scale_factor", 1.0}}}}}}};

    DataManagerPipelineExecutor executor(dm.get());
    REQUIRE(executor.loadFromJson(config));

    auto const step_result = executor.executeStep(0);
    INFO("Error: " << step_result.error_message);
    REQUIRE(step_result.success);

    auto const new_ptr = dm->getData<RaggedAnalogTimeSeries>("mask_areas");
    REQUIRE(new_ptr.get() == old_ptr.get());
    REQUIRE(new_ptr->getTimeCount() == 6);
    REQUIRE(new_ptr->getAtTime(time_frame->getTimeAtIndex(TimeFrameIndex(0)))[0] == 1.0f);
    REQUIRE(new_ptr->getAtTime(time_frame->getTimeAtIndex(TimeFrameIndex(99)))[0] == 77.0f);
}

TEST_CASE("executeStep replaces existing non-mergeable output key",
          "[transforms][v2][executor][merge]") {
    auto [dm, tk_name] = createTestData();
    auto const time_frame = dm->getTime(TimeKey(tk_name));

    auto ragged_builder = RaggedAnalogTimeSeries::builder();
    ragged_builder.appendBatch(TimeFrameIndex(0), std::vector<float>{2.0f, 3.0f});
    ragged_builder.appendBatch(TimeFrameIndex(1), std::vector<float>{4.0f});
    auto const ragged_in = std::move(ragged_builder).build(time_frame);
    dm->setData<RaggedAnalogTimeSeries>("in_areas", ragged_in, TimeKey(tk_name));

    auto const stale_analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{99.0f}, std::vector<TimeFrameIndex>{TimeFrameIndex(0)});
    stale_analog->setTimeFrame(time_frame);
    dm->setData<AnalogTimeSeries>("sum_areas", stale_analog, TimeKey(tk_name));
    auto const old_ptr = dm->getData<AnalogTimeSeries>("sum_areas");

    nlohmann::json const config = {
            {"steps",
             {{{"step_id", "sums"},
               {"transform_name", "SumReduction"},
               {"input_key", "in_areas"},
               {"output_key", "sum_areas"},
               {"parameters", {{"ignore_nan", true}, {"default_value", 0.0}}}}}}};

    DataManagerPipelineExecutor executor(dm.get());
    REQUIRE(executor.loadFromJson(config));

    auto const step_result = executor.executeStep(0);
    INFO("Error: " << step_result.error_message);
    REQUIRE(step_result.success);

    auto const new_ptr = dm->getData<AnalogTimeSeries>("sum_areas");
    REQUIRE(new_ptr.get() != old_ptr.get());
    REQUIRE(new_ptr->getNumSamples() == 2);
    REQUIRE(new_ptr->getAnalogTimeSeries()[0] == 5.0f);
    REQUIRE(new_ptr->getAnalogTimeSeries()[1] == 4.0f);
}

TEST_CASE("executeStep merge-overwrites existing LineData via ResampleLine",
          "[transforms][v2][executor][merge][line]") {
    auto dm = std::make_unique<DataManager>();
    std::vector<int> times(400);
    std::iota(times.begin(), times.end(), 0);
    auto const time_frame = std::make_shared<TimeFrame>(times);
    dm->setTime(TimeKey("default"), time_frame);

    auto const input_lines = resample_scenarios::two_diagonal_lines();
    input_lines->setTimeFrame(time_frame);
    dm->setData("input_lines", input_lines, TimeKey("default"));

    auto existing_builder = LineData::builder();
    existing_builder.append(
            TimeFrameIndex(100),
            line_shapes::horizontal(0.0f, 100.0f, 5.0f, 20));
    existing_builder.append(
            TimeFrameIndex(300),
            line_shapes::horizontal(0.0f, 50.0f, 25.0f, 4));
    auto const existing = std::move(existing_builder).build(time_frame);
    dm->setData<LineData>("output_lines", existing, TimeKey("default"));

    nlohmann::json const config = {
            {"steps",
             {{{"step_id", "resample"},
               {"transform_name", "ResampleLine"},
               {"input_key", "input_lines"},
               {"output_key", "output_lines"},
               {"parameters",
                {{"method", "FixedSpacing"},
                 {"target_spacing", 15.0},
                 {"epsilon", 2.0},
                 {"polynomial_order", 3}}}}}}};

    DataManagerPipelineExecutor executor(dm.get());
    REQUIRE(executor.loadFromJson(config));

    auto const step_result = executor.executeStep(0);
    INFO("Error: " << step_result.error_message);
    REQUIRE(step_result.success);

    auto const result = dm->getData<LineData>("output_lines");
    REQUIRE(result.get() == existing.get());

    Line2D const preserved_at_300 = get_first_line_at(result.get(), TimeFrameIndex(300));
    REQUIRE(preserved_at_300.size() == 4);

    LineResampleParams params;
    params.method = LineResampleMethod::FixedSpacing;
    params.target_spacing = 15.0f;

    Line2D const input_at_100 = get_first_line_at(input_lines.get(), TimeFrameIndex(100));
    Line2D const expected_at_100 = resampleLine(input_at_100, params);
    Line2D const merged_at_100 = get_first_line_at(result.get(), TimeFrameIndex(100));
    REQUIRE(merged_at_100.size() == expected_at_100.size());
    REQUIRE(merged_at_100.size() < 20);

    Line2D const input_at_200 = get_first_line_at(input_lines.get(), TimeFrameIndex(200));
    Line2D const expected_at_200 = resampleLine(input_at_200, params);
    Line2D const merged_at_200 = get_first_line_at(result.get(), TimeFrameIndex(200));
    REQUIRE(merged_at_200.size() == expected_at_200.size());
    REQUIRE(result->getAtTime(ClockTicks{200}).size() == 1);
}

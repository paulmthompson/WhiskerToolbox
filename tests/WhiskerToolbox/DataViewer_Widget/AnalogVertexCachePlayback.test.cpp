/**
 * @file AnalogVertexCachePlayback.test.cpp
 * @brief Regression tests for AnalogVertexCache + cached analog batching during view slides ("play").
 */

#include "Rendering/SceneBuildingHelpers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <vector>

using Catch::Matchers::WithinAbs;
using namespace DataViewer;

TEST_CASE("AnalogVertexCache playback: sliding window matches reference batch", "[AnalogVertexCache][DataViewer]") {
    int constexpr kFrames = 500;
    std::vector<int> times(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        times[static_cast<size_t>(i)] = i;
    }
    auto master = std::make_shared<TimeFrame>(times);

    std::vector<float> values(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        values[static_cast<size_t>(i)] = ((i % 40) < 20) ? 1.0f : -1.0f;
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(values), static_cast<size_t>(kFrames));
    series->setTimeFrame(master);

    AnalogVertexCache cache;
    glm::mat4 const model{1.0f};

    DataViewerHelpers::AnalogBatchParams first{};
    first.start_time = TimeFrameIndex{0};
    first.end_time = TimeFrameIndex{100};
    first.x_origin_master_absolute_time = master->getTimeAtIndex(first.start_time);
    first.gap_spec.ignore_gaps = true;
    first.min_max_decimation_bucket_count = 0;

    (void) DataViewerHelpers::buildAnalogSeriesBatchCached(
            *series, master, first, model, cache);

    DataViewerHelpers::AnalogBatchParams second{};
    second.start_time = TimeFrameIndex{25};
    second.end_time = TimeFrameIndex{125};
    second.x_origin_master_absolute_time = master->getTimeAtIndex(second.start_time);
    second.gap_spec.ignore_gaps = true;
    second.min_max_decimation_bucket_count = 0;

    auto const cached_batch =
            DataViewerHelpers::buildAnalogSeriesBatchCached(*series, master, second, model, cache);

    DataViewerHelpers::AnalogBatchParams ref_params = second;
    auto const ref_batch =
            DataViewerHelpers::buildAnalogSeriesBatchSimplified(*series, master, ref_params, model);

    REQUIRE_FALSE(cached_batch.vertices.empty());
    REQUIRE(cached_batch.vertices.size() == ref_batch.vertices.size());

    for (size_t i = 0; i < cached_batch.vertices.size(); ++i) {
        CHECK_THAT(cached_batch.vertices[i], WithinAbs(ref_batch.vertices[i], 1e-3f));
    }
}

TEST_CASE("AnalogVertexCache playback: large absolute times preserve visible sample spacing", "[AnalogVertexCache][DataViewer]") {
    int constexpr kFrames = 512;
    int constexpr kLargeTimeBase = 29026347;

    std::vector<int> times(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        times[static_cast<size_t>(i)] = kLargeTimeBase + i;
    }
    auto master = std::make_shared<TimeFrame>(times);

    std::vector<float> values(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        values[static_cast<size_t>(i)] = (i % 2 == 0) ? 1.0f : -1.0f;
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(values), static_cast<size_t>(kFrames));
    series->setTimeFrame(master);

    AnalogVertexCache cache;
    glm::mat4 const model{1.0f};

    DataViewerHelpers::AnalogBatchParams params{};
    params.start_time = TimeFrameIndex{128};
    params.end_time = TimeFrameIndex{228};
    params.x_origin_master_absolute_time = master->getTimeAtIndex(params.start_time);
    params.gap_spec.ignore_gaps = true;
    params.min_max_decimation_bucket_count = 0;

    auto const cached_batch =
            DataViewerHelpers::buildAnalogSeriesBatchCached(*series, master, params, model, cache);
    auto const ref_batch =
            DataViewerHelpers::buildAnalogSeriesBatchSimplified(*series, master, params, model);

    REQUIRE_FALSE(cached_batch.vertices.empty());
    REQUIRE(cached_batch.vertices.size() == ref_batch.vertices.size());

    for (size_t i = 0; i < cached_batch.vertices.size(); i += 2) {
        CHECK_THAT(cached_batch.vertices[i], WithinAbs(ref_batch.vertices[i], 1e-3f));
    }
}

TEST_CASE("AnalogVertexCache playback: fast-path decimation reduces vertex count and preserves peaks", "[AnalogVertexCache][DataViewer]") {
    int constexpr kFrames = 10000;
    std::vector<int> times(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        times[static_cast<size_t>(i)] = 1000000 + i;
    }
    auto master = std::make_shared<TimeFrame>(times);

    std::vector<float> values(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        values[static_cast<size_t>(i)] = std::sin(static_cast<float>(i) * 0.05f);
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(values), static_cast<size_t>(kFrames));
    series->setTimeFrame(master);

    AnalogVertexCache cache;
    glm::mat4 const model{1.0f};

    DataViewerHelpers::AnalogBatchParams params{};
    params.start_time = TimeFrameIndex{100};
    params.end_time = TimeFrameIndex{5100};
    params.x_origin_master_absolute_time = master->getTimeAtIndex(params.start_time);
    params.gap_spec.ignore_gaps = true;
    params.min_max_decimation_bucket_count = 256;

    auto const decimated_batch =
            DataViewerHelpers::buildAnalogSeriesBatchCached(*series, master, params, model, cache);

    REQUIRE_FALSE(decimated_batch.vertices.empty());
    // Decimated vertex count should be much smaller than 5000 * 2 = 10000 floats
    REQUIRE(decimated_batch.vertices.size() < 2000U);
    REQUIRE(decimated_batch.vertices.size() >= 512U);
    REQUIRE(decimated_batch.is_integer_time == true);

    // Verify first and last integer timestamps
    int32_t const expected_start = 1000000 + 100;
    int32_t const expected_end = 1000000 + 5100;
    REQUIRE(std::bit_cast<int32_t>(decimated_batch.vertices[0]) == expected_start);
    REQUIRE(std::bit_cast<int32_t>(decimated_batch.vertices[decimated_batch.vertices.size() - 2U]) == expected_end);
}

TEST_CASE("AnalogVertexCache playback: scratch buffer preserves allocated memory capacity across frames", "[AnalogVertexCache][DataViewer]") {
    int constexpr kFrames = 2000;
    std::vector<int> times(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i) {
        times[static_cast<size_t>(i)] = i;
    }
    auto master = std::make_shared<TimeFrame>(times);

    std::vector<float> values(static_cast<size_t>(kFrames), 1.0f);
    auto series = std::make_shared<AnalogTimeSeries>(std::move(values), static_cast<size_t>(kFrames));
    series->setTimeFrame(master);

    AnalogVertexCache cache;
    glm::mat4 const model{1.0f};

    std::vector<float> scratch;
    scratch.reserve(10000);
    float const * initial_ptr = scratch.data();

    DataViewerHelpers::AnalogBatchParams params{};
    params.start_time = TimeFrameIndex{100};
    params.end_time = TimeFrameIndex{500};
    params.x_origin_master_absolute_time = master->getTimeAtIndex(params.start_time);
    params.gap_spec.ignore_gaps = true;
    params.min_max_decimation_bucket_count = 0;

    auto batch1 = DataViewerHelpers::buildAnalogSeriesBatchCached(
            *series, master, params, model, cache, &scratch);

    REQUIRE(batch1.vertices.data() == initial_ptr);
    REQUIRE(batch1.vertices.size() == 401U * 2U);

    // Recycle vector back
    scratch = std::move(batch1.vertices);
    REQUIRE(scratch.data() == initial_ptr);

    // Frame 2
    params.start_time = TimeFrameIndex{110};
    params.end_time = TimeFrameIndex{510};
    params.x_origin_master_absolute_time = master->getTimeAtIndex(params.start_time);

    auto batch2 = DataViewerHelpers::buildAnalogSeriesBatchCached(
            *series, master, params, model, cache, &scratch);

    REQUIRE(batch2.vertices.data() == initial_ptr);
    REQUIRE(batch2.vertices.size() == 401U * 2U);
}

TEST_CASE("AnalogVertexCache playback: cached and simplified ClockTicks gap segmentation match",
          "[AnalogVertexCache][DataViewer][GapDetector]") {
    SECTION("Non-uniform hardware-dropout clock with auto cadence") {
        // Dense storage on a 10-tick clock with a 200-tick dropout between index 4 and index 5
        std::vector<ClockTicks> const clock_times{
                ClockTicks{0}, ClockTicks{10}, ClockTicks{20}, ClockTicks{30}, ClockTicks{40},
                ClockTicks{240}, ClockTicks{250}, ClockTicks{260}, ClockTicks{270}, ClockTicks{280}};
        auto const clock = std::make_shared<TimeFrame>(clock_times);

        std::vector<float> const values{0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f};
        auto series = std::make_shared<AnalogTimeSeries>(values, values.size());
        series->setTimeFrame(clock);

        AnalogVertexCache cache;
        glm::mat4 const model{1.0f};

        DataViewerHelpers::AnalogBatchParams params{};
        params.start_time = TimeFrameIndex{0};
        params.end_time = TimeFrameIndex{9};
        params.x_origin_master_absolute_time = clock->getTimeAtIndex(params.start_time);
        params.gap_spec.ignore_gaps = false;
        params.gap_spec.max_step_ticks = std::nullopt;// Auto cadence (nominal = 10 -> max = 15)
        params.gap_spec.cadence_multiplier = 1.5;
        params.min_max_decimation_bucket_count = 0;

        auto const cached = DataViewerHelpers::buildAnalogSeriesBatchCached(
                *series, clock, params, model, cache);
        auto const simplified = DataViewerHelpers::buildAnalogSeriesBatchSimplified(
                *series, clock, params, model);

        REQUIRE(cached.line_start_indices == std::vector<int32_t>{0, 5});
        REQUIRE(cached.line_vertex_counts == std::vector<int32_t>{5, 5});
        REQUIRE(cached.line_start_indices == simplified.line_start_indices);
        REQUIRE(cached.line_vertex_counts == simplified.line_vertex_counts);
        REQUIRE(cached.vertices == simplified.vertices);
    }

    SECTION("Sparse missing indices on uniform multi-tick clock") {
        auto const clock = createLinearTimeFrame(30U, 1000, 10);
        std::vector<TimeFrameIndex> const indices{
                TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3},
                TimeFrameIndex{10}, TimeFrameIndex{11}, TimeFrameIndex{12},
                TimeFrameIndex{20}, TimeFrameIndex{21}};
        std::vector<float> const values{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f, 9.f};
        auto series = std::make_shared<AnalogTimeSeries>(values, indices);
        series->setTimeFrame(clock);

        AnalogVertexCache cache;
        glm::mat4 const model{1.0f};

        DataViewerHelpers::AnalogBatchParams params{};
        params.start_time = TimeFrameIndex{0};
        params.end_time = TimeFrameIndex{29};
        params.x_origin_master_absolute_time = clock->getTimeAtIndex(params.start_time);
        params.gap_spec.ignore_gaps = false;
        params.gap_spec.max_step_ticks = std::nullopt;
        params.gap_spec.cadence_multiplier = 1.5;

        auto const cached = DataViewerHelpers::buildAnalogSeriesBatchCached(
                *series, clock, params, model, cache);
        auto const simplified = DataViewerHelpers::buildAnalogSeriesBatchSimplified(
                *series, clock, params, model);

        REQUIRE(cached.line_start_indices == std::vector<int32_t>{0, 4, 7});
        REQUIRE(cached.line_vertex_counts == std::vector<int32_t>{4, 3, 2});
        REQUIRE(cached.line_start_indices == simplified.line_start_indices);
        REQUIRE(cached.line_vertex_counts == simplified.line_vertex_counts);
        REQUIRE(cached.vertices == simplified.vertices);
    }
}

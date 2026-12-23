/**
 * @file GapDetector.test.cpp
 * @brief Unit tests for lossless `ClockTicks` gap detection in `CorePlotting::GapDetector`
 *        and `CorePlotting::TimeSeriesMapper::mapAnalogSeriesWithIndices`.
 */

#include "CorePlotting/Transformers/GapDetector.hpp"
#include "CorePlotting/Layout/LayoutTransform.hpp"
#include "CorePlotting/Layout/SeriesLayout.hpp"
#include "CorePlotting/Mappers/MappedElement.hpp"
#include "CorePlotting/Mappers/TimeSeriesMapper.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <bit>
#include <cstdint>
#include <memory>
#include <vector>

using Catch::Matchers::WithinAbs;
using CorePlotting::GapDetector;
using CorePlotting::LayoutTransform;
using CorePlotting::MappedAnalogVertex;
using CorePlotting::SeriesLayout;

TEST_CASE("GapDetector preserves exact 64-bit ClockTicks above 2^24 float precision limit",
          "[CorePlotting][GapDetector]") {
    // At 50,000,000 ticks, IEEE-754 float ulp is 4.0: consecutive ticks +1/+2/+3 round
    // identically to 50,000,000.0f. GapDetector must compare exact 64-bit ClockTicks.
    std::int64_t constexpr kBaseTicks = 50'000'000;
    std::vector<ClockTicks> const clock_times{
            ClockTicks{kBaseTicks + 0},
            ClockTicks{kBaseTicks + 1},
            ClockTicks{kBaseTicks + 2},
            ClockTicks{kBaseTicks + 5},// gap of 3 ticks (> 1) — invisible in float!
            ClockTicks{kBaseTicks + 6},
            ClockTicks{kBaseTicks + 7}};
    std::vector<float> const values{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};

    auto const clock = std::make_shared<TimeFrame>(clock_times);

    SECTION("span transform detects 3-tick gap above 2^24 with view-relative x_origin") {
        GapDetector detector;
        detector.setMaxStepTicks(ClockTicks{1});

        auto const batch = detector.transform(
                clock_times, values, EntityId{42}, nullptr, ClockTicks{kBaseTicks});

        REQUIRE(batch.global_entity_id == EntityId{42});
        REQUIRE(batch.line_start_indices.size() == 2U);
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 3});
        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE_THAT(batch.vertices[0], WithinAbs(0.0f, 1e-6f));
        REQUIRE_THAT(batch.vertices[4], WithinAbs(2.0f, 1e-6f));
        REQUIRE_THAT(batch.vertices[6], WithinAbs(5.0f, 1e-6f));
        REQUIRE_THAT(batch.vertices[10], WithinAbs(7.0f, 1e-6f));
    }

    SECTION("AnalogTimeSeries transform detects hardware dropout on dense storage above 2^24") {
        auto series = std::make_shared<AnalogTimeSeries>(values, values.size());
        series->setTimeFrame(clock);

        GapDetector::Config cfg;
        cfg.gap_spec.cadence_multiplier = 1.5;// nominal_step_ticks = 1 -> max_step = 1
        GapDetector const detector(cfg);

        auto const batch = detector.transform(*series, *clock, EntityId{7}, ClockTicks{kBaseTicks});

        REQUIRE(batch.global_entity_id == EntityId{7});
        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 3});
        REQUIRE_THAT(batch.vertices[0], WithinAbs(0.0f, 1e-6f));
        REQUIRE_THAT(batch.vertices[6], WithinAbs(5.0f, 1e-6f));
    }

    SECTION("TimeSeriesMapper::mapAnalogSeriesWithIndices + segmentByGaps preserves exact clock_time") {
        auto series = std::make_shared<AnalogTimeSeries>(values, values.size());
        series->setTimeFrame(clock);

        SeriesLayout const layout{"ch_0", LayoutTransform{0.0f, 1.0f}, 0};
        auto mapped = CorePlotting::TimeSeriesMapper::mapAnalogSeriesWithIndices(
                *series, layout, *clock, 1.0f, TimeFrameIndex{0}, TimeFrameIndex{5}, ClockTicks{kBaseTicks});

        GapDetector::Config cfg;
        cfg.gap_spec.cadence_multiplier = 1.5;

        auto const batch = GapDetector::segmentByGaps(mapped, cfg, clock.get());

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 3});
        REQUIRE_THAT(batch.vertices[0], WithinAbs(0.0f, 1e-6f));
        REQUIRE_THAT(batch.vertices[6], WithinAbs(5.0f, 1e-6f));
    }
}

TEST_CASE("GapDetector handles non-uniform hardware dropouts and sparse indices on multi-tick clocks",
          "[CorePlotting][GapDetector]") {
    SECTION("Dense series on non-uniform 10-tick clock with 50-tick hardware dropout") {
        std::vector<ClockTicks> const clock_times{
                ClockTicks{0}, ClockTicks{10}, ClockTicks{20}, ClockTicks{30},
                ClockTicks{80}, ClockTicks{90}, ClockTicks{100}};
        auto const clock = std::make_shared<TimeFrame>(clock_times);

        std::vector<float> const values{0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
        AnalogTimeSeries const series(values, values.size());

        // Auto cadence: nominal = 10, multiplier = 1.5 -> max_step = 15
        GapDetector const detector;
        auto const batch = detector.transform(series, *clock);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 4});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{4, 3});
    }

    SECTION("Sparse AnalogTimeSeries on uniform 10-tick clock detects missing indices in ClockTicks") {
        auto const clock = createLinearTimeFrame(20U, 0, 10);// [0, 10, 20, ..., 190]

        std::vector<TimeFrameIndex> const indices{
                TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2},
                TimeFrameIndex{6}, TimeFrameIndex{7}, TimeFrameIndex{8},
                TimeFrameIndex{15}};
        std::vector<float> const values{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f};
        AnalogTimeSeries const series(values, indices);

        // Default auto cadence (nominal = 10, mult = 1.5 -> max_step = 15) and min_segment_length = 2
        // Trailing isolated sample at index 15 (length 1) is discarded.
        GapDetector const detector;
        auto const batch = detector.transform(series, *clock);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 3});
    }

    SECTION("Explicit max_step_ticks bridges moderate jitter while breaking large pauses") {
        std::vector<ClockTicks> const clock_times{
                ClockTicks{0}, ClockTicks{10}, ClockTicks{22}, ClockTicks{33},
                ClockTicks{100}, ClockTicks{112}};
        std::vector<float> const values{0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f};

        GapDetector detector;
        detector.setMaxStepTicks(ClockTicks{15});

        auto const batch = detector.transform(clock_times, values);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 4});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{4, 2});
    }
}

TEST_CASE("GapDetector value_threshold works independently of ignore_gaps and combines with temporal gaps",
          "[CorePlotting][GapDetector]") {
    std::vector<MappedAnalogVertex> const vertices{
            MappedAnalogVertex{0.0f, 0.0f, ClockTicks{0}},
            MappedAnalogVertex{1.0f, 1.0f, ClockTicks{1}},
            MappedAnalogVertex{2.0f, 2.0f, ClockTicks{2}},
            MappedAnalogVertex{3.0f, 20.0f, ClockTicks{3}},// amplitude jump of 18
            MappedAnalogVertex{4.0f, 21.0f, ClockTicks{4}},
            MappedAnalogVertex{5.0f, 22.0f, ClockTicks{5}}};

    SECTION("segmentByGaps honors value_threshold when gap_spec.ignore_gaps is true") {
        GapDetector::Config cfg;
        cfg.gap_spec.ignore_gaps = true;
        cfg.value_threshold = 5.0f;
        cfg.min_segment_length = 2;

        auto const batch = GapDetector::segmentByGaps(vertices, cfg);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 3});
    }

    SECTION("AnalogTimeSeries transform sub-splits contiguous segments by value_threshold") {
        auto const clock = createLinearTimeFrame(6U, 0, 1);
        std::vector<float> const values{0.0f, 1.0f, 2.0f, 20.0f, 21.0f, 22.0f};
        AnalogTimeSeries const series(values, values.size());

        GapDetector detector;
        detector.setValueThreshold(5.0f);
        auto const batch = detector.transform(series, *clock);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 3});
    }

    SECTION("Non-monotonic ClockTicks transition breaks segment") {
        std::vector<MappedAnalogVertex> const non_mono{
                MappedAnalogVertex{0.0f, 1.0f, ClockTicks{10}},
                MappedAnalogVertex{1.0f, 2.0f, ClockTicks{11}},
                MappedAnalogVertex{2.0f, 3.0f, ClockTicks{5}},// backwards step
                MappedAnalogVertex{3.0f, 4.0f, ClockTicks{6}}};

        GapDetector::Config cfg;
        cfg.gap_spec.max_step_ticks = ClockTicks{5};
        auto const batch = GapDetector::segmentByGaps(non_mono, cfg);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 2});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{2, 2});
    }

    SECTION("segmentByGaps preserves bit-cast integer-time X values verbatim") {
        std::int32_t constexpr kBase = 25'000'000;
        std::vector<MappedAnalogVertex> const int_x_verts{
                MappedAnalogVertex{std::bit_cast<float>(kBase + 0), 1.0f, ClockTicks{kBase + 0}},
                MappedAnalogVertex{std::bit_cast<float>(kBase + 1), 2.0f, ClockTicks{kBase + 1}},
                MappedAnalogVertex{std::bit_cast<float>(kBase + 10), 3.0f, ClockTicks{kBase + 10}},
                MappedAnalogVertex{std::bit_cast<float>(kBase + 11), 4.0f, ClockTicks{kBase + 11}}};

        GapDetector::Config cfg;
        cfg.gap_spec.max_step_ticks = ClockTicks{2};
        auto const batch = GapDetector::segmentByGaps(int_x_verts, cfg);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 2});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{2, 2});
        REQUIRE(std::bit_cast<std::int32_t>(batch.vertices[0]) == kBase + 0);
        REQUIRE(std::bit_cast<std::int32_t>(batch.vertices[2]) == kBase + 1);
        REQUIRE(std::bit_cast<std::int32_t>(batch.vertices[4]) == kBase + 10);
        REQUIRE(std::bit_cast<std::int32_t>(batch.vertices[6]) == kBase + 11);
    }
}

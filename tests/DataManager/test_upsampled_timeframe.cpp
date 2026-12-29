/**
 * @file test_upsampled_timeframe.cpp
 * @brief Tests for createLinearTimeFrame(), createDerivedTimeFrame(), and createUpsampledTimeFrame()
 */

#include <catch2/catch_test_macros.hpp>

#include "DataManager/utils/DerivedTimeFrame.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

TEST_CASE("createUpsampledTimeFrame basic upsampling", "[timeframe][upsampling]") {

    SECTION("Factor 4 with evenly spaced source") {
        // Source: [0, 60, 120], factor = 4
        // Expected: [0, 15, 30, 45, 60, 75, 90, 105, 120]
        auto source = std::make_shared<TimeFrame>(std::vector<int>{0, 60, 120});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 4;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 9);

        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(15));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(2)) == ClockTicks(30));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(3)) == ClockTicks(45));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(4)) == ClockTicks(60));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(5)) == ClockTicks(75));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(6)) == ClockTicks(90));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(7)) == ClockTicks(105));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(8)) == ClockTicks(120));
    }

    SECTION("Factor 2 with two entries") {
        // Source: [100, 200], factor = 2
        // Expected: [100, 150, 200]
        auto source = std::make_shared<TimeFrame>(std::vector<int>{100, 200});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 2;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 3);

        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(100));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(150));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(2)) == ClockTicks(200));
    }

    SECTION("Original time points are preserved at correct indices") {
        // Source: [10, 70, 130, 190], factor = 3
        // Output size: (4-1)*3 + 1 = 10
        // Original values appear at indices 0, 3, 6, 9
        auto source = std::make_shared<TimeFrame>(std::vector<int>{10, 70, 130, 190});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 3;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 10);

        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(10));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(3)) == ClockTicks(70));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(6)) == ClockTicks(130));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(9)) == ClockTicks(190));
    }
}

TEST_CASE("createUpsampledTimeFrame rounding behavior", "[timeframe][upsampling]") {

    SECTION("Non-divisor factor rounds to nearest tick") {
        // Source: [0, 100], factor = 3
        // Interpolated: 0, 33.333..., 66.666..., 100
        // Rounded: [0, 33, 67, 100]
        auto source = std::make_shared<TimeFrame>(std::vector<int>{0, 100});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 3;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 4);

        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(33));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(2)) == ClockTicks(67));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(3)) == ClockTicks(100));
    }
}

TEST_CASE("createUpsampledTimeFrame identity factor", "[timeframe][upsampling]") {

    SECTION("Factor 1 returns copy of source") {
        auto source = std::make_shared<TimeFrame>(std::vector<int>{0, 60, 120});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 1;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 3);

        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(60));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(2)) == ClockTicks(120));
    }
}

TEST_CASE("createUpsampledTimeFrame edge cases", "[timeframe][upsampling]") {

    SECTION("Empty source returns empty output") {
        auto source = std::make_shared<TimeFrame>(std::vector<int>{});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 4;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 0);
    }

    SECTION("Single entry source returns single entry") {
        auto source = std::make_shared<TimeFrame>(std::vector<int>{42});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 4;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 1);
        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(42));
    }

    SECTION("Null source returns nullptr") {
        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = nullptr;
        opts.upsampling_factor = 4;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result == nullptr);
    }

    SECTION("Factor <= 0 returns nullptr") {
        auto source = std::make_shared<TimeFrame>(std::vector<int>{0, 60, 120});

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 0;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result == nullptr);

        opts.upsampling_factor = -1;
        result = createUpsampledTimeFrame(opts);
        REQUIRE(result == nullptr);
    }
}

TEST_CASE("createUpsampledTimeFrame output size formula", "[timeframe][upsampling]") {

    SECTION("Output size is (N-1)*factor + 1") {
        std::vector<int> const times = {0, 10, 20, 30, 40};
        auto source = std::make_shared<TimeFrame>(times);

        for (int const factor: {1, 2, 3, 4, 5, 10}) {
            DerivedTimeFrameFromUpsamplingOptions opts;
            opts.source_timeframe = source;
            opts.upsampling_factor = factor;

            auto result = createUpsampledTimeFrame(opts);
            REQUIRE(result != nullptr);

            int const expected_size = (static_cast<int>(times.size()) - 1) * factor + 1;
            CHECK(result->getTotalFrameCount() == expected_size);
        }
    }
}

TEST_CASE("createUpsampledTimeFrame realistic scenario", "[timeframe][upsampling]") {

    SECTION("500Hz camera on 30kHz master clock upsampled 4x") {
        // Camera samples every 60 ticks on a 30kHz clock (= 500Hz)
        // 5 camera frames at ticks: 0, 60, 120, 180, 240
        // Upsampling by 4 → 17 entries at ticks: 0, 15, 30, 45, 60, ..., 240
        std::vector<int> const camera_times = {0, 60, 120, 180, 240};
        auto source = std::make_shared<TimeFrame>(camera_times);

        DerivedTimeFrameFromUpsamplingOptions opts;
        opts.source_timeframe = source;
        opts.upsampling_factor = 4;

        auto result = createUpsampledTimeFrame(opts);
        REQUIRE(result != nullptr);
        REQUIRE(result->getTotalFrameCount() == 17);

        // Check first and last
        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(result->getTimeAtIndex(TimeFrameIndex(16)) == ClockTicks(240));

        // Check spacing is uniform (15 ticks between each)
        for (int i = 0; i < 16; ++i) {
            ClockTicks const t_curr = result->getTimeAtIndex(TimeFrameIndex(i));
            ClockTicks const t_next = result->getTimeAtIndex(TimeFrameIndex(i + 1));
            CHECK(t_next.getValue() - t_curr.getValue() == 15);
        }
    }
}

TEST_CASE("createLinearTimeFrame synthesis and validation", "[timeframe][linear]") {
    SECTION("Positive stride and non-zero start tick") {
        LinearTimeFrameOptions opts;
        opts.count = 5;
        opts.start_tick = 100;
        opts.step_ticks = 20;

        auto const tf = createLinearTimeFrame(opts);
        REQUIRE(tf != nullptr);
        REQUIRE(tf->getTotalFrameCount() == 5);
        CHECK(tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(100));
        CHECK(tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(120));
        CHECK(tf->getTimeAtIndex(TimeFrameIndex(2)) == ClockTicks(140));
        CHECK(tf->getTimeAtIndex(TimeFrameIndex(3)) == ClockTicks(160));
        CHECK(tf->getTimeAtIndex(TimeFrameIndex(4)) == ClockTicks(180));
    }

    SECTION("Negative start tick and single-sample count") {
        auto const neg_tf = createLinearTimeFrame(
                LinearTimeFrameOptions{.count = 4, .start_tick = -50, .step_ticks = 25});
        REQUIRE(neg_tf != nullptr);
        REQUIRE(neg_tf->getTotalFrameCount() == 4);
        CHECK(neg_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(-50));
        CHECK(neg_tf->getTimeAtIndex(TimeFrameIndex(3)) == ClockTicks(25));

        auto const single_tf = createLinearTimeFrame(
                LinearTimeFrameOptions{.count = 1, .start_tick = 777, .step_ticks = 1000});
        REQUIRE(single_tf != nullptr);
        REQUIRE(single_tf->getTotalFrameCount() == 1);
        CHECK(single_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(777));
    }

    SECTION("Rejects invalid counts, non-positive strides, cap violations, and 64-bit overflow") {
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{.count = 0}) == nullptr);
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{.count = -5}) == nullptr);
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{.count = 10'000'001}) == nullptr);
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{.count = 5, .step_ticks = 0}) == nullptr);
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{.count = 5, .step_ticks = -2}) == nullptr);

        // (count - 1) * step_ticks overflows int64_t
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{
                      .count = 100,
                      .start_tick = 0,
                      .step_ticks = std::numeric_limits<std::int64_t>::max() / 10}) == nullptr);

        // start_tick + (count - 1) * step_ticks overflows int64_t
        CHECK(createLinearTimeFrame(LinearTimeFrameOptions{
                      .count = 3,
                      .start_tick = std::numeric_limits<std::int64_t>::max() - 1,
                      .step_ticks = 1}) == nullptr);
    }
}

TEST_CASE("createDerivedTimeFrame uses stored indices against source_timeframe and guards bounds",
          "[timeframe][derived]") {
    auto const master_clock = std::make_shared<TimeFrame>(
            std::vector<ClockTicks>{
                    ClockTicks{0},
                    ClockTicks{100},
                    ClockTicks{250},
                    ClockTicks{400},
                    ClockTicks{900}});

    SECTION("Intervals sample source_timeframe even when interval_series is unbound or on an empty stub clock") {
        auto intervals = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{1}},
                        TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{4}}});
        // Attach an unrelated empty stub clock to verify source_timeframe is sampled via stored indices
        intervals->setTimeFrame(std::make_shared<TimeFrame>());

        DerivedTimeFrameFromIntervalsOptions start_opts;
        start_opts.source_timeframe = master_clock;
        start_opts.interval_series = intervals;
        start_opts.edge = IntervalEdge::START;

        auto const start_tf = createDerivedTimeFrame(start_opts);
        REQUIRE(start_tf != nullptr);
        REQUIRE(start_tf->getTotalFrameCount() == 2);
        CHECK(start_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(start_tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(400));

        DerivedTimeFrameFromIntervalsOptions end_opts = start_opts;
        end_opts.edge = IntervalEdge::END;

        auto const end_tf = createDerivedTimeFrame(end_opts);
        REQUIRE(end_tf != nullptr);
        REQUIRE(end_tf->getTotalFrameCount() == 2);
        CHECK(end_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(100));
        CHECK(end_tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(900));
    }

    SECTION("Intervals reject null, empty, empty source_timeframe, and out-of-bounds indices") {
        auto const valid_intervals = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{2}}});
        auto const empty_intervals = std::make_shared<DigitalIntervalSeries>();
        auto const empty_clock = std::make_shared<TimeFrame>();

        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                      .source_timeframe = nullptr,
                      .interval_series = valid_intervals}) == nullptr);
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                      .source_timeframe = master_clock,
                      .interval_series = nullptr}) == nullptr);
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                      .source_timeframe = master_clock,
                      .interval_series = empty_intervals}) == nullptr);
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                      .source_timeframe = empty_clock,
                      .interval_series = valid_intervals}) == nullptr);

        auto const oob_intervals = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{5}}});
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                      .source_timeframe = master_clock,
                      .interval_series = oob_intervals,
                      .edge = IntervalEdge::END}) == nullptr);
    }

    SECTION("Events sample source_timeframe and reject relative-time or out-of-bounds event series") {
        auto events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{4}});
        events->setTimeFrame(std::make_shared<TimeFrame>());

        auto const derived = createDerivedTimeFrame(DerivedTimeFrameFromEventsOptions{
                .source_timeframe = master_clock,
                .event_series = events});
        REQUIRE(derived != nullptr);
        REQUIRE(derived->getTotalFrameCount() == 3);
        CHECK(derived->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(derived->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(250));
        CHECK(derived->getTimeAtIndex(TimeFrameIndex(2)) == ClockTicks(900));

        // Relative-time series must return nullptr without throwing std::runtime_error
        auto const relative_events = DigitalEventSeries::createFromRelativeClockTicks(
                std::vector<ClockTicks>{ClockTicks{-5}, ClockTicks{0}, ClockTicks{10}});
        REQUIRE(relative_events != nullptr);
        REQUIRE(relative_events->storesRelativeTimes());
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromEventsOptions{
                      .source_timeframe = master_clock,
                      .event_series = relative_events}) == nullptr);

        // Out-of-bounds index (>= 5) must return nullptr instead of fabricating ClockTicks(0)
        auto const oob_events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{5}});
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromEventsOptions{
                      .source_timeframe = master_clock,
                      .event_series = oob_events}) == nullptr);
    }

    SECTION("Rejects non-monotonic derived ClockTicks from nested overlapping interval ends or unsorted source clocks") {
        // Nested overlapping intervals: [0, 4] (ticks [0, 900]) and [1, 2] (ticks [100, 250]).
        // START edges [0, 100] are monotonic -> valid; END edges [900, 250] decrease -> nullptr.
        auto const nested_overlapping = DigitalIntervalSeries::createOverlapping(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{4}},
                        TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{2}}},
                master_clock);
        REQUIRE(nested_overlapping != nullptr);
        REQUIRE(nested_overlapping->size() == 2U);

        auto const start_tf = createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                .source_timeframe = master_clock,
                .interval_series = nested_overlapping,
                .edge = IntervalEdge::START});
        REQUIRE(start_tf != nullptr);
        CHECK(start_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
        CHECK(start_tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(100));

        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                      .source_timeframe = master_clock,
                      .interval_series = nested_overlapping,
                      .edge = IntervalEdge::END}) == nullptr);

        // Overlapping intervals whose END edges are non-decreasing ([0, 2] -> 250, [1, 4] -> 900) remain valid
        auto const ordered_overlapping = DigitalIntervalSeries::createOverlapping(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{2}},
                        TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{4}}},
                master_clock);

        auto const ordered_end_tf = createDerivedTimeFrame(DerivedTimeFrameFromIntervalsOptions{
                .source_timeframe = master_clock,
                .interval_series = ordered_overlapping,
                .edge = IntervalEdge::END});
        REQUIRE(ordered_end_tf != nullptr);
        CHECK(ordered_end_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(250));
        CHECK(ordered_end_tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(900));

        // Unsorted source_timeframe sampled by events or upsampled must also return nullptr
        auto const unsorted_source = std::make_shared<TimeFrame>(
                std::vector<ClockTicks>{ClockTicks{0}, ClockTicks{500}, ClockTicks{100}});
        auto const all_events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
        CHECK(createDerivedTimeFrame(DerivedTimeFrameFromEventsOptions{
                      .source_timeframe = unsorted_source,
                      .event_series = all_events}) == nullptr);
        CHECK(createUpsampledTimeFrame(DerivedTimeFrameFromUpsamplingOptions{
                      .source_timeframe = unsorted_source,
                      .upsampling_factor = 2}) == nullptr);
    }
}

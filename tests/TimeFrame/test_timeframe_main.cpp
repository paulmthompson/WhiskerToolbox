/**
 * @file test_timeframe_main.cpp
 * @brief Unit tests for core `TimeFrame` lookup and `ClockLookupMode` resolution behavior.
 */
#include "TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <vector>

TEST_CASE("TimeFrame Library Test Runner", "[timeframe]") {
    REQUIRE(true);
}

TEST_CASE("TimeFrame::resolveIndexAtTime handles Nearest and Exact modes", "[timeframe][resolve]") {
    SECTION("Empty TimeFrame returns nullopt for both Nearest and Exact") {
        TimeFrame const empty_tf;

        CHECK_FALSE(empty_tf.resolveIndexAtTime(ClockTicks{0}).has_value());
        CHECK_FALSE(empty_tf.resolveIndexAtTime(ClockTicks{0}, ClockLookupMode::Nearest).has_value());
        CHECK_FALSE(empty_tf.resolveIndexAtTime(ClockTicks{0}, ClockLookupMode::Exact).has_value());
        CHECK_FALSE(empty_tf.resolveIndexAtTime(ClockTicks{42}, ClockLookupMode::Nearest).has_value());
        CHECK_FALSE(empty_tf.resolveIndexAtTime(ClockTicks{-10}, ClockLookupMode::Exact).has_value());
    }

    SECTION("Single-frame TimeFrame resolves exact hits and clamps Nearest") {
        TimeFrame const single_tf(std::vector<ClockTicks>{ClockTicks{100}});

        CHECK(single_tf.resolveIndexAtTime(ClockTicks{100}) == TimeFrameIndex{0});
        CHECK(single_tf.resolveIndexAtTime(ClockTicks{100}, ClockLookupMode::Exact) == TimeFrameIndex{0});

        CHECK(single_tf.resolveIndexAtTime(ClockTicks{50}, ClockLookupMode::Nearest) == TimeFrameIndex{0});
        CHECK(single_tf.resolveIndexAtTime(ClockTicks{150}, ClockLookupMode::Nearest) == TimeFrameIndex{0});

        CHECK_FALSE(single_tf.resolveIndexAtTime(ClockTicks{99}, ClockLookupMode::Exact).has_value());
        CHECK_FALSE(single_tf.resolveIndexAtTime(ClockTicks{101}, ClockLookupMode::Exact).has_value());
    }

    SECTION("Uniform clock resolves exact hits, nearest neighbors, midpoint ties, and clamping") {
        // Frames at ticks: 10, 20, 30, 40
        TimeFrame const tf(std::vector<ClockTicks>{
                ClockTicks{10}, ClockTicks{20}, ClockTicks{30}, ClockTicks{40}});

        // Exact hits (default Nearest and explicit Exact)
        CHECK(tf.resolveIndexAtTime(ClockTicks{10}) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{20}) == TimeFrameIndex{1});
        CHECK(tf.resolveIndexAtTime(ClockTicks{40}) == TimeFrameIndex{3});
        CHECK(tf.resolveIndexAtTime(ClockTicks{10}, ClockLookupMode::Exact) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{30}, ClockLookupMode::Exact) == TimeFrameIndex{2});
        CHECK(tf.resolveIndexAtTime(ClockTicks{40}, ClockLookupMode::Exact) == TimeFrameIndex{3});

        // Interior points: closer to preceding vs closer to following
        CHECK(tf.resolveIndexAtTime(ClockTicks{14}) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{16}) == TimeFrameIndex{1});

        // Exact midpoint breaks ties toward the preceding frame
        CHECK(tf.resolveIndexAtTime(ClockTicks{15}) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{25}) == TimeFrameIndex{1});
        CHECK(tf.resolveIndexAtTime(ClockTicks{35}) == TimeFrameIndex{2});

        // Out-of-bounds clamping in Nearest mode
        CHECK(tf.resolveIndexAtTime(ClockTicks{-100}) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{9}) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{41}) == TimeFrameIndex{3});
        CHECK(tf.resolveIndexAtTime(ClockTicks{10000}) == TimeFrameIndex{3});

        // Non-matching queries return nullopt in Exact mode
        CHECK_FALSE(tf.resolveIndexAtTime(ClockTicks{9}, ClockLookupMode::Exact).has_value());
        CHECK_FALSE(tf.resolveIndexAtTime(ClockTicks{15}, ClockLookupMode::Exact).has_value());
        CHECK_FALSE(tf.resolveIndexAtTime(ClockTicks{41}, ClockLookupMode::Exact).has_value());
    }

    SECTION("Non-uniform clock with dropout gap") {
        // 0, 33, 66, [gap], 50000, 50033
        TimeFrame const tf(std::vector<ClockTicks>{
                ClockTicks{0},
                ClockTicks{33},
                ClockTicks{66},
                ClockTicks{50000},
                ClockTicks{50033}});

        CHECK(tf.resolveIndexAtTime(ClockTicks{1000}, ClockLookupMode::Nearest) == TimeFrameIndex{2});
        CHECK(tf.resolveIndexAtTime(ClockTicks{49000}, ClockLookupMode::Nearest) == TimeFrameIndex{3});
        CHECK_FALSE(tf.resolveIndexAtTime(ClockTicks{1000}, ClockLookupMode::Exact).has_value());
        CHECK_FALSE(tf.resolveIndexAtTime(ClockTicks{49000}, ClockLookupMode::Exact).has_value());
        CHECK(tf.resolveIndexAtTime(ClockTicks{50000}, ClockLookupMode::Exact) == TimeFrameIndex{3});
    }

    SECTION("Negative timestamps and extreme int64 values do not overflow") {
        constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
        constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
        // Symmetric around 0: |-2^63 + 11| == |2^63 - 11|
        TimeFrame const tf(std::vector<ClockTicks>{
                ClockTicks{kMin + 11},
                ClockTicks{kMax - 10}});

        CHECK(tf.resolveIndexAtTime(ClockTicks{kMin + 11}, ClockLookupMode::Exact) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{kMax - 10}, ClockLookupMode::Exact) == TimeFrameIndex{1});
        CHECK(tf.resolveIndexAtTime(ClockTicks{-1}, ClockLookupMode::Nearest) == TimeFrameIndex{0});
        CHECK(tf.resolveIndexAtTime(ClockTicks{1}, ClockLookupMode::Nearest) == TimeFrameIndex{1});
        CHECK(tf.resolveIndexAtTime(ClockTicks{0}, ClockLookupMode::Nearest) == TimeFrameIndex{0});
    }
}

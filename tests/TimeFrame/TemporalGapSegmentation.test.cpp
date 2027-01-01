/**
 * @file TemporalGapSegmentation.test.cpp
 * @brief Unit tests for TimeFrame::ClockStepSummary, TimeIndexStorage::isDense, and ClockTicks gap segmentation.
 */
#include "TemporalGapSegmentation.hpp"

#include "TimeFrame.hpp"
#include "TimeIndexStorage.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <vector>

using Neuralyzer::Time::ClockTicksGapSpec;
using Neuralyzer::Time::ContiguousIndexSegment;
using Neuralyzer::Time::partitionContiguousSegments;
using Neuralyzer::Time::resolveMaxStepTicks;

TEST_CASE("TimeFrame::stepSummary computes regularity and nominal cadence across clock shapes",
          "[timeframe][gap_segmentation]") {
    SECTION("Empty and single-frame TimeFrames") {
        TimeFrame const empty_tf;
        CHECK(empty_tf.stepSummary().is_uniform);
        CHECK(empty_tf.stepSummary().min_step_ticks == ClockTicks{0});
        CHECK(empty_tf.stepSummary().nominal_step_ticks == ClockTicks{0});
        CHECK(empty_tf.stepSummary().max_step_ticks == ClockTicks{0});

        TimeFrame const single_tf(std::vector<ClockTicks>{ClockTicks{42}});
        CHECK(single_tf.stepSummary().is_uniform);
        CHECK(single_tf.stepSummary().min_step_ticks == ClockTicks{0});
        CHECK(single_tf.stepSummary().nominal_step_ticks == ClockTicks{0});
        CHECK(single_tf.stepSummary().max_step_ticks == ClockTicks{0});
    }

    SECTION("Uniform unit-stride and multi-tick clocks") {
        auto const unit_tf = createLinearTimeFrame(100, 0, 1);
        REQUIRE(unit_tf != nullptr);
        CHECK(unit_tf->stepSummary().is_uniform);
        CHECK(unit_tf->stepSummary().min_step_ticks == ClockTicks{1});
        CHECK(unit_tf->stepSummary().nominal_step_ticks == ClockTicks{1});
        CHECK(unit_tf->stepSummary().max_step_ticks == ClockTicks{1});

        TimeFrame const cam_tf(std::vector<int>{100, 160, 220, 280, 340});
        CHECK(cam_tf.stepSummary().is_uniform);
        CHECK(cam_tf.stepSummary().min_step_ticks == ClockTicks{60});
        CHECK(cam_tf.stepSummary().nominal_step_ticks == ClockTicks{60});
        CHECK(cam_tf.stepSummary().max_step_ticks == ClockTicks{60});
    }

    SECTION("Non-uniform clock with hardware dropout preserves median nominal cadence") {
        // 30 fps (~33 ms) with a 50-second pause between frames 2 and 3
        TimeFrame const dropout_tf(std::vector<ClockTicks>{
                ClockTicks{0},
                ClockTicks{33},
                ClockTicks{66},
                ClockTicks{50000},
                ClockTicks{50033},
                ClockTicks{50066}});
        CHECK_FALSE(dropout_tf.stepSummary().is_uniform);
        CHECK(dropout_tf.stepSummary().min_step_ticks == ClockTicks{33});
        CHECK(dropout_tf.stepSummary().nominal_step_ticks == ClockTicks{33});
        CHECK(dropout_tf.stepSummary().max_step_ticks == ClockTicks{49934});
    }

    SECTION("Jittered clock computes exact median cadence") {
        // Deltas: 32, 34, 33, 32, 34 -> sorted: 32, 32, 33, 34, 34 -> median = 33
        TimeFrame const jitter_tf(std::vector<ClockTicks>{
                ClockTicks{0},
                ClockTicks{32},
                ClockTicks{66},
                ClockTicks{99},
                ClockTicks{131},
                ClockTicks{165}});
        CHECK_FALSE(jitter_tf.stepSummary().is_uniform);
        CHECK(jitter_tf.stepSummary().min_step_ticks == ClockTicks{32});
        CHECK(jitter_tf.stepSummary().nominal_step_ticks == ClockTicks{33});
        CHECK(jitter_tf.stepSummary().max_step_ticks == ClockTicks{34});
    }

    SECTION("Duplicate timestamps mark non-uniform and ignore zero deltas in nominal cadence") {
        TimeFrame const dup_tf(std::vector<ClockTicks>{
                ClockTicks{0}, ClockTicks{0}, ClockTicks{10}, ClockTicks{20}});
        CHECK_FALSE(dup_tf.stepSummary().is_uniform);
        CHECK(dup_tf.stepSummary().min_step_ticks == ClockTicks{0});
        CHECK(dup_tf.stepSummary().nominal_step_ticks == ClockTicks{10});
        CHECK(dup_tf.stepSummary().max_step_ticks == ClockTicks{10});
    }

    SECTION("Large non-uniform clock (> 65536 steps) uses deterministic bounded median") {
        std::vector<ClockTicks> ticks;
        ticks.reserve(70000U);
        std::int64_t t = 0;
        for (std::size_t i = 0U; i < 70000U; ++i) {
            ticks.emplace_back(t);
            t += (i == 35000U) ? 10000 : 10;
        }
        TimeFrame const big_tf(std::move(ticks));
        CHECK_FALSE(big_tf.stepSummary().is_uniform);
        CHECK(big_tf.stepSummary().min_step_ticks == ClockTicks{10});
        CHECK(big_tf.stepSummary().nominal_step_ticks == ClockTicks{10});
        CHECK(big_tf.stepSummary().max_step_ticks == ClockTicks{10000});
    }
}

TEST_CASE("TimeIndexStorage::isDense distinguishes dense vs sparse storage",
          "[timeframe][gap_segmentation]") {
    DenseTimeIndexStorage const dense(TimeFrameIndex{0}, 10U);
    SparseTimeIndexStorage const sparse({TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{5}});
    CHECK(dense.isDense());
    CHECK_FALSE(sparse.isDense());
}

TEST_CASE("resolveMaxStepTicks handles auto cadence, explicit ticks, ignore_gaps, and clockless fallback",
          "[timeframe][gap_segmentation]") {
    auto const unit_tf = createLinearTimeFrame(10, 0, 1);
    auto const cam_tf = createLinearTimeFrame(10, 0, 33);

    // 1.5x floor on nominal = 1 gives 1 (so a 1-frame missing gap of delta=2 is detected)
    CHECK(resolveMaxStepTicks(ClockTicksGapSpec{}, unit_tf.get()) == ClockTicks{1});
    // 1.5x floor on nominal = 33 gives 49 (tolerates jitter up to 49, detects 66-tick dropout)
    CHECK(resolveMaxStepTicks(ClockTicksGapSpec{}, cam_tf.get()) == ClockTicks{49});

    // Explicit ClockTicks override
    ClockTicksGapSpec const explicit_spec{.max_step_ticks = ClockTicks{150}};
    CHECK(resolveMaxStepTicks(explicit_spec, cam_tf.get()) == ClockTicks{150});

    // Negative explicit ticks clamp to 0
    ClockTicksGapSpec const neg_spec{.max_step_ticks = ClockTicks{-5}};
    CHECK(resolveMaxStepTicks(neg_spec, cam_tf.get()) == ClockTicks{0});

    // ignore_gaps returns nullopt
    ClockTicksGapSpec const ignore_spec{.ignore_gaps = true};
    CHECK_FALSE(resolveMaxStepTicks(ignore_spec, cam_tf.get()).has_value());

    // Clockless fallback uses nominal = 1
    CHECK(resolveMaxStepTicks(ClockTicksGapSpec{}, nullptr) == ClockTicks{1});
    ClockTicksGapSpec const wide_mult{.cadence_multiplier = 3.0};
    CHECK(resolveMaxStepTicks(wide_mult, nullptr) == ClockTicks{3});

    // Multiplier < 1.0 or NaN clamps to 1.0
    ClockTicksGapSpec const nan_mult{.cadence_multiplier = std::numeric_limits<double>::quiet_NaN()};
    CHECK(resolveMaxStepTicks(nan_mult, cam_tf.get()) == ClockTicks{33});
}

TEST_CASE("partitionContiguousSegments splits container gaps and clock-level hardware dropouts",
          "[timeframe][gap_segmentation]") {
    SECTION("Empty and single-element storage") {
        auto const tf = createLinearTimeFrame(10, 0, 10);
        DenseTimeIndexStorage const empty_s(TimeFrameIndex{0}, 0U);
        DenseTimeIndexStorage const one_s(TimeFrameIndex{3}, 1U);
        CHECK(partitionContiguousSegments(empty_s, tf.get()).empty());
        CHECK(partitionContiguousSegments(one_s, tf.get()) ==
              std::vector<ContiguousIndexSegment>{{0U, 1U}});
    }

    SECTION("Dense storage on uniform or bounded-jitter clock returns single segment in O(1)") {
        auto const uniform_tf = createLinearTimeFrame(100, 0, 60);
        DenseTimeIndexStorage const dense(TimeFrameIndex{10}, 50U);
        CHECK(partitionContiguousSegments(dense, uniform_tf.get()) ==
              std::vector<ContiguousIndexSegment>{{0U, 50U}});

        // Jittered 33 +/- 1 ticks (max_step 34 <= resolved 49) -> single contiguous segment
        TimeFrame const jitter_tf(std::vector<ClockTicks>{
                ClockTicks{0}, ClockTicks{32}, ClockTicks{66}, ClockTicks{99}, ClockTicks{131}});
        DenseTimeIndexStorage const jitter_dense(TimeFrameIndex{0}, 5U);
        CHECK(partitionContiguousSegments(jitter_dense, &jitter_tf) ==
              std::vector<ContiguousIndexSegment>{{0U, 5U}});
    }

    SECTION("DenseTimeIndexStorage on non-uniform TimeFrame detects hardware dropout") {
        // Storage indices are dense (0..5), yet physical ClockTicks jump 66 -> 50000
        TimeFrame const dropout_tf(std::vector<ClockTicks>{
                ClockTicks{0},
                ClockTicks{33},
                ClockTicks{66},
                ClockTicks{50000},
                ClockTicks{50033},
                ClockTicks{50066}});
        DenseTimeIndexStorage const dense(TimeFrameIndex{0}, 6U);

        auto const segs = partitionContiguousSegments(dense, &dropout_tf);
        REQUIRE(segs.size() == 2U);
        CHECK(segs[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 3U});
        CHECK(segs[1] == ContiguousIndexSegment{.begin_idx = 3U, .end_idx = 6U});
    }

    SECTION("SparseTimeIndexStorage catches single-frame missing gap on unit-stride clock") {
        auto const unit_tf = createLinearTimeFrame(20, 0, 1);
        SparseTimeIndexStorage const sparse({TimeFrameIndex{0},
                                             TimeFrameIndex{1},
                                             TimeFrameIndex{3},// missing frame 2
                                             TimeFrameIndex{4},
                                             TimeFrameIndex{10}});

        auto const segs = partitionContiguousSegments(sparse, unit_tf.get());
        REQUIRE(segs.size() == 3U);
        CHECK(segs[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 2U});
        CHECK(segs[1] == ContiguousIndexSegment{.begin_idx = 2U, .end_idx = 4U});
        CHECK(segs[2] == ContiguousIndexSegment{.begin_idx = 4U, .end_idx = 5U});
    }

    SECTION("Explicit ClockTicks threshold bridges short gaps while breaking large gaps") {
        // 60 ticks/frame camera clock; indices {0, 1, 3, 4, 8, 9}
        // Physical ticks: {0, 60, 180, 240, 480, 540}
        // Steps: 60, 120, 60, 240, 60
        auto const cam_tf = createLinearTimeFrame(20, 0, 60);
        SparseTimeIndexStorage const sparse({TimeFrameIndex{0},
                                             TimeFrameIndex{1},
                                             TimeFrameIndex{3},// 120 ticks (<= 150 -> bridged)
                                             TimeFrameIndex{4},
                                             TimeFrameIndex{8},// 240 ticks (> 150 -> gap!)
                                             TimeFrameIndex{9}});

        ClockTicksGapSpec const spec{.max_step_ticks = ClockTicks{150}};
        auto const segs = partitionContiguousSegments(sparse, cam_tf.get(), spec);
        REQUIRE(segs.size() == 2U);
        CHECK(segs[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 4U});
        CHECK(segs[1] == ContiguousIndexSegment{.begin_idx = 4U, .end_idx = 6U});
    }

    SECTION("ignore_gaps disables splitting and clockless fallback uses 1 tick per index") {
        SparseTimeIndexStorage const sparse({TimeFrameIndex{0},
                                             TimeFrameIndex{1},
                                             TimeFrameIndex{50}});

        ClockTicksGapSpec const ignore_spec{.ignore_gaps = true};
        CHECK(partitionContiguousSegments(sparse, nullptr, ignore_spec) ==
              std::vector<ContiguousIndexSegment>{{0U, 3U}});

        // Clockless default: delta=1 contiguous, delta=49 splits
        auto const segs = partitionContiguousSegments(sparse, nullptr);
        REQUIRE(segs.size() == 2U);
        CHECK(segs[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 2U});
        CHECK(segs[1] == ContiguousIndexSegment{.begin_idx = 2U, .end_idx = 3U});
    }

    SECTION("Out-of-range indices linearly extrapolate at boundary clock stride rather than unit stride") {
        // 40-frame clock with 10-tick stride (0, 10, ..., 390); 80 dense indices (0..79)
        auto const stride10_tf = createLinearTimeFrame(40, 0, 10);
        DenseTimeIndexStorage const extended(TimeFrameIndex{0}, 80U);

        // max_step_ticks = 8 < stride 10: every adjacent pair (including 40..79) exceeds 8 ticks
        ClockTicksGapSpec const tight_spec{.max_step_ticks = ClockTicks{8}};
        auto const tight_segs = partitionContiguousSegments(extended, stride10_tf.get(), tight_spec);
        REQUIRE(tight_segs.size() == 80U);
        CHECK(tight_segs.front() == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 1U});
        CHECK(tight_segs.back() == ContiguousIndexSegment{.begin_idx = 79U, .end_idx = 80U});

        // max_step_ticks = 10 == stride 10: smooth linear boundary extrapolation keeps [0, 80) unbroken
        ClockTicksGapSpec const match_spec{.max_step_ticks = ClockTicks{10}};
        auto const match_segs = partitionContiguousSegments(extended, stride10_tf.get(), match_spec);
        CHECK(match_segs == std::vector<ContiguousIndexSegment>{{0U, 80U}});
    }
}

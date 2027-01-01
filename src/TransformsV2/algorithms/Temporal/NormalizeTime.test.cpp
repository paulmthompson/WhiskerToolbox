/**
 * @file NormalizeTime.test.cpp
 * @brief Unit tests for temporal normalization and clock-tick event-shifting transforms
 */

#include "TransformsV2/algorithms/Temporal/NormalizeTime.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

namespace {

struct StrideClockSpec {
    std::size_t count;
    int stride;
};

[[nodiscard]] std::shared_ptr<TimeFrame> makeStrideTimeFrame(StrideClockSpec spec) {
    std::vector<int> ticks(spec.count);
    for (std::size_t i = 0; i < spec.count; ++i) {
        ticks[i] = static_cast<int>(i) * spec.stride;
    }
    return std::make_shared<TimeFrame>(ticks);
}

}// namespace

TEST_CASE("ShiftDigitalEventSeries converts shifted ClockTicks back to TimeFrameIndex",
          "[transforms][v2][temporal][shift_digital_event_series]") {
    ComputeContext const ctx;

    SECTION("Non-unit-stride TimeFrame maps positive and negative tick offsets into valid indices") {
        auto const tf = makeStrideTimeFrame(StrideClockSpec{.count = 40U, .stride = 10});
        DigitalEventSeries input(std::vector<TimeFrameIndex>{
                TimeFrameIndex{2}, TimeFrameIndex{7}, TimeFrameIndex{15}});
        input.setTimeFrame(tf);

        auto const forward = shiftDigitalEventSeries(
                input, ShiftDigitalEventSeriesParams{.offset = 20}, ctx);
        REQUIRE(forward != nullptr);
        REQUIRE(forward->getTimeFrame() == tf);
        REQUIRE(forward->size() == 3U);
        CHECK(forward->getStoredEvent(0) == TimeFrameIndex{4});
        CHECK(forward->getStoredEvent(1) == TimeFrameIndex{9});
        CHECK(forward->getStoredEvent(2) == TimeFrameIndex{17});

        std::vector<ClockTicks> forward_ticks;
        for (auto const & ev: forward->view()) {
            forward_ticks.push_back(ev.time());
        }
        CHECK(forward_ticks == std::vector<ClockTicks>{
                                       ClockTicks{40}, ClockTicks{90}, ClockTicks{170}});

        auto const backward = shiftDigitalEventSeries(
                input, ShiftDigitalEventSeriesParams{.offset = -20}, ctx);
        REQUIRE(backward != nullptr);
        REQUIRE(backward->size() == 3U);
        CHECK(backward->getStoredEvent(0) == TimeFrameIndex{0});
        CHECK(backward->getStoredEvent(1) == TimeFrameIndex{5});
        CHECK(backward->getStoredEvent(2) == TimeFrameIndex{13});
    }

    SECTION("Relative-time series shifts relative ClockTicks directly without a TimeFrame") {
        auto const rel_in = DigitalEventSeries::createFromRelativeClockTicks(
                {ClockTicks{-15}, ClockTicks{0}, ClockTicks{25}},
                {EntityId{1}, EntityId{2}, EntityId{3}});

        auto const shifted = shiftDigitalEventSeries(
                *rel_in, ShiftDigitalEventSeriesParams{.offset = 10}, ctx);
        REQUIRE(shifted != nullptr);
        REQUIRE(shifted->storesRelativeTimes());
        REQUIRE(shifted->size() == 3U);

        std::vector<ClockTicks> out_ticks;
        for (auto const & ev: shifted->view()) {
            out_ticks.push_back(ev.time());
        }
        CHECK(out_ticks == std::vector<ClockTicks>{
                                   ClockTicks{-5}, ClockTicks{10}, ClockTicks{35}});
    }

    SECTION("Boundary-clamped collisions emit PiecewiseRunMap merging collided source events") {
        using Neuralyzer::Entity::Lineage::MappingDescriptor;
        using Neuralyzer::Entity::Lineage::tryMapDstToSrcIndices;

        auto const tf = makeStrideTimeFrame(StrideClockSpec{.count = 10U, .stride = 10});
        // Events at ticks 20, 80, 90 shifted by +25 -> ticks 45 (idx 4), 105 (idx 9), 115 (idx 9)
        DigitalEventSeries input(std::vector<TimeFrameIndex>{
                TimeFrameIndex{2}, TimeFrameIndex{8}, TimeFrameIndex{9}});
        input.setTimeFrame(tf);

        std::optional<MappingDescriptor> emitted;
        ComputeContext mapping_ctx;
        mapping_ctx.output_mapping = &emitted;

        auto const shifted = shiftDigitalEventSeries(
                input, ShiftDigitalEventSeriesParams{.offset = 25}, mapping_ctx);
        REQUIRE(shifted != nullptr);
        REQUIRE(shifted->size() == 2U);
        CHECK(shifted->getStoredEvent(0) == TimeFrameIndex{4});
        CHECK(shifted->getStoredEvent(1) == TimeFrameIndex{9});

        REQUIRE(emitted.has_value());
        if (emitted.has_value()) {
            std::vector<std::size_t> src0;
            std::vector<std::size_t> src1;
            REQUIRE(tryMapDstToSrcIndices(*emitted, 0U, src0));
            REQUIRE(tryMapDstToSrcIndices(*emitted, 1U, src1));
            CHECK(src0 == std::vector<std::size_t>{0U});
            CHECK(src1 == std::vector<std::size_t>{1U, 2U});
        }
    }

    SECTION("Absolute-time series without a TimeFrame rejects non-empty shift/normalization cleanly") {
        DigitalEventSeries non_empty_no_clock(std::vector<TimeFrameIndex>{TimeFrameIndex{3}});
        CHECK(shiftDigitalEventSeries(
                      non_empty_no_clock, ShiftDigitalEventSeriesParams{.offset = 5}, ctx) ==
              nullptr);
        CHECK(normalizeDigitalEventSeriesRelative(
                      non_empty_no_clock,
                      NormalizeTimeParamsV2{.alignment_time = ClockTicks{5}},
                      ctx) == nullptr);

        DigitalEventSeries const empty_no_clock;
        auto const empty_shifted = shiftDigitalEventSeries(
                empty_no_clock, ShiftDigitalEventSeriesParams{.offset = 5}, ctx);
        REQUIRE(empty_shifted != nullptr);
        CHECK(empty_shifted->size() == 0U);

        auto const empty_rel = normalizeDigitalEventSeriesRelative(
                empty_no_clock,
                NormalizeTimeParamsV2{.alignment_time = ClockTicks{5}},
                ctx);
        REQUIRE(empty_rel != nullptr);
        CHECK(empty_rel->storesRelativeTimes());
        CHECK(empty_rel->size() == 0U);
    }

    SECTION("NormalizeDigitalEventSeriesRelative emits exact PiecewiseRunMap when short TimeFrame collapses out-of-range events") {
        using Neuralyzer::Entity::Lineage::AffineBijection1To1;
        using Neuralyzer::Entity::Lineage::MappingDescriptor;
        using Neuralyzer::Entity::Lineage::tryMapDstToSrcIndices;

        // Monotonic in-bounds input emits compact O(1) AffineBijection1To1
        auto const full_tf = makeStrideTimeFrame(StrideClockSpec{.count = 30U, .stride = 10});
        DigitalEventSeries in_bounds(std::vector<TimeFrameIndex>{
                TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{5}});
        in_bounds.setTimeFrame(full_tf);

        std::optional<MappingDescriptor> bijective_map;
        ComputeContext bijective_ctx;
        bijective_ctx.output_mapping = &bijective_map;
        auto const rel_bijective = normalizeDigitalEventSeriesRelative(
                in_bounds, NormalizeTimeParamsV2{.alignment_time = ClockTicks{5}}, bijective_ctx);
        REQUIRE(rel_bijective != nullptr);
        REQUIRE(rel_bijective->size() == 3U);
        REQUIRE(bijective_map.has_value());
        if (bijective_map.has_value()) {
            CHECK(std::holds_alternative<AffineBijection1To1>(*bijective_map));
        }

        // Short 4-frame TimeFrame maps out-of-range events (13, 15, 22) to ClockTicks{0},
        // causing RelativeOwningDigitalEventStorage to reorder and deduplicate them ahead of in-bounds events.
        auto const short_tf = makeStrideTimeFrame(StrideClockSpec{.count = 4U, .stride = 10});
        DigitalEventSeries out_of_range(std::vector<TimeFrameIndex>{
                TimeFrameIndex{1},
                TimeFrameIndex{2},
                TimeFrameIndex{13},
                TimeFrameIndex{15},
                TimeFrameIndex{22}});
        out_of_range.setTimeFrame(short_tf);

        std::optional<MappingDescriptor> collapsed_map;
        ComputeContext collapsed_ctx;
        collapsed_ctx.output_mapping = &collapsed_map;
        auto const rel_collapsed = normalizeDigitalEventSeriesRelative(
                out_of_range, NormalizeTimeParamsV2{.alignment_time = ClockTicks{0}}, collapsed_ctx);
        REQUIRE(rel_collapsed != nullptr);
        REQUIRE(rel_collapsed->size() == 3U);
        CHECK(rel_collapsed->getStoredRelativeEvent(0U) == ClockTicks{0});
        CHECK(rel_collapsed->getStoredRelativeEvent(1U) == ClockTicks{10});
        CHECK(rel_collapsed->getStoredRelativeEvent(2U) == ClockTicks{20});

        REQUIRE(collapsed_map.has_value());
        if (collapsed_map.has_value()) {
            std::vector<std::size_t> src0;
            std::vector<std::size_t> src1;
            std::vector<std::size_t> src2;
            REQUIRE(tryMapDstToSrcIndices(*collapsed_map, 0U, src0));
            REQUIRE(tryMapDstToSrcIndices(*collapsed_map, 1U, src1));
            REQUIRE(tryMapDstToSrcIndices(*collapsed_map, 2U, src2));
            CHECK(src0 == std::vector<std::size_t>{2U, 3U, 4U});
            CHECK(src1 == std::vector<std::size_t>{0U});
            CHECK(src2 == std::vector<std::size_t>{1U});
        }
    }
}

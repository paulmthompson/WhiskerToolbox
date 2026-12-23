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
}

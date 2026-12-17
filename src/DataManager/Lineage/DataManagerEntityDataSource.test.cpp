/**
 * @file DataManagerEntityDataSource.test.cpp
 * @brief Unit and 200k-element O(log N) scaling tests for DataManagerEntityDataSource
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lineage/DataManagerEntityDataSource.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

using namespace Neuralyzer::Lineage;
using Catch::Matchers::UnorderedEquals;

// =============================================================================
// Helper functions to create test data
// =============================================================================

namespace {

std::shared_ptr<LineData> createTestLineData() {
    auto line_data = std::make_shared<LineData>();

    // Add some lines at different times
    Line2D const line1({Point2D<float>{0.0f, 0.0f}, Point2D<float>{10.0f, 10.0f}});
    Line2D const line2({Point2D<float>{5.0f, 0.0f}, Point2D<float>{15.0f, 10.0f}});
    Line2D const line3({Point2D<float>{0.0f, 5.0f}, Point2D<float>{10.0f, 15.0f}});

    line_data->addAtTime(TimeFrameIndex(10), line1, NotifyObservers::No);
    line_data->addAtTime(TimeFrameIndex(10), line2, NotifyObservers::No);// Two lines at T10
    line_data->addAtTime(TimeFrameIndex(20), line3, NotifyObservers::No);

    return line_data;
}

std::shared_ptr<MaskData> createTestMaskData() {
    auto mask_data = std::make_shared<MaskData>();

    // Create some simple masks with uint32_t points
    std::vector<Point2D<uint32_t>> const mask1_points = {
            {0, 0},
            {5, 0},
            {5, 5},
            {0, 5}};
    std::vector<Point2D<uint32_t>> const mask2_points = {
            {10, 10},
            {15, 10},
            {15, 15},
            {10, 15}};

    mask_data->addAtTime(TimeFrameIndex(10), Mask2D(mask1_points), NotifyObservers::No);
    mask_data->addAtTime(TimeFrameIndex(20), Mask2D(mask2_points), NotifyObservers::No);

    return mask_data;
}

std::shared_ptr<PointData> createTestPointData() {
    auto point_data = std::make_shared<PointData>();

    point_data->addAtTime(TimeFrameIndex(5), Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    point_data->addAtTime(TimeFrameIndex(5), Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);// Two points at T5
    point_data->addAtTime(TimeFrameIndex(15), Point2D<float>{5.0f, 6.0f}, NotifyObservers::No);

    return point_data;
}

std::shared_ptr<DigitalEventSeries> createTestEventSeries() {
    auto event_data = std::make_shared<DigitalEventSeries>();

    event_data->addEvent(TimeFrameIndex(5));
    event_data->addEvent(TimeFrameIndex(15));
    event_data->addEvent(TimeFrameIndex(25));

    return event_data;
}

std::shared_ptr<DigitalIntervalSeries> createTestIntervalSeries() {
    auto interval_data = std::make_shared<DigitalIntervalSeries>();

    // Add intervals using addEvent
    interval_data->addEvent(TimeFrameIndex(5), TimeFrameIndex(15)); // Covers T5-T15
    interval_data->addEvent(TimeFrameIndex(20), TimeFrameIndex(30));// Covers T20-T30

    return interval_data;
}

std::shared_ptr<TimeFrame> makeIdentityTimeFrame(int frame_count) {
    std::vector<int> times(static_cast<std::size_t>(frame_count));
    for (int i = 0; i < frame_count; ++i) {
        times[static_cast<std::size_t>(i)] = i;
    }
    return std::make_shared<TimeFrame>(times);
}

}// anonymous namespace

// =============================================================================
// Basic Construction Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - Construction", "[lineage][datasource]") {
    SECTION("Construct with valid DataManager") {
        DataManager dm;
        DataManagerEntityDataSource const data_source(&dm);

        // Should not throw, and null data manager should return empty results
        auto ids = data_source.getEntityIds("nonexistent", TimeFrameIndex(0), 0);
        REQUIRE(ids.empty());
    }

    SECTION("Construct with null DataManager") {
        DataManagerEntityDataSource const data_source(nullptr);

        auto ids = data_source.getEntityIds("any_key", TimeFrameIndex(0), 0);
        REQUIRE(ids.empty());

        auto all_ids = data_source.getAllEntityIds("any_key");
        REQUIRE(all_ids.empty());

        REQUIRE(data_source.getElementCount("any_key", TimeFrameIndex(0)) == 0);
    }
}

// =============================================================================
// LineData Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - LineData", "[lineage][datasource][line]") {
    DataManager dm;
    auto line_data = createTestLineData();
    dm.setData<LineData>("lines", line_data, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    SECTION("getEntityIds - single line") {
        auto ids = data_source.getEntityIds("lines", TimeFrameIndex(20), 0);
        REQUIRE(ids.size() == 1);
    }

    SECTION("getEntityIds - multiple lines at same time") {
        auto ids_first = data_source.getEntityIds("lines", TimeFrameIndex(10), 0);
        auto ids_second = data_source.getEntityIds("lines", TimeFrameIndex(10), 1);

        REQUIRE(ids_first.size() == 1);
        REQUIRE(ids_second.size() == 1);
        REQUIRE(ids_first[0] != ids_second[0]);
    }

    SECTION("getEntityIds - out of range local_index") {
        auto ids = data_source.getEntityIds("lines", TimeFrameIndex(10), 5);
        REQUIRE(ids.empty());
    }

    SECTION("getAllEntityIdsAtTime") {
        auto ids_at_t10 = data_source.getAllEntityIdsAtTime("lines", TimeFrameIndex(10));
        auto ids_at_t20 = data_source.getAllEntityIdsAtTime("lines", TimeFrameIndex(20));

        REQUIRE(ids_at_t10.size() == 2);// Two lines at T10
        REQUIRE(ids_at_t20.size() == 1);// One line at T20
    }

    SECTION("getAllEntityIds") {
        auto all_ids = data_source.getAllEntityIds("lines");
        REQUIRE(all_ids.size() == 3);// 3 total lines
    }

    SECTION("getElementCount") {
        REQUIRE(data_source.getElementCount("lines", TimeFrameIndex(10)) == 2);
        REQUIRE(data_source.getElementCount("lines", TimeFrameIndex(20)) == 1);
        REQUIRE(data_source.getElementCount("lines", TimeFrameIndex(100)) == 0);
    }
}

// =============================================================================
// MaskData Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - MaskData", "[lineage][datasource][mask]") {
    DataManager dm;
    auto mask_data = createTestMaskData();
    dm.setData<MaskData>("masks", mask_data, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    SECTION("getEntityIds") {
        auto ids_at_t10 = data_source.getEntityIds("masks", TimeFrameIndex(10), 0);
        auto ids_at_t20 = data_source.getEntityIds("masks", TimeFrameIndex(20), 0);

        REQUIRE(ids_at_t10.size() == 1);
        REQUIRE(ids_at_t20.size() == 1);
        REQUIRE(ids_at_t10[0] != ids_at_t20[0]);
    }

    SECTION("getAllEntityIds") {
        auto all_ids = data_source.getAllEntityIds("masks");
        REQUIRE(all_ids.size() == 2);
    }

    SECTION("getElementCount") {
        REQUIRE(data_source.getElementCount("masks", TimeFrameIndex(10)) == 1);
        REQUIRE(data_source.getElementCount("masks", TimeFrameIndex(20)) == 1);
    }
}

// =============================================================================
// PointData Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - PointData", "[lineage][datasource][point]") {
    DataManager dm;
    auto point_data = createTestPointData();
    dm.setData<PointData>("points", point_data, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    SECTION("getEntityIds - multiple points at same time") {
        auto ids_first = data_source.getEntityIds("points", TimeFrameIndex(5), 0);
        auto ids_second = data_source.getEntityIds("points", TimeFrameIndex(5), 1);

        REQUIRE(ids_first.size() == 1);
        REQUIRE(ids_second.size() == 1);
        REQUIRE(ids_first[0] != ids_second[0]);
    }

    SECTION("getAllEntityIdsAtTime") {
        auto ids_at_t5 = data_source.getAllEntityIdsAtTime("points", TimeFrameIndex(5));
        REQUIRE(ids_at_t5.size() == 2);// Two points at T5
    }

    SECTION("getAllEntityIds") {
        auto all_ids = data_source.getAllEntityIds("points");
        REQUIRE(all_ids.size() == 3);// 3 total points
    }
}

// =============================================================================
// DigitalEventSeries Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - DigitalEventSeries", "[lineage][datasource][event]") {
    DataManager dm;
    auto event_data = createTestEventSeries();
    dm.setData<DigitalEventSeries>("events", event_data, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    SECTION("getEntityIds - at event time") {
        auto ids_at_t5 = data_source.getEntityIds("events", TimeFrameIndex(5), 0);
        auto ids_at_t15 = data_source.getEntityIds("events", TimeFrameIndex(15), 0);

        REQUIRE(ids_at_t5.size() == 1);
        REQUIRE(ids_at_t15.size() == 1);
        REQUIRE(ids_at_t5[0] != ids_at_t15[0]);
    }

    SECTION("getEntityIds - at non-event time") {
        auto ids_at_t10 = data_source.getEntityIds("events", TimeFrameIndex(10), 0);
        REQUIRE(ids_at_t10.empty());
    }

    SECTION("getAllEntityIdsAtTime") {
        auto ids_at_t5 = data_source.getAllEntityIdsAtTime("events", TimeFrameIndex(5));
        REQUIRE(ids_at_t5.size() == 1);

        auto ids_at_t10 = data_source.getAllEntityIdsAtTime("events", TimeFrameIndex(10));
        REQUIRE(ids_at_t10.empty());
    }

    SECTION("getAllEntityIds") {
        auto all_ids = data_source.getAllEntityIds("events");
        REQUIRE(all_ids.size() == 3);// 3 events
    }

    SECTION("getElementCount") {
        REQUIRE(data_source.getElementCount("events", TimeFrameIndex(5)) == 1);
        REQUIRE(data_source.getElementCount("events", TimeFrameIndex(10)) == 0);
    }
}

// =============================================================================
// DigitalIntervalSeries Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - DigitalIntervalSeries", "[lineage][datasource][interval]") {
    DataManager dm;
    dm.setTime(TimeKey("time"), makeIdentityTimeFrame(51), true);
    auto interval_data = createTestIntervalSeries();
    dm.setData<DigitalIntervalSeries>("intervals", interval_data, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    SECTION("getEntityIds - within interval") {
        // T10 is within first interval (5-15)
        auto ids_at_t10 = data_source.getEntityIds("intervals", TimeFrameIndex(10), 0);
        REQUIRE(ids_at_t10.size() == 1);
    }

    SECTION("getEntityIds - outside intervals") {
        // T17 is between intervals
        auto ids_at_t17 = data_source.getEntityIds("intervals", TimeFrameIndex(17), 0);
        REQUIRE(ids_at_t17.empty());
    }

    SECTION("getEntityIds - at interval boundary") {
        // T5 and T15 are boundaries of first interval
        auto ids_at_t5 = data_source.getEntityIds("intervals", TimeFrameIndex(5), 0);
        auto ids_at_t15 = data_source.getEntityIds("intervals", TimeFrameIndex(15), 0);

        REQUIRE(ids_at_t5.size() == 1);
        REQUIRE(ids_at_t15.size() == 1);
        REQUIRE(ids_at_t5[0] == ids_at_t15[0]);// Same interval
    }

    SECTION("getAllEntityIds") {
        auto all_ids = data_source.getAllEntityIds("intervals");
        REQUIRE(all_ids.size() == 2);// 2 intervals
    }

    SECTION("getElementCount") {
        REQUIRE(data_source.getElementCount("intervals", TimeFrameIndex(10)) == 1);
        REQUIRE(data_source.getElementCount("intervals", TimeFrameIndex(17)) == 0);
        REQUIRE(data_source.getElementCount("intervals", TimeFrameIndex(25)) == 1);
    }
}

// =============================================================================
// Unknown/Unsupported Data Types Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - Unsupported Types", "[lineage][datasource]") {
    DataManager dm;
    DataManagerEntityDataSource const data_source(&dm);

    SECTION("Non-existent key") {
        auto ids = data_source.getEntityIds("nonexistent", TimeFrameIndex(10), 0);
        REQUIRE(ids.empty());

        auto all_ids = data_source.getAllEntityIds("nonexistent");
        REQUIRE(all_ids.empty());
    }
}

// =============================================================================
// Multiple Container Types Tests
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - Multiple Containers", "[lineage][datasource]") {
    DataManager dm;

    auto line_data = createTestLineData();
    auto event_data = createTestEventSeries();

    dm.setData<LineData>("lines", line_data, TimeKey("time"));
    dm.setData<DigitalEventSeries>("events", event_data, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    SECTION("EntityIds are unique across containers") {
        auto line_ids = data_source.getAllEntityIds("lines");
        auto event_ids = data_source.getAllEntityIds("events");

        // EntityIds should not overlap between containers
        for (auto const & line_id: line_ids) {
            REQUIRE(event_ids.count(line_id) == 0);
        }
    }
}

// =============================================================================
// Overlapping Intervals, Relative Events, & local_index Bounds (Step 0.2)
// =============================================================================

TEST_CASE("DataManagerEntityDataSource - Overlapping Intervals and Cache Coherence",
          "[lineage][datasource][interval][overlapping]") {
    DataManager dm;

    // Include a long outer interval [0, 100] enclosing shorter inner intervals [10, 20], [15, 35], [30, 40],
    // a gap [101, 149], and a trailing interval [150, 160].
    auto overlapping = DigitalIntervalSeries::createOverlapping({
            TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}},
            TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
            TimeFrameInterval{TimeFrameIndex{15}, TimeFrameIndex{35}},
            TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
            TimeFrameInterval{TimeFrameIndex{150}, TimeFrameIndex{160}},
    });
    dm.setData("overlapping_iv", overlapping, TimeKey("time"));

    EntityId const id_outer = overlapping->getStoredEntityId(0);
    EntityId const id_10_20 = overlapping->getStoredEntityId(1);
    EntityId const id_15_35 = overlapping->getStoredEntityId(2);
    EntityId const id_30_40 = overlapping->getStoredEntityId(3);
    EntityId const id_150_160 = overlapping->getStoredEntityId(4);

    DataManagerEntityDataSource const data_source(&dm);

    // Frame 18 is covered by [0, 100], [10, 20], and [15, 35] in storage order
    REQUIRE(data_source.getElementCount("overlapping_iv", TimeFrameIndex{18}) == 3);
    CHECK(data_source.getAllEntityIdsAtTime("overlapping_iv", TimeFrameIndex{18}) ==
          std::vector<EntityId>{id_outer, id_10_20, id_15_35});
    CHECK(data_source.getEntityIds("overlapping_iv", TimeFrameIndex{18}, 0) ==
          std::vector<EntityId>{id_outer});
    CHECK(data_source.getEntityIds("overlapping_iv", TimeFrameIndex{18}, 1) ==
          std::vector<EntityId>{id_10_20});
    CHECK(data_source.getEntityIds("overlapping_iv", TimeFrameIndex{18}, 2) ==
          std::vector<EntityId>{id_15_35});
    CHECK(data_source.getEntityIds("overlapping_iv", TimeFrameIndex{18}, 3).empty());

    // Frame 55 is covered ONLY by the outer interval [0, 100] (after [10,20] and [30,40] ended!)
    REQUIRE(data_source.getElementCount("overlapping_iv", TimeFrameIndex{55}) == 1);
    CHECK(data_source.getAllEntityIdsAtTime("overlapping_iv", TimeFrameIndex{55}) ==
          std::vector<EntityId>{id_outer});
    (void) id_30_40;

    // Frame 125 is in the gap [101, 149] -> 0 matches
    CHECK(data_source.getElementCount("overlapping_iv", TimeFrameIndex{125}) == 0);
    CHECK(data_source.getAllEntityIdsAtTime("overlapping_iv", TimeFrameIndex{125}).empty());
    CHECK(data_source.getEntityIds("overlapping_iv", TimeFrameIndex{125}, 0).empty());

    // Frame 155 hits the trailing interval [150, 160]
    CHECK(data_source.getAllEntityIdsAtTime("overlapping_iv", TimeFrameIndex{155}) ==
          std::vector<EntityId>{id_150_160});

    // Mutate the overlapping series by adding [120, 130] into the gap -> version() increments and cache refreshes
    overlapping->addEvent(TimeFrameInterval{TimeFrameIndex{120}, TimeFrameIndex{130}});
    REQUIRE(data_source.getElementCount("overlapping_iv", TimeFrameIndex{125}) == 1);
    CHECK(data_source.getEntityIds("overlapping_iv", TimeFrameIndex{125}, 0).size() == 1);
}

TEST_CASE("DataManagerEntityDataSource - DigitalEventSeries local_index bounds, Views, and RelativeClockTicks",
          "[lineage][datasource][event]") {
    DataManager dm;
    auto events = createTestEventSeries();// events at 5, 15, 25
    dm.setData("events", events, TimeKey("time"));

    auto events_view = DigitalEventSeries::createView(events, TimeFrameIndex{10}, TimeFrameIndex{30});
    dm.setData("events_view", events_view, TimeKey("time"));

    auto rel_events = DigitalEventSeries::createFromRelativeClockTicks(
            {ClockTicks{-10}, ClockTicks{0}, ClockTicks{25}},
            {EntityId{9001}, EntityId{9002}, EntityId{9003}});
    dm.setData("rel_events", rel_events, TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    // Out-of-bounds local_index >= 1 on unique-timestamp DigitalEventSeries returns empty
    CHECK(data_source.getEntityIds("events", TimeFrameIndex{15}, 0).size() == 1);
    CHECK(data_source.getEntityIds("events", TimeFrameIndex{15}, 1).empty());

    // CoW view excludes T=5 and resolves T=15, T=25 in O(log N)
    CHECK(data_source.getEntityIds("events_view", TimeFrameIndex{5}, 0).empty());
    CHECK(data_source.getEntityIds("events_view", TimeFrameIndex{15}, 0) ==
          data_source.getEntityIds("events", TimeFrameIndex{15}, 0));

    // Relative ClockTicks series resolves without throwing std::runtime_error
    CHECK(data_source.getEntityIds("rel_events", TimeFrameIndex{-10}, 0) ==
          std::vector<EntityId>{EntityId{9001}});
    CHECK(data_source.getElementCount("rel_events", TimeFrameIndex{25}) == 1);
    CHECK(data_source.getAllEntityIds("rel_events").size() == 3);
}

TEST_CASE("DataManagerEntityDataSource - 200k-element O(log N) point lookup latency gate",
          "[lineage][datasource][perf]") {
    constexpr std::size_t kCount = 200000;
    DataManager dm;

    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(kCount);
    std::vector<TimeFrameInterval> disjoint_ivs;
    disjoint_ivs.reserve(kCount);
    std::vector<TimeFrameInterval> overlapping_ivs;
    overlapping_ivs.reserve(kCount);

    for (std::size_t i = 0; i < kCount; ++i) {
        auto const base = static_cast<std::int64_t>(i);
        event_times.emplace_back(base * 2);
        disjoint_ivs.push_back(TimeFrameInterval{TimeFrameIndex{base * 4}, TimeFrameIndex{base * 4 + 2}});
        overlapping_ivs.push_back(TimeFrameInterval{TimeFrameIndex{base * 2}, TimeFrameIndex{base * 2 + 5}});
    }

    dm.setData("events_200k", std::make_shared<DigitalEventSeries>(std::move(event_times)), TimeKey("time"));
    dm.setData("disjoint_200k", std::make_shared<DigitalIntervalSeries>(std::move(disjoint_ivs)), TimeKey("time"));
    dm.setData("overlap_200k", DigitalIntervalSeries::createOverlapping(std::move(overlapping_ivs)), TimeKey("time"));

    DataManagerEntityDataSource const data_source(&dm);

    // Warm up prefix_max_end cache once on overlap_200k before measuring steady-state point queries
    REQUIRE(data_source.getElementCount("overlap_200k", TimeFrameIndex{10}) == 3);

    constexpr int kQueries = 1000;
    auto const t0 = std::chrono::steady_clock::now();
    std::size_t matched_total = 0;
    for (int q = 0; q < kQueries; ++q) {
        std::int64_t const probe = (static_cast<std::int64_t>(q) * 397) % 399990;
        matched_total += data_source.getEntityIds("events_200k", TimeFrameIndex{probe}, 0).size();
        matched_total += data_source.getElementCount("disjoint_200k", TimeFrameIndex{probe * 2});
        matched_total += data_source.getElementCount("overlap_200k", TimeFrameIndex{probe});
    }
    auto const elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
    double const ns_per_lookup =
            (static_cast<double>(elapsed_us) * 1000.0) / static_cast<double>(kQueries * 3);

    INFO("Average 200k-element lookup latency across 3,000 queries: "
         << ns_per_lookup << " ns/lookup (matched_total=" << matched_total << ")");
    CHECK(matched_total > 0);
    // O(N) linear scan over 200,000 elements took ~500,000-2,000,000 ns per lookup;
    // O(log N) binary search completes in ~50-400 ns (allow < 10,000 ns ceiling under ASan/CI load).
    CHECK(ns_per_lookup < 10000.0);
}

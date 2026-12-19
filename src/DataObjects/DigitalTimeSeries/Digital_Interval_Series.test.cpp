
#include <catch2/catch_test_macros.hpp>

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"

namespace {

std::shared_ptr<TimeFrame> makeUniformTimeFrame(int count) {
    std::vector<int> times;
    times.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        times.push_back(i);
    }
    return std::make_shared<TimeFrame>(times);
}

}// namespace

TEST_CASE("DigitalIntervalSeries - interval entity identity uses start and end",
          "[DataManager][interval][entity]") {
    EntityRegistry registry;
    DigitalIntervalSeries series;
    series.setIdentityContext("test_intervals", &registry);

    auto timeframe = makeUniformTimeFrame(1000);
    series.setTimeFrame(timeframe);

    series.addEvent(TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(200)});
    series.rebuildAllEntityIds();

    auto const view = series.view();
    REQUIRE(series.size() == 1);
    EntityId const original_id = view[0].id();
    REQUIRE(original_id != EntityId{0});

    SECTION("rebuildAllEntityIds is stable for unchanged intervals") {
        series.rebuildAllEntityIds();
        REQUIRE(series.view()[0].id() == original_id);
    }

    SECTION("identity survives unrelated interval removal") {
        series.addEvent(TimeFrameInterval{TimeFrameIndex(500), TimeFrameIndex(600)});
        series.rebuildAllEntityIds();
        series.removeInterval(TimeFrameInterval{TimeFrameIndex(500), TimeFrameIndex(600)});
        series.rebuildAllEntityIds();

        REQUIRE(series.size() == 1);
        REQUIRE(series.view()[0].id() == original_id);
        REQUIRE(series.getIntervalByEntityId(original_id)->start == ClockTicks(100));
        REQUIRE(series.getIntervalByEntityId(original_id)->end == ClockTicks(200));
    }

    SECTION("registry storage location stores 0-based ordinal at start time in local_index") {
        auto const loc = registry.findLiveStorageLocation(original_id);
        REQUIRE(loc.has_value());
        REQUIRE(loc->kind == EntityKind::IntervalEntity);
        REQUIRE(loc->storage_frame_index == TimeFrameIndex{100});
        REQUIRE(loc->local_index == 0);
    }
}

TEST_CASE("DigitalIntervalSeries - extend preserves EntityId",
          "[DataManager][interval][entity]") {
    EntityRegistry registry;
    DigitalIntervalSeries series;
    series.setIdentityContext("test_intervals", &registry);

    auto timeframe = makeUniformTimeFrame(1000);
    series.setTimeFrame(timeframe);

    series.addEvent(TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(200)});
    series.rebuildAllEntityIds();

    EntityId const original_id = series.view()[0].id();

    series.addEvent(TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(250)});

    REQUIRE(series.size() == 1);
    REQUIRE(series.view()[0].id() == original_id);
    REQUIRE(series.view()[0].value().start == ClockTicks(100));
    REQUIRE(series.view()[0].value().end == ClockTicks(250));

    auto const loc = registry.findLiveStorageLocation(original_id);
    REQUIRE(loc.has_value());
    REQUIRE(loc->storage_frame_index == TimeFrameIndex{100});
    REQUIRE(loc->local_index == 0);

    auto interval = series.getIntervalByEntityId(original_id);
    REQUIRE(interval.has_value());
    REQUIRE(interval->start == ClockTicks(100));
    REQUIRE(interval->end == ClockTicks(250));
}

TEST_CASE("DigitalIntervalSeries - 0-based IntervalEntity local_index supports 64-bit, negative, and overlapping bounds",
          "[DataManager][interval][entity]") {
    EntityRegistry registry;

    SECTION("64-bit hardware timestamps exceeding INT_MAX") {
        DigitalIntervalSeries series;
        series.setIdentityContext("hw_intervals", &registry);

        constexpr std::int64_t kStart = 3'000'000'000LL;
        constexpr std::int64_t kEnd = 5'000'000'000LL;
        constexpr std::int64_t kExtendedEnd = 9'000'000'000LL;

        series.addEvent(TimeFrameInterval{TimeFrameIndex{kStart}, TimeFrameIndex{kEnd}});
        REQUIRE(series.size() == 1);
        EntityId const id = series.getStoredEntityId(0);
        REQUIRE(id.isValid());

        auto const loc_opt = registry.findLiveStorageLocation(id);
        REQUIRE(loc_opt.has_value());
        ClockScopedStorageLocation const & loc = loc_opt.value();
        CHECK(loc.kind == EntityKind::IntervalEntity);
        CHECK(loc.storage_frame_index == TimeFrameIndex{kStart});
        CHECK(loc.local_index == 0);

        // Extending past 9e9 preserves EntityId and never overflows 32-bit local_index
        series.addEvent(TimeFrameInterval{TimeFrameIndex{kStart}, TimeFrameIndex{kExtendedEnd}});
        REQUIRE(series.size() == 1);
        CHECK(series.getStoredEntityId(0) == id);
        CHECK(series.getStoredInterval(0).end == TimeFrameIndex{kExtendedEnd});
        CHECK(registry.findLiveStorageLocation(id).value().local_index == 0);
    }

    SECTION("Negative relative interval bounds") {
        DigitalIntervalSeries series;
        series.setIdentityContext("trial_rel_intervals", &registry);

        series.addEvent(TimeFrameInterval{TimeFrameIndex{-500}, TimeFrameIndex{-100}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{-50}, TimeFrameIndex{100}});
        REQUIRE(series.size() == 2);

        EntityId const id_neg = series.getStoredEntityId(0);
        EntityId const id_cross = series.getStoredEntityId(1);
        REQUIRE(id_neg.isValid());
        REQUIRE(id_cross.isValid());
        REQUIRE(id_neg != id_cross);

        auto const loc_neg_opt = registry.findLiveStorageLocation(id_neg);
        REQUIRE(loc_neg_opt.has_value());
        CHECK(loc_neg_opt->storage_frame_index == TimeFrameIndex{-500});
        CHECK(loc_neg_opt->local_index == 0);

        auto const loc_cross_opt = registry.findLiveStorageLocation(id_cross);
        REQUIRE(loc_cross_opt.has_value());
        CHECK(loc_cross_opt->storage_frame_index == TimeFrameIndex{-50});
        CHECK(loc_cross_opt->local_index == 0);
    }

    SECTION("Overlapping intervals sharing identical start_time maintain 0-based ordinals") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->setIdentityContext("overlapping_same_start", &registry);

        // Insert out of end-order at start_time = 100: [100,400], then [100,200], then [100,300]
        series->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{400}});
        EntityId const id_400 = series->getStoredEntityId(0);
        REQUIRE(id_400.isValid());
        CHECK(registry.findLiveStorageLocation(id_400).value().local_index == 0);

        series->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
        REQUIRE(series->size() == 2);
        EntityId const id_200 = series->getStoredEntityId(0);
        CHECK(series->getStoredEntityId(1) == id_400);
        REQUIRE(id_200 != id_400);
        CHECK(registry.findLiveStorageLocation(id_200).value().local_index == 0);
        CHECK(registry.findLiveStorageLocation(id_400).value().local_index == 1);

        series->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{300}});
        REQUIRE(series->size() == 3);
        EntityId const id_300 = series->getStoredEntityId(1);
        CHECK(series->getStoredEntityId(0) == id_200);
        CHECK(series->getStoredEntityId(2) == id_400);
        CHECK(registry.findLiveStorageLocation(id_200).value().local_index == 0);
        CHECK(registry.findLiveStorageLocation(id_300).value().local_index == 1);
        CHECK(registry.findLiveStorageLocation(id_400).value().local_index == 2);

        // rebuildAllEntityIds is 100% idempotent over all three same-start overlapping intervals
        series->rebuildAllEntityIds();
        CHECK(series->getStoredEntityId(0) == id_200);
        CHECK(series->getStoredEntityId(1) == id_300);
        CHECK(series->getStoredEntityId(2) == id_400);
    }
}

TEST_CASE("DigitalIntervalSeries - merge inherits earliest-start EntityId",
          "[DataManager][interval][entity]") {
    EntityRegistry registry;
    DigitalIntervalSeries series;
    series.setIdentityContext("test_intervals", &registry);

    auto timeframe = makeUniformTimeFrame(1000);
    series.setTimeFrame(timeframe);

    series.addEvent(TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(150)});
    series.addEvent(TimeFrameInterval{TimeFrameIndex(200), TimeFrameIndex(250)});
    series.rebuildAllEntityIds();

    EntityId const first_id = series.view()[0].id();
    EntityId const second_id = series.view()[1].id();
    REQUIRE(first_id != second_id);

    series.addEvent(TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(250)});

    REQUIRE(series.size() == 1);
    REQUIRE(series.view()[0].id() == first_id);
    REQUIRE(series.view()[0].value().start == ClockTicks(100));
    REQUIRE(series.view()[0].value().end == ClockTicks(250));
}

TEST_CASE("Digital Interval Overlap Left", "[DataManager]") {

    DigitalIntervalSeries dis;
    auto timeframe = makeUniformTimeFrame(100);
    dis.setTimeFrame(timeframe);
    dis.addEvent(TimeFrameIndex(0), TimeFrameIndex(10));
    dis.addEvent(TimeFrameIndex(5), TimeFrameIndex(15));

    auto data = dis.view();

    REQUIRE(dis.size() == 1);
    REQUIRE(data[0].value().start == ClockTicks(0));
    REQUIRE(data[0].value().end == ClockTicks(15));
}

TEST_CASE("DigitalIntervalSeries - Range-based access", "[DataManager]") {
    DigitalIntervalSeries dis;
    std::vector<int> times;
    for (int const i: std::views::iota(0, 100)) {
        times.push_back(i);
    }
    auto timeframe = std::make_shared<TimeFrame>(times);
    dis.setTimeFrame(timeframe);
    dis.addEvent(TimeFrameIndex(0), TimeFrameIndex(10)); // Interval from 0 to 10
    dis.addEvent(TimeFrameIndex(15), TimeFrameIndex(25));// Interval from 15 to 25
    dis.addEvent(TimeFrameIndex(30), TimeFrameIndex(40));// Interval from 30 to 40

    SECTION("View-based iteration") {
        // Test using the range view directly
        auto range = dis.getIntervalsInRange<DigitalIntervalSeries::RangeMode::OVERLAPPING>(TimeFrameIndex(5),
                                                                                            TimeFrameIndex(35),
                                                                                            *timeframe);

        std::vector<ClockTicksInterval> collected;
        for (auto const & interval: range) {
            collected.push_back(interval);
        }

        REQUIRE(collected.size() == 3);
        REQUIRE(collected[0].start == timeframe->getTimeAtIndex(TimeFrameIndex(0)));
        REQUIRE(collected[0].end == timeframe->getTimeAtIndex(TimeFrameIndex(10)));
        REQUIRE(collected[1].start == timeframe->getTimeAtIndex(TimeFrameIndex(15)));
        REQUIRE(collected[1].end == timeframe->getTimeAtIndex(TimeFrameIndex(25)));
        REQUIRE(collected[2].start == timeframe->getTimeAtIndex(TimeFrameIndex(30)));
        REQUIRE(collected[2].end == timeframe->getTimeAtIndex(TimeFrameIndex(40)));
    }

    SECTION("CONTAINED mode returns only fully contained intervals") {
        auto range = dis.getIntervalsInRange<DigitalIntervalSeries::RangeMode::CONTAINED>(
                TimeFrameIndex(12), TimeFrameIndex(28), *timeframe);

        std::vector<ClockTicksInterval> collected(range.begin(), range.end());
        REQUIRE(collected.size() == 1);
        REQUIRE(collected[0].start == timeframe->getTimeAtIndex(TimeFrameIndex(15)));
        REQUIRE(collected[0].end == timeframe->getTimeAtIndex(TimeFrameIndex(25)));
    }

    SECTION("CLIP mode returns clipped clock-tick intervals") {
        auto clipped = dis.getIntervalsInRange<DigitalIntervalSeries::RangeMode::CLIP>(
                TimeFrameIndex(5), TimeFrameIndex(32), *timeframe);

        REQUIRE(clipped.size() == 3);
        REQUIRE(clipped[0].start == timeframe->getTimeAtIndex(TimeFrameIndex(5)));
        REQUIRE(clipped[0].end == timeframe->getTimeAtIndex(TimeFrameIndex(10)));
        REQUIRE(clipped[2].start == timeframe->getTimeAtIndex(TimeFrameIndex(30)));
        REQUIRE(clipped[2].end == timeframe->getTimeAtIndex(TimeFrameIndex(32)));
    }

    SECTION("Cross-timeframe query returns absolute clock ticks") {
        std::vector<int> const sparse_times{0, 10, 20, 30, 40, 50};
        auto query_timeframe = std::make_shared<TimeFrame>(sparse_times);

        // Query indices 1..2 map to clock ticks [10, 20], excluding [30, 40].
        auto range = dis.getIntervalsInRange<DigitalIntervalSeries::RangeMode::OVERLAPPING>(
                TimeFrameIndex(1), TimeFrameIndex(2), *query_timeframe);

        std::vector<ClockTicksInterval> collected(range.begin(), range.end());
        REQUIRE(collected.size() == 2);
        REQUIRE(collected[0].start == ClockTicks(0));
        REQUIRE(collected[0].end == ClockTicks(10));
        REQUIRE(collected[1].start == ClockTicks(15));
        REQUIRE(collected[1].end == ClockTicks(25));
    }

    SECTION("Storage bounds skip intervals outside query range") {
        DigitalIntervalSeries large_dis;
        large_dis.setTimeFrame(timeframe);
        for (int i = 0; i < 200; i += 20) {
            large_dis.addEvent(TimeFrameIndex(i), TimeFrameIndex(i + 5));
        }

        auto range = large_dis.getIntervalsInRange<DigitalIntervalSeries::RangeMode::OVERLAPPING>(
                TimeFrameIndex(38), TimeFrameIndex(42), *timeframe);

        std::vector<ClockTicksInterval> collected(range.begin(), range.end());
        REQUIRE(collected.size() == 1);
        REQUIRE(collected[0].start == ClockTicks(40));
        REQUIRE(collected[0].end == ClockTicks(45));
    }

    SECTION("viewIntervalsInRange returns ClockTicksInterval overlapping range") {
        auto range = dis.viewIntervalsInRange(TimeFrameIndex(5), TimeFrameIndex(35), *timeframe);

        std::vector<ClockTicksInterval> collected(range.begin(), range.end());
        REQUIRE(collected.size() == 3);
        REQUIRE(collected[0].start == ClockTicks(0));
        REQUIRE(collected[0].end == ClockTicks(10));
        REQUIRE(collected[1].start == ClockTicks(15));
        REQUIRE(collected[1].end == ClockTicks(25));
        REQUIRE(collected[2].start == ClockTicks(30));
        REQUIRE(collected[2].end == ClockTicks(40));
    }

    SECTION("viewInRange returns ClockTicksIntervalWithId overlapping range") {
        auto range = dis.viewInRange(TimeFrameIndex(5), TimeFrameIndex(35), *timeframe);

        std::vector<ClockTicksIntervalWithId> collected(range.begin(), range.end());
        REQUIRE(collected.size() == 3);
        REQUIRE(collected[0].interval.start == ClockTicks(0));
        REQUIRE(collected[0].interval.end == ClockTicks(10));
        REQUIRE(collected[1].interval.start == ClockTicks(15));
        REQUIRE(collected[2].interval.start == ClockTicks(30));
    }
}

// =============================================================================
// Test view() method - primary iteration interface
// =============================================================================

TEST_CASE("DigitalIntervalSeries - view() method", "[DataManager][view]") {
    DigitalIntervalSeries dis;
    auto timeframe = makeUniformTimeFrame(100);
    dis.setTimeFrame(timeframe);
    dis.addEvent(TimeFrameIndex(0), TimeFrameIndex(10));
    dis.addEvent(TimeFrameIndex(20), TimeFrameIndex(30));
    dis.addEvent(TimeFrameIndex(40), TimeFrameIndex(50));

    SECTION("Basic iteration with ClockTicksIntervalWithId accessors") {
        std::vector<ClockTicks> collected_times;
        std::vector<ClockTicksInterval> collected_intervals;
        std::vector<EntityId> collected_ids;

        for (auto const interval_with_id: dis.view()) {
            collected_times.push_back(interval_with_id.time());
            collected_intervals.push_back(interval_with_id.interval);
            collected_ids.push_back(interval_with_id.id());
        }

        REQUIRE(collected_times.size() == 3);
        REQUIRE(collected_times[0] == ClockTicks(0));
        REQUIRE(collected_times[1] == ClockTicks(20));
        REQUIRE(collected_times[2] == ClockTicks(40));

        REQUIRE(collected_intervals[0].start == ClockTicks(0));
        REQUIRE(collected_intervals[0].end == ClockTicks(10));
        REQUIRE(collected_intervals[1].start == ClockTicks(20));
        REQUIRE(collected_intervals[1].end == ClockTicks(30));
        REQUIRE(collected_intervals[2].start == ClockTicks(40));
        REQUIRE(collected_intervals[2].end == ClockTicks(50));
    }

    SECTION("Empty series") {
        DigitalIntervalSeries empty_dis;
        empty_dis.setTimeFrame(timeframe);

        size_t count = 0;
        for ([[maybe_unused]] auto const interval: empty_dis.view()) {
            count++;
        }
        REQUIRE(count == 0);
    }

    SECTION("Direct member access via interval and entity_id") {
        auto v = dis.view();
        auto it = std::ranges::begin(v);
        auto first_element = *it;

        REQUIRE(first_element.interval.start == ClockTicks(0));
        REQUIRE(first_element.interval.end == ClockTicks(10));
        REQUIRE(first_element.time() == ClockTicks(0));
    }

    SECTION("Works with range algorithms") {
        auto count = std::ranges::distance(dis.view());
        REQUIRE(count == 3);
    }
}

TEST_CASE("DigitalIntervalSeries - view() concept-compliant iteration", "[DataManager][view]") {
    DigitalIntervalSeries dis;
    auto timeframe = makeUniformTimeFrame(1000);
    dis.setTimeFrame(timeframe);
    dis.addEvent(TimeFrameIndex(100), TimeFrameIndex(200));
    dis.addEvent(TimeFrameIndex(300), TimeFrameIndex(400));

    SECTION("ClockTicksIntervalWithId satisfies clock-tick accessors") {
        std::vector<ClockTicks> collected_times;
        std::vector<EntityId> collected_ids;
        std::vector<ClockTicksInterval> collected_values;

        for (auto interval: dis.view()) {
            collected_times.push_back(interval.time());
            collected_ids.push_back(interval.id());
            collected_values.push_back(interval.value());
        }

        REQUIRE(collected_times.size() == 2);
        REQUIRE(collected_times[0] == ClockTicks(100));
        REQUIRE(collected_times[1] == ClockTicks(300));

        REQUIRE(collected_values[0].start == ClockTicks(100));
        REQUIRE(collected_values[0].end == ClockTicks(200));
        REQUIRE(collected_values[1].start == ClockTicks(300));
        REQUIRE(collected_values[1].end == ClockTicks(400));
    }
}

TEST_CASE("DigitalIntervalSeries - getStoredInterval", "[DataManager][view]") {
    DigitalIntervalSeries dis;
    dis.addEvent(TimeFrameIndex(0), TimeFrameIndex(10));
    dis.addEvent(TimeFrameIndex(20), TimeFrameIndex(30));

    REQUIRE(dis.getStoredInterval(0).start == TimeFrameIndex(0));
    REQUIRE(dis.getStoredInterval(0).end == TimeFrameIndex(10));
    REQUIRE(dis.getStoredInterval(1).start == TimeFrameIndex(20));
}

TEST_CASE("DigitalIntervalSeries - IntervalLayout", "[DataManager][interval][layout]") {
    SECTION("Default layout is Disjoint") {
        DigitalIntervalSeries const series;
        REQUIRE(series.layout() == IntervalLayout::Disjoint);
    }

    SECTION("Disjoint layout merges overlapping addEvent calls") {
        DigitalIntervalSeries series;
        auto timeframe = makeUniformTimeFrame(100);
        series.setTimeFrame(timeframe);
        series.addEvent(TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(10)});
        series.addEvent(TimeFrameInterval{TimeFrameIndex(5), TimeFrameIndex(15)});
        REQUIRE(series.size() == 1);
        REQUIRE(series.view()[0].value().start == ClockTicks(0));
        REQUIRE(series.view()[0].value().end == ClockTicks(15));
    }

    SECTION("Overlapping layout preserves intervals on addEvent") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->addEvent(TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(10)});
        series->addEvent(TimeFrameInterval{TimeFrameIndex(5), TimeFrameIndex(15)});
        REQUIRE(series->layout() == IntervalLayout::Overlapping);
        REQUIRE(series->size() == 2);
    }

    SECTION("Overlapping layout does not suppress contained intervals") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->addEvent(TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(200)});
        series->addEvent(TimeFrameInterval{TimeFrameIndex(120), TimeFrameIndex(150)});
        REQUIRE(series->size() == 2);
    }

    SECTION("Overlapping layout rejects exact duplicate addEvent") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->addEvent(TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)});
        series->addEvent(TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)});
        REQUIRE(series->size() == 1);
    }

    SECTION("layout propagates through materialize and createView") {
        auto overlapping = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(10)}, TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(30)}});
        auto materialized = overlapping->materialize();
        REQUIRE(materialized->layout() == IntervalLayout::Overlapping);

        auto shared = std::const_pointer_cast<DigitalIntervalSeries const>(overlapping);
        auto view = DigitalIntervalSeries::createView(shared, TimeFrameIndex(0), TimeFrameIndex(100));
        REQUIRE(view->layout() == IntervalLayout::Overlapping);
    }

    SECTION("createFromView defaults to Overlapping layout") {
        std::vector<std::pair<TimeFrameInterval, EntityId>> data{
                {TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(10)}, EntityId{1}},
                {TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(30)}, EntityId{2}},
        };
        auto range_view = data | std::views::transform([](auto const & p) {
                              return IntervalWithId{p.first, p.second};
                          });
        auto lazy = DigitalIntervalSeries::createFromView(range_view, data.size());
        REQUIRE(lazy->layout() == IntervalLayout::Overlapping);
    }

    SECTION("createView time filter includes all overlapping intervals") {
        auto overlapping = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(100)},
                 TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)}});
        overlapping->setTimeFrame(makeUniformTimeFrame(200));
        auto shared = std::const_pointer_cast<DigitalIntervalSeries const>(overlapping);
        auto filtered = DigitalIntervalSeries::createView(shared, TimeFrameIndex(62), TimeFrameIndex(65));
        REQUIRE(filtered->size() == 1);
        REQUIRE(filtered->view()[0].value().start == ClockTicks(0));
        REQUIRE(filtered->view()[0].value().end == ClockTicks(100));
    }
}

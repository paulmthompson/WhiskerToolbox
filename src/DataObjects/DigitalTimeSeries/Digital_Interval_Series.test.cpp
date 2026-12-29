
#include <catch2/catch_test_macros.hpp>

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"

#include <random>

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

    series.addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{200}});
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
        series.addEvent(ClockTicksInterval{ClockTicks{500}, ClockTicks{600}});
        series.rebuildAllEntityIds();
        series.removeInterval(ClockTicksInterval{ClockTicks{500}, ClockTicks{600}});
        series.rebuildAllEntityIds();

        REQUIRE(series.size() == 1);
        REQUIRE(series.view()[0].id() == original_id);
        REQUIRE(series.getIntervalByEntityId(original_id)->start == ClockTicks(100));
        REQUIRE(series.getIntervalByEntityId(original_id)->end == ClockTicks(200));
    }

    SECTION("registry tracks live IntervalEntity ownership while container owns temporal bounds") {
        auto const own = registry.findLiveOwnership(original_id);
        REQUIRE(own.has_value());
        REQUIRE(own->kind == EntityKind::IntervalEntity);
        REQUIRE(own->owner_container_id == series.containerId());
        REQUIRE(series.findStartTimeByEntityId(original_id) == TimeFrameIndex{100});
    }
}

TEST_CASE("DigitalIntervalSeries - extend preserves EntityId",
          "[DataManager][interval][entity]") {
    EntityRegistry registry;
    DigitalIntervalSeries series;
    series.setIdentityContext("test_intervals", &registry);

    auto timeframe = makeUniformTimeFrame(1000);
    series.setTimeFrame(timeframe);

    series.addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{200}});
    series.rebuildAllEntityIds();

    EntityId const original_id = series.view()[0].id();

    series.addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{250}});

    REQUIRE(series.size() == 1);
    REQUIRE(series.view()[0].id() == original_id);
    REQUIRE(series.view()[0].value().start == ClockTicks(100));
    REQUIRE(series.view()[0].value().end == ClockTicks(250));

    auto const own = registry.findLiveOwnership(original_id);
    REQUIRE(own.has_value());
    REQUIRE(own->owner_container_id == series.containerId());
    REQUIRE(series.findStartTimeByEntityId(original_id) == TimeFrameIndex{100});

    auto interval = series.getIntervalByEntityId(original_id);
    REQUIRE(interval.has_value());
    REQUIRE(interval->start == ClockTicks(100));
    REQUIRE(interval->end == ClockTicks(250));
}

TEST_CASE("DigitalIntervalSeries - IntervalEntity supports 64-bit, negative, and overlapping bounds",
          "[DataManager][interval][entity]") {
    EntityRegistry registry;

    SECTION("64-bit hardware timestamps exceeding INT_MAX") {
        DigitalIntervalSeries series;
        series.setIdentityContext("hw_intervals", &registry);

        constexpr std::int64_t kStart = 3'000'000'000LL;
        constexpr std::int64_t kEnd = 5'000'000'000LL;
        constexpr std::int64_t kExtendedEnd = 9'000'000'000LL;

        series.addEvent(ClockTicksInterval{ClockTicks{kStart}, ClockTicks{kEnd}});
        REQUIRE(series.size() == 1);
        EntityId const id = series.getStoredEntityId(0);
        REQUIRE(id.isValid());

        auto const own_opt = registry.findLiveOwnership(id);
        REQUIRE(own_opt.has_value());
        CHECK(own_opt->kind == EntityKind::IntervalEntity);
        CHECK(series.findStartTimeByEntityId(id) == TimeFrameIndex{kStart});

        // Extending past 9e9 preserves EntityId
        series.addEvent(ClockTicksInterval{ClockTicks{kStart}, ClockTicks{kExtendedEnd}});
        REQUIRE(series.size() == 1);
        CHECK(series.getStoredEntityId(0) == id);
        CHECK(series.getStoredInterval(0).end == TimeFrameIndex{kExtendedEnd});
        CHECK(series.findStartTimeByEntityId(id) == TimeFrameIndex{kStart});
    }

    SECTION("Negative relative interval bounds") {
        DigitalIntervalSeries series;
        series.setIdentityContext("trial_rel_intervals", &registry);

        series.addEvent(ClockTicksInterval{ClockTicks{-500}, ClockTicks{-100}});
        series.addEvent(ClockTicksInterval{ClockTicks{-50}, ClockTicks{100}});
        REQUIRE(series.size() == 2);

        EntityId const id_neg = series.getStoredEntityId(0);
        EntityId const id_cross = series.getStoredEntityId(1);
        REQUIRE(id_neg.isValid());
        REQUIRE(id_cross.isValid());
        REQUIRE(id_neg != id_cross);

        CHECK(series.findStartTimeByEntityId(id_neg) == TimeFrameIndex{-500});
        CHECK(series.findStartTimeByEntityId(id_cross) == TimeFrameIndex{-50});
    }

    SECTION("Overlapping intervals sharing identical start_time preserve distinct EntityIds") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->setIdentityContext("overlapping_same_start", &registry);

        // Insert out of end-order at start_time = 100: [100,400], then [100,200], then [100,300]
        series->addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{400}});
        EntityId const id_400 = series->getStoredEntityId(0);
        REQUIRE(id_400.isValid());

        series->addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{200}});
        REQUIRE(series->size() == 2);
        EntityId const id_200 = series->getStoredEntityId(0);
        CHECK(series->getStoredEntityId(1) == id_400);
        REQUIRE(id_200 != id_400);

        series->addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{300}});
        REQUIRE(series->size() == 3);
        EntityId const id_300 = series->getStoredEntityId(1);
        CHECK(series->getStoredEntityId(0) == id_200);
        CHECK(series->getStoredEntityId(2) == id_400);
        CHECK(series->findStoredIntervalByEntityId(id_200)->end == TimeFrameIndex{200});
        CHECK(series->findStoredIntervalByEntityId(id_300)->end == TimeFrameIndex{300});
        CHECK(series->findStoredIntervalByEntityId(id_400)->end == TimeFrameIndex{400});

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

    series.addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{150}});
    series.addEvent(ClockTicksInterval{ClockTicks{200}, ClockTicks{250}});
    series.rebuildAllEntityIds();

    EntityId const first_id = series.view()[0].id();
    EntityId const second_id = series.view()[1].id();
    REQUIRE(first_id != second_id);

    series.addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{250}});

    REQUIRE(series.size() == 1);
    REQUIRE(series.view()[0].id() == first_id);
    REQUIRE(series.view()[0].value().start == ClockTicks(100));
    REQUIRE(series.view()[0].value().end == ClockTicks(250));
}

TEST_CASE("Digital Interval Overlap Left", "[DataManager]") {

    DigitalIntervalSeries dis;
    auto timeframe = makeUniformTimeFrame(100);
    dis.setTimeFrame(timeframe);
    dis.addEvent(ClockTicks{0}, ClockTicks{10});
    dis.addEvent(ClockTicks{5}, ClockTicks{15});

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
    dis.addEvent(ClockTicks{0}, ClockTicks{10}); // Interval from 0 to 10
    dis.addEvent(ClockTicks{15}, ClockTicks{25});// Interval from 15 to 25
    dis.addEvent(ClockTicks{30}, ClockTicks{40});// Interval from 30 to 40

    SECTION("View-based iteration") {
        // Test using the range view directly in physical ClockTicks
        auto range = dis.viewInRange(ClockTicks{5}, ClockTicks{35});

        std::vector<ClockTicksInterval> collected;
        for (auto const & item: range) {
            collected.push_back(item.interval);
        }

        REQUIRE(collected.size() == 3);
        REQUIRE(collected[0].start == timeframe->getTimeAtIndex(TimeFrameIndex(0)));
        REQUIRE(collected[0].end == timeframe->getTimeAtIndex(TimeFrameIndex(10)));
        REQUIRE(collected[1].start == timeframe->getTimeAtIndex(TimeFrameIndex(15)));
        REQUIRE(collected[1].end == timeframe->getTimeAtIndex(TimeFrameIndex(25)));
        REQUIRE(collected[2].start == timeframe->getTimeAtIndex(TimeFrameIndex(30)));
        REQUIRE(collected[2].end == timeframe->getTimeAtIndex(TimeFrameIndex(40)));
    }

    SECTION("Cross-timeframe query returns absolute clock ticks") {
        std::vector<int> const sparse_times{0, 10, 20, 30, 40, 50};
        auto query_timeframe = std::make_shared<TimeFrame>(sparse_times);

        // Query indices 1..2 map to clock ticks [10, 20], excluding [30, 40].
        auto range = dis.viewInRange(
                query_timeframe->getTimeAtIndex(TimeFrameIndex(1)),
                query_timeframe->getTimeAtIndex(TimeFrameIndex(2)));

        std::vector<ClockTicksInterval> collected;
        for (auto const & item: range) {
            collected.push_back(item.interval);
        }
        REQUIRE(collected.size() == 2);
        REQUIRE(collected[0].start == ClockTicks(0));
        REQUIRE(collected[0].end == ClockTicks(10));
        REQUIRE(collected[1].start == ClockTicks(15));
        REQUIRE(collected[1].end == ClockTicks(25));
    }

    SECTION("Storage bounds skip intervals outside query range") {
        DigitalIntervalSeries large_dis;
        large_dis.setTimeFrame(makeUniformTimeFrame(220));
        for (int i = 0; i < 200; i += 20) {
            large_dis.addEvent(ClockTicks{i}, ClockTicks{i + 5});
        }

        auto range = large_dis.viewInRange(ClockTicks{38}, ClockTicks{42});

        std::vector<ClockTicksInterval> collected;
        for (auto const & item: range) {
            collected.push_back(item.interval);
        }
        REQUIRE(collected.size() == 1);
        REQUIRE(collected[0].start == ClockTicks(40));
        REQUIRE(collected[0].end == ClockTicks(45));
    }

    SECTION("viewInRange returns ClockTicksIntervalWithId overlapping range") {
        auto range = dis.viewInRange(ClockTicks{5}, ClockTicks{35});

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
    dis.addEvent(ClockTicks{0}, ClockTicks{10});
    dis.addEvent(ClockTicks{20}, ClockTicks{30});
    dis.addEvent(ClockTicks{40}, ClockTicks{50});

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
    dis.addEvent(ClockTicks{100}, ClockTicks{200});
    dis.addEvent(ClockTicks{300}, ClockTicks{400});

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
    dis.addEvent(ClockTicks{0}, ClockTicks{10});
    dis.addEvent(ClockTicks{20}, ClockTicks{30});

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
        series.addEvent(ClockTicksInterval{ClockTicks{0}, ClockTicks{10}});
        series.addEvent(ClockTicksInterval{ClockTicks{5}, ClockTicks{15}});
        REQUIRE(series.size() == 1);
        REQUIRE(series.view()[0].value().start == ClockTicks(0));
        REQUIRE(series.view()[0].value().end == ClockTicks(15));
    }

    SECTION("Overlapping layout preserves intervals on addEvent") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->addEvent(ClockTicksInterval{ClockTicks{0}, ClockTicks{10}});
        series->addEvent(ClockTicksInterval{ClockTicks{5}, ClockTicks{15}});
        REQUIRE(series->layout() == IntervalLayout::Overlapping);
        REQUIRE(series->size() == 2);
    }

    SECTION("Overlapping layout does not suppress contained intervals") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->addEvent(ClockTicksInterval{ClockTicks{100}, ClockTicks{200}});
        series->addEvent(ClockTicksInterval{ClockTicks{120}, ClockTicks{150}});
        REQUIRE(series->size() == 2);
    }

    SECTION("Overlapping layout rejects exact duplicate addEvent") {
        auto series = DigitalIntervalSeries::createOverlapping({});
        series->addEvent(ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});
        series->addEvent(ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});
        REQUIRE(series->size() == 1);
    }

    SECTION("layout propagates through materialize and createView") {
        auto overlapping = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(10)}, TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(30)}});
        auto materialized = overlapping->materialize();
        REQUIRE(materialized->layout() == IntervalLayout::Overlapping);

        auto shared = std::const_pointer_cast<DigitalIntervalSeries const>(overlapping);
        auto view = DigitalIntervalSeries::createView(shared, ClockTicks{0}, ClockTicks{100});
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
        auto filtered = DigitalIntervalSeries::createView(shared, ClockTicks{62}, ClockTicks{65});
        REQUIRE(filtered->size() == 1);
        REQUIRE(filtered->view()[0].value().start == ClockTicks(0));
        REQUIRE(filtered->view()[0].value().end == ClockTicks(100));
    }

    SECTION("Disjoint vector constructors coalesce overlapping, contained, and contiguous intervals identically to addEvent") {
        std::vector<TimeFrameInterval> const raw{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(12)},
                TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(3)},
                TimeFrameInterval{TimeFrameIndex(4), TimeFrameIndex(6)},  // contiguous with [1, 3]
                TimeFrameInterval{TimeFrameIndex(7), TimeFrameIndex(8)},  // contiguous with [4, 6]
                TimeFrameInterval{TimeFrameIndex(11), TimeFrameIndex(15)},// overlaps [10, 12]
                TimeFrameInterval{TimeFrameIndex(12), TimeFrameIndex(13)},// contained in [10, 15]
                TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(22)},
        };

        DigitalIntervalSeries const from_vec(raw);
        DigitalIntervalSeries from_add;
        for (auto const & iv: raw) {
            static_cast<void>(from_add.addEvent(ClockTicks{iv.start.getValue()}, ClockTicks{iv.end.getValue()}));
        }

        REQUIRE(from_vec.layout() == IntervalLayout::Disjoint);
        REQUIRE(from_vec.size() == 3U);
        REQUIRE(from_vec.size() == from_add.size());
        CHECK(from_vec.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(8)});
        CHECK(from_vec.getStoredInterval(1U) == TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(15)});
        CHECK(from_vec.getStoredInterval(2U) == TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(22)});
        for (size_t i = 0; i < from_vec.size(); ++i) {
            CHECK(from_vec.getStoredInterval(i) == from_add.getStoredInterval(i));
        }

        DigitalIntervalSeries const from_pairs(std::vector<std::pair<float, float>>{
                {4.0f, 6.0f},
                {1.0f, 3.0f},
                {7.0f, 8.0f},
                {20.0f, 22.0f}});
        REQUIRE(from_pairs.layout() == IntervalLayout::Disjoint);
        REQUIRE(from_pairs.size() == 2U);
        CHECK(from_pairs.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(8)});
        CHECK(from_pairs.getStoredInterval(1U) == TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(22)});
    }

    SECTION("Overlapping factory preserves overlapping and contiguous intervals without merging") {
        auto series = DigitalIntervalSeries::createOverlapping({
                TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(3)},
                TimeFrameInterval{TimeFrameIndex(4), TimeFrameIndex(6)},
                TimeFrameInterval{TimeFrameIndex(7), TimeFrameIndex(8)},
                TimeFrameInterval{TimeFrameIndex(5), TimeFrameIndex(9)},
        });
        REQUIRE(series->layout() == IntervalLayout::Overlapping);
        REQUIRE(series->size() == 4U);

        // Deleting a middle contiguous interval and re-adding it never coalesces neighbors
        auto registry = std::make_shared<EntityRegistry>();
        EntityId const clock_id = registry->registerTimeFrame("time");
        static_cast<void>(series->bindAndRebuildEntityIds("ovl_adj", registry, clock_id));
        EntityId const mid_id = series->getStoredEntityId(1U);
        EntityId const right_id = series->getStoredEntityId(3U);
        TimeFrameInterval const mid_iv = series->getStoredInterval(1U);

        auto const rm = series->deleteByEntityIdsWithReceipt({mid_id}, NotifyObservers::No);
        REQUIRE(rm.removed_count == 1U);
        REQUIRE(series->size() == 3U);

        auto const add_r = series->addEvent(
                ClockTicks{mid_iv.start.getValue()}, ClockTicks{mid_iv.end.getValue()});
        REQUIRE(add_r.changed);
        CHECK(series->size() == 4U);
        CHECK(registry->isAlive(right_id));
    }

    SECTION("Construction matches incremental addEvent equivalence across random interval sets") {
        std::mt19937_64 rng(0xD150147ULL);// NOLINT(cert-msc51-cpp)
        std::uniform_int_distribution<int64_t> start_dist(-10, 20);
        std::uniform_int_distribution<int64_t> len_dist(0, 6);
        std::uniform_int_distribution<size_t> count_dist(0, 16);

        for (int trial = 0; trial < 200; ++trial) {
            size_t const n = count_dist(rng);
            std::vector<TimeFrameInterval> raw;
            raw.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                int64_t const s = start_dist(rng);
                raw.push_back(TimeFrameInterval{TimeFrameIndex{s}, TimeFrameIndex{s + len_dist(rng)}});
            }

            // Disjoint: vector constructor == incremental addEvent(), and delete+re-add is PureMint
            DigitalIntervalSeries from_vec(raw);
            DigitalIntervalSeries from_add;
            for (auto const & iv: raw) {
                static_cast<void>(from_add.addEvent(ClockTicks{iv.start.getValue()}, ClockTicks{iv.end.getValue()}));
            }
            REQUIRE(from_vec.size() == from_add.size());
            for (size_t i = 0; i < from_vec.size(); ++i) {
                CHECK(from_vec.getStoredInterval(i) == from_add.getStoredInterval(i));
            }
            if (from_vec.size() > 0U) {
                size_t const mid = from_vec.size() / 2U;
                TimeFrameInterval const removed = from_vec.getStoredInterval(mid);
                ClockTicksInterval const removed_ticks{
                        ClockTicks{removed.start.getValue()}, ClockTicks{removed.end.getValue()}};
                size_t const before = from_vec.size();
                REQUIRE(from_vec.removeInterval(removed_ticks).changed);
                REQUIRE(from_vec.size() == before - 1U);
                REQUIRE(from_vec.addEvent(removed_ticks).changed);
                CHECK(from_vec.size() == before);
            }

            // Overlapping: createOverlapping(raw) == createOverlapping({}) + incremental addEvent()
            auto ovl_vec = DigitalIntervalSeries::createOverlapping(raw);
            auto ovl_add = DigitalIntervalSeries::createOverlapping({});
            for (auto const & iv: raw) {
                static_cast<void>(ovl_add->addEvent(ClockTicks{iv.start.getValue()}, ClockTicks{iv.end.getValue()}));
            }
            REQUIRE(ovl_vec->size() == ovl_add->size());
            for (size_t i = 0; i < ovl_vec->size(); ++i) {
                CHECK(ovl_vec->getStoredInterval(i) == ovl_add->getStoredInterval(i));
            }
            if (ovl_vec->size() > 0U) {
                size_t const mid = ovl_vec->size() / 2U;
                TimeFrameInterval const removed = ovl_vec->getStoredInterval(mid);
                ClockTicksInterval const removed_ticks{
                        ClockTicks{removed.start.getValue()}, ClockTicks{removed.end.getValue()}};
                size_t const before = ovl_vec->size();
                REQUIRE(ovl_vec->removeInterval(removed_ticks).changed);
                REQUIRE(ovl_vec->size() == before - 1U);
                REQUIRE(ovl_vec->addEvent(removed_ticks).changed);
                CHECK(ovl_vec->size() == before);
            }
        }
    }
}

TEST_CASE("DigitalIntervalSeries - SortedSpliceReceipt tracks insert, no-op, resize, merge, split, and delete",
          "[DataManager][interval][lineage]") {
    using Neuralyzer::Entity::Lineage::SortedSpliceReceipt;

    DigitalIntervalSeries series;
    CHECK(series.addEvent(ClockTicksInterval{ClockTicks{10}, ClockTicks{12}}) ==
          SortedSpliceReceipt{.n_before = 0U, .splice_pos = 0U, .removed_in = 0U, .inserted_out = 1U, .changed = true});
    CHECK(series.addEvent(ClockTicksInterval{ClockTicks{20}, ClockTicks{22}}) ==
          SortedSpliceReceipt{.n_before = 1U, .splice_pos = 1U, .removed_in = 0U, .inserted_out = 1U, .changed = true});
    // Middle insert between [10, 12] and [20, 22]
    CHECK(series.addEvent(ClockTicksInterval{ClockTicks{15}, ClockTicks{17}}) ==
          SortedSpliceReceipt{.n_before = 2U, .splice_pos = 1U, .removed_in = 0U, .inserted_out = 1U, .changed = true});
    // Contained no-op
    CHECK(series.addEvent(ClockTicksInterval{ClockTicks{15}, ClockTicks{16}}) ==
          SortedSpliceReceipt{.n_before = 3U, .changed = false});
    // 1->1 endpoint extension ([15, 17] -> [15, 18])
    CHECK(series.setEventAtTime(ClockTicks{18}, true) ==
          SortedSpliceReceipt{.n_before = 3U, .splice_pos = 1U, .removed_in = 1U, .inserted_out = 1U, .changed = true});
    // 2->1 bridge merge ([15, 18] + [20, 22] via frame 19 -> [15, 22])
    CHECK(series.setEventAtTime(ClockTicks{19}, true) ==
          SortedSpliceReceipt{.n_before = 3U, .splice_pos = 1U, .removed_in = 2U, .inserted_out = 1U, .changed = true});
    // 1->2 interior split ([15, 22] at frame 18 -> [15, 17] and [19, 22])
    CHECK(series.setEventAtTime(ClockTicks{18}, false) ==
          SortedSpliceReceipt{.n_before = 2U, .splice_pos = 1U, .removed_in = 1U, .inserted_out = 2U, .changed = true});
    // 1->0 exact removal of [15, 17]
    CHECK(series.removeInterval(ClockTicksInterval{ClockTicks{15}, ClockTicks{17}}) ==
          SortedSpliceReceipt{.n_before = 3U, .splice_pos = 1U, .removed_in = 1U, .inserted_out = 0U, .changed = true});
}

TEST_CASE("DigitalIntervalSeries - deleteByEntityIdsWithReceipt produces exact survivor bitmask and zero-alloc no-op",
          "[DataManager][interval][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");
    DigitalIntervalSeries series(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(3)},
            TimeFrameInterval{TimeFrameIndex(5), TimeFrameIndex(7)},
            TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(12)},
            TimeFrameInterval{TimeFrameIndex(15), TimeFrameIndex(18)}});
    static_cast<void>(series.bindAndRebuildEntityIds("intervals", registry, clock_id));

    EntityId const id0 = series.getStoredEntityId(0U);
    EntityId const id1 = series.getStoredEntityId(1U);
    EntityId const id2 = series.getStoredEntityId(2U);
    EntityId const id3 = series.getStoredEntityId(3U);

    auto const noop = series.deleteByEntityIdsWithReceipt({EntityId{999999U}}, NotifyObservers::No);
    CHECK_FALSE(static_cast<bool>(noop));
    CHECK(noop.survivors.allocatedBytes() == 0U);

    auto const receipt = series.deleteByEntityIdsWithReceipt({id0, id2}, NotifyObservers::No);
    REQUIRE(static_cast<bool>(receipt));
    CHECK(receipt.removed_count == 2U);
    CHECK(receipt.survivors.sourceCount() == 4U);
    CHECK(receipt.survivors.survivorCount() == 2U);
    CHECK(receipt.survivors.mapDstToSrc(0U) == 1U);
    CHECK(receipt.survivors.mapDstToSrc(1U) == 3U);
    CHECK(series.size() == 2U);
    CHECK(series.getStoredEntityId(0U) == id1);
    CHECK(series.getStoredEntityId(1U) == id3);
    CHECK_FALSE(registry->isAlive(id0));
    CHECK_FALSE(registry->isAlive(id2));
}

TEST_CASE("DigitalIntervalSeries - copyByEntityIdsWithReceipt reads View sources and tracks Disjoint coalescing",
          "[DataManager][interval][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");

    auto backing = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(3)},
            TimeFrameInterval{TimeFrameIndex(5), TimeFrameIndex(7)},
            TimeFrameInterval{TimeFrameIndex(15), TimeFrameIndex(18)}});
    static_cast<void>(backing->bindAndRebuildEntityIds("backing_iv", registry, clock_id));
    auto view_src = DigitalIntervalSeries::createView(backing, ClockTicks{0}, ClockTicks{10});
    REQUIRE(view_src->isView());
    REQUIRE(view_src->size() == 2U);// [1, 3] (idx 0) and [5, 7] (idx 1)

    DigitalIntervalSeries dst(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(2), TimeFrameIndex(6)},
            TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(22)}});
    static_cast<void>(dst.bindAndRebuildEntityIds("dst_iv", registry, clock_id));

    std::unordered_set<EntityId> undo_ids;
    std::vector<TimeFrameInterval> absorbed_ivs;
    auto const cr = view_src->copyByEntityIdsWithReceipt(
            dst,
            {view_src->getStoredEntityId(0U), view_src->getStoredEntityId(1U)},
            NotifyObservers::No,
            &undo_ids,
            &absorbed_ivs);
    REQUIRE(static_cast<bool>(cr));
    CHECK(cr.copied_count == 2U);
    CHECK(undo_ids == std::unordered_set<EntityId>{dst.getStoredEntityId(0U)});
    CHECK(absorbed_ivs ==
          std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(2), TimeFrameIndex(6)}});

    // Merged dst[0] = [1, 7] traces to BOTH view_src[0] and view_src[1] AND absorbed dst_before[0],
    // while untouched dst[1] = [20, 22] traces only to dst_before[1]
    std::vector<std::size_t> scratch;
    cr.dst_from_src.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U, 1U});
    cr.dst_retained_or_absorbed.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    cr.dst_from_src.mapDstToSrc(1U, scratch);
    CHECK(scratch.empty());
    cr.dst_retained_or_absorbed.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{1U});
}

TEST_CASE("DigitalIntervalSeries - copyByEntityIdsWithReceipt converts bounds via bound TimeFrames",
          "[DataManager][interval][lineage][ClockTicks]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const fast_clk = registry->registerTimeFrame("fast");
    EntityId const slow_clk = registry->registerTimeFrame("slow");

    auto const fast_tf = makeUniformTimeFrame(61);
    auto const slow_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60});

    DigitalIntervalSeries src(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(30)}});
    src.setTimeFrame(fast_tf);
    static_cast<void>(src.bindAndRebuildEntityIds("fast_iv", registry, fast_clk));

    DigitalIntervalSeries dst;
    dst.setTimeFrame(slow_tf);
    static_cast<void>(dst.bindAndRebuildEntityIds("slow_iv", registry, slow_clk));

    std::unordered_set<EntityId> minted;
    auto const cr = src.copyByEntityIdsWithReceipt(
            dst, {src.getStoredEntityId(0U)}, NotifyObservers::No, &minted);
    REQUIRE(cr.copied_count == 1U);
    CHECK(minted.size() == 1U);
    REQUIRE(dst.size() == 1U);
    CHECK(dst.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(3)});
}

TEST_CASE("DigitalIntervalSeries - owningIntervalsSpan and owningEntityIdsSpan expose zero-copy owning buffers only",
          "[DataManager][interval][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");

    auto owning = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(2), TimeFrameIndex(5)},
            TimeFrameInterval{TimeFrameIndex(8), TimeFrameIndex(12)},
            TimeFrameInterval{TimeFrameIndex(16), TimeFrameIndex(20)}});
    owning->setTimeFrame(makeUniformTimeFrame(100));
    static_cast<void>(owning->bindAndRebuildEntityIds("owning_iv", registry, clock_id));

    auto const iv_span = owning->owningIntervalsSpan();
    auto const id_span = owning->owningEntityIdsSpan();
    REQUIRE(iv_span.size() == 3U);
    REQUIRE(id_span.size() == 3U);
    for (std::size_t i = 0U; i < 3U; ++i) {
        CHECK(iv_span[i] == owning->getStoredInterval(i));
        CHECK(id_span[i] == owning->getStoredEntityId(i));
    }

    auto view_series = DigitalIntervalSeries::createView(owning, ClockTicks{0}, ClockTicks{15});
    REQUIRE(view_series->isView());
    CHECK(view_series->owningIntervalsSpan().empty());
    CHECK(view_series->owningEntityIdsSpan().empty());

    std::vector<IntervalWithId> const lazy_backing{
            IntervalWithId(TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(4)}, EntityId{201U}),
            IntervalWithId(TimeFrameInterval{TimeFrameIndex(9), TimeFrameIndex(11)}, EntityId{202U})};
    auto lazy_series = DigitalIntervalSeries::createFromView(
            std::views::all(lazy_backing), lazy_backing.size(), owning->getTimeFrame());
    REQUIRE(lazy_series->isLazy());
    CHECK(lazy_series->owningIntervalsSpan().empty());
    CHECK(lazy_series->owningEntityIdsSpan().empty());
}

TEST_CASE("DigitalIntervalSeries - ClockTicks mutations honor Nearest, Exact, unbound, and empty clocks",
          "[DataManager][interval][ClockTicks]") {
    SECTION("Non-identity bound clock with Nearest vs Exact") {
        // Frames 0..5 at physical ticks {10, 20, 30, 40, 50, 60}
        auto const tf = std::make_shared<TimeFrame>(std::vector<int>{10, 20, 30, 40, 50, 60});
        DigitalIntervalSeries series;
        series.setTimeFrame(tf);

        // Exact miss is a no-op; Exact hit succeeds
        CHECK_FALSE(series.addEvent(ClockTicks{15}, ClockTicks{30}, ClockLookupMode::Exact));
        CHECK(series.size() == 0U);
        CHECK(series.addEvent(ClockTicks{20}, ClockTicks{30}, ClockLookupMode::Exact));
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{2}});

        // Nearest (default) snaps [48, 62] -> frames [4, 5] (ticks [50, 60])
        CHECK(series.addEvent(ClockTicksInterval{ClockTicks{48}, ClockTicks{62}}));
        REQUIRE(series.size() == 2U);
        CHECK(series.getStoredInterval(1U) == TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{5}});

        // Inverted range is a safe no-op
        CHECK_FALSE(series.addEvent(ClockTicks{50}, ClockTicks{20}));
        CHECK(series.size() == 2U);

        // hasIntervalAtTime with Nearest vs Exact
        CHECK(series.hasIntervalAtTime(ClockTicks{20}, ClockLookupMode::Exact));
        CHECK_FALSE(series.hasIntervalAtTime(ClockTicks{24}, ClockLookupMode::Exact));
        CHECK(series.hasIntervalAtTime(ClockTicks{24}, ClockLookupMode::Nearest));
        CHECK_FALSE(series.hasIntervalAtTime(ClockTicks{40}, ClockLookupMode::Exact));

        // setEventAtTime bridges frame 3 (tick 40) to merge [1, 2] and [4, 5] into [1, 5]
        CHECK_FALSE(series.setEventAtTime(ClockTicks{41}, true, ClockLookupMode::Exact));
        CHECK(series.setEventAtTime(ClockTicks{41}, true, ClockLookupMode::Nearest));
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{5}});

        // Split at frame 3 (tick 40) via setEventAtTime(false)
        CHECK(series.setEventAtTime(ClockTicks{40}, false, ClockLookupMode::Exact));
        REQUIRE(series.size() == 2U);

        // removeInterval with Exact miss vs Exact hit
        CHECK_FALSE(series.removeInterval(
                ClockTicksInterval{ClockTicks{21}, ClockTicks{30}}, ClockLookupMode::Exact));
        CHECK(series.removeInterval(
                ClockTicksInterval{ClockTicks{20}, ClockTicks{30}}, ClockLookupMode::Exact));
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{5}});

        // removeIntervals skips Exact misses and removes matching interval
        size_t const removed = series.removeIntervals(
                {ClockTicksInterval{ClockTicks{49}, ClockTicks{60}},
                 ClockTicksInterval{ClockTicks{50}, ClockTicks{60}}},
                ClockLookupMode::Exact);
        CHECK(removed == 1U);
        CHECK(series.size() == 0U);
    }

    SECTION("Unbound series falls back 1:1 to TimeFrameIndex") {
        DigitalIntervalSeries series;
        CHECK(series.addEvent(ClockTicks{2}, ClockTicks{4}, ClockLookupMode::Exact));
        CHECK(series.hasIntervalAtTime(ClockTicks{3}, ClockLookupMode::Exact));
        CHECK_FALSE(series.hasIntervalAtTime(ClockTicks{5}, ClockLookupMode::Exact));
        CHECK(series.setEventAtTime(ClockTicks{3}, false, ClockLookupMode::Exact));
        REQUIRE(series.size() == 2U);
        CHECK(series.removeInterval(
                ClockTicksInterval{ClockTicks{2}, ClockTicks{2}}, ClockLookupMode::Exact));
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{4}});
    }

    SECTION("Empty bound clock is a safe no-op") {
        DigitalIntervalSeries series;
        series.setTimeFrame(std::make_shared<TimeFrame>());
        CHECK_FALSE(series.addEvent(ClockTicks{0}, ClockTicks{10}));
        CHECK_FALSE(series.setEventAtTime(ClockTicks{0}, true));
        CHECK_FALSE(series.hasIntervalAtTime(ClockTicks{0}));
        CHECK_FALSE(series.removeInterval(ClockTicksInterval{ClockTicks{0}, ClockTicks{10}}));
        CHECK(series.removeIntervals({ClockTicksInterval{ClockTicks{0}, ClockTicks{10}}}) == 0U);
    }
}

TEST_CASE("DigitalIntervalSeries - ClockTicks viewInRange and createView",
          "[DataManager][interval][ClockTicks]") {
    // Frames 0..5 at physical ticks {10, 20, 30, 40, 50, 60}
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{10, 20, 30, 40, 50, 60});
    auto const series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{1}},// [10, 20]
            TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{4}},// [40, 50]
    });
    series->setTimeFrame(tf);

    SECTION("Inclusive physical ClockTicks range query and CoW view") {
        // Physical [15, 45] spans frames [1, 3] -> overlaps both [0, 1] and [3, 4]
        std::vector<ClockTicksInterval> got;
        for (auto const iv: series->viewInRange(ClockTicks{15}, ClockTicks{45})) {
            got.push_back(iv.interval);
        }
        REQUIRE(got.size() == 2U);
        CHECK(got[0] == ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});
        CHECK(got[1] == ClockTicksInterval{ClockTicks{40}, ClockTicks{50}});

        // Physical [35, 55] spans frames [3, 4] -> overlaps only [3, 4]
        auto const view = DigitalIntervalSeries::createView(
                series, ClockTicksInterval{ClockTicks{35}, ClockTicks{55}});
        REQUIRE(view != nullptr);
        REQUIRE(view->isView());
        REQUIRE(view->size() == 1U);
        CHECK(view->getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{4}});
    }

    SECTION("Sub-frame gap straddling returns enclosing interval while gaps between intervals return empty") {
        // Sub-frame query strictly inside [10, 20] (between frame 0 tick 10 and frame 1 tick 20)
        std::vector<ClockTicksInterval> inside_gap;
        for (auto const iv: series->viewInRange(ClockTicks{11}, ClockTicks{19})) {
            inside_gap.push_back(iv.interval);
        }
        REQUIRE(inside_gap.size() == 1U);
        CHECK(inside_gap[0] == ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});

        // Point query at tick 15 strictly inside [10, 20]
        std::vector<ClockTicksInterval> point_in_gap;
        for (auto const iv: series->viewInRange(ClockTicks{15}, ClockTicks{15})) {
            point_in_gap.push_back(iv.interval);
        }
        REQUIRE(point_in_gap.size() == 1U);
        CHECK(point_in_gap[0] == ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});

        // Sub-frame gap strictly between frame 1 (tick 20) and frame 2 (tick 30)
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{21}, ClockTicks{29})));
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{0}, ClockTicks{9})));
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{61}, ClockTicks{100})));
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{50}, ClockTicks{10})));

        auto const empty_view = DigitalIntervalSeries::createView(series, ClockTicks{21}, ClockTicks{29});
        REQUIRE(empty_view != nullptr);
        CHECK(empty_view->isView());
        CHECK(empty_view->size() == 0U);
        CHECK(DigitalIntervalSeries::createView(
                      std::shared_ptr<DigitalIntervalSeries const>{}, ClockTicks{0}, ClockTicks{10}) ==
              nullptr);

        auto const empty_clock_series = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{1}}});
        empty_clock_series->setTimeFrame(std::make_shared<TimeFrame>());
        CHECK(std::ranges::empty(empty_clock_series->viewInRange(ClockTicks{0}, ClockTicks{100})));
        auto const empty_clock_view = DigitalIntervalSeries::createView(
                empty_clock_series, ClockTicks{0}, ClockTicks{100});
        REQUIRE(empty_clock_view != nullptr);
        CHECK(empty_clock_view->size() == 0U);
    }

    SECTION("Unbound viewInRange falls back 1:1") {
        DigitalIntervalSeries unbound(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{4}},
                TimeFrameInterval{TimeFrameIndex{8}, TimeFrameIndex{10}}});
        std::vector<ClockTicksInterval> got;
        for (auto const iv: unbound.viewInRange(ClockTicksInterval{ClockTicks{3}, ClockTicks{6}})) {
            got.push_back(iv.interval);
        }
        REQUIRE(got.size() == 1U);
        CHECK(got[0] == ClockTicksInterval{ClockTicks{2}, ClockTicks{4}});
    }
}

TEST_CASE("DigitalIntervalSeries - Disjoint coalesce, trim, and split sync resolveBatchEditVersions",
          "[DataManager][interval][entity][version]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clk = registry->registerTimeFrame("time");
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60});

    DigitalIntervalSeries series(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{2}},
            TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{5}}});
    series.setTimeFrame(tf);
    EntityId const cid = series.bindAndRebuildEntityIds("trials", registry, clk);

    EntityId const e0 = series.getStoredEntityId(0U);
    EntityId const e1 = series.getStoredEntityId(1U);
    std::array<EntityId, 2> const tracked{e0, e1};
    std::array<std::uint32_t, 2> versions{};
    registry->resolveBatchEditVersions(tracked, versions, cid);
    CHECK(versions == std::array<std::uint32_t, 2>{1U, 1U});

    // Bridging frame 3 (tick 30) coalesces [1, 2] and [4, 5] into [1, 5]:
    // earliest e0 survives with bumped edit_version (2), absorbed e1 is tombstoned (0).
    CHECK(series.setEventAtTime(ClockTicks{30}, true).changed);
    registry->resolveBatchEditVersions(tracked, versions, cid);
    CHECK(versions == std::array<std::uint32_t, 2>{2U, 0U});

    // Trimming start endpoint (frame 1 / tick 10) mutates e0 in place -> edit_version 3.
    CHECK(series.setEventAtTime(ClockTicks{10}, false).changed);
    registry->resolveBatchEditVersions(tracked, versions, cid);
    CHECK(versions == std::array<std::uint32_t, 2>{3U, 0U});

    // Splitting interior frame 3 (tick 30) tombstones parent e0 (0) and mints two fresh v1 children.
    CHECK(series.setEventAtTime(ClockTicks{30}, false).changed);
    registry->resolveBatchEditVersions(tracked, versions, cid);
    CHECK(versions == std::array<std::uint32_t, 2>{0U, 0U});
    REQUIRE(series.size() == 2U);
    std::array<EntityId, 2> const children{series.getStoredEntityId(0U), series.getStoredEntityId(1U)};
    registry->resolveBatchEditVersions(children, versions, cid);
    CHECK(versions == std::array<std::uint32_t, 2>{1U, 1U});
}

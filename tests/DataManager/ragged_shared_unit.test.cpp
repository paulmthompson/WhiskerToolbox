/**
 * @file ragged_shared_unit.test.cpp
 * @brief Shared unit tests for all RaggedTimeSeries-derived types
 *
 * These tests exercise the common contract of RaggedTimeSeries<TData>:
 *   - add / get / clear at time
 *   - entity ID retrieval
 *   - observer notification
 *   - edge cases (empty data, non-existent times, add-clear-add)
 *   - getElementsInRange
 *
 * NO DataManager dependency — pure unit tests against the data object alone.
 * New data types (e.g. PointData) are added by:
 *   1. Adding a RaggedTestTraits specialization
 *   2. Adding the type to the TEMPLATE_TEST_CASE type list below
 */

#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "fixtures/RaggedTestTraits.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

// ============================================================================
// Type list — add new RaggedTimeSeries-derived types here
// ============================================================================
TEMPLATE_TEST_CASE("RaggedTimeSeries - Add and retrieve data",
                   "[ragged][data][core][add][get]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    SECTION("Adding single element at a time") {
        Traits::add(data, TimeFrameIndex(0), Traits::sample1());

        auto result = data.getAtTime(TimeFrameIndex(0));
        REQUIRE(result.size() == 1);
    }

    SECTION("Adding multiple elements at same time") {
        Traits::add(data, TimeFrameIndex(0), Traits::sample1());
        Traits::add(data, TimeFrameIndex(0), Traits::sample2());

        auto result = data.getAtTime(TimeFrameIndex(0));
        REQUIRE(result.size() == 2);
    }

    SECTION("Adding elements at different times") {
        Traits::add(data, TimeFrameIndex(10), Traits::sample1());
        Traits::add(data, TimeFrameIndex(20), Traits::sample2());

        REQUIRE(data.getAtTime(TimeFrameIndex(10)).size() == 1);
        REQUIRE(data.getAtTime(TimeFrameIndex(20)).size() == 1);
        REQUIRE(data.getAtTime(TimeFrameIndex(15)).empty());
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - Clear data at time",
                   "[ragged][data][core][clear]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    std::vector<int> times = {5, 10, 15, 20, 25};
    auto timeframe = std::make_shared<TimeFrame>(times);
    data.setTimeFrame(timeframe);

    Traits::add(data, TimeFrameIndex(0), Traits::sample1());
    Traits::add(data, TimeFrameIndex(0), Traits::sample2());
    Traits::add(data, TimeFrameIndex(10), Traits::sample3());

    SECTION("Clear removes data at specified time only") {
        static_cast<void>(data.clearAtTime(TimeIndexAndFrame(0, timeframe.get()),
                                           NotifyObservers::No));

        REQUIRE(data.getAtTime(TimeFrameIndex(0)).empty());
        REQUIRE(data.getAtTime(TimeFrameIndex(10)).size() == 1);
    }

    SECTION("Clear non-existent time returns false") {
        REQUIRE_FALSE(data.clearAtTime(TimeIndexAndFrame(42, nullptr),
                                       NotifyObservers::No));
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - Entity ID retrieval",
                   "[ragged][data][entity][lookup]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    Traits::add(data, TimeFrameIndex(10), Traits::sample1());
    Traits::add(data, TimeFrameIndex(10), Traits::sample2());
    Traits::add(data, TimeFrameIndex(20), Traits::sample3());

    SECTION("Entity IDs at populated time") {
        auto ids = data.getEntityIdsAtTime(TimeFrameIndex(10));
        REQUIRE(ids.size() == 2);
    }

    SECTION("Entity IDs at empty time") {
        auto ids = data.getEntityIdsAtTime(TimeFrameIndex(99));
        REQUIRE(ids.empty());
    }

    SECTION("Entity lookup without registry returns nullopt") {
        EntityId fake_entity = EntityId(12345);
        auto result = data.getDataByEntityId(fake_entity);
        REQUIRE_FALSE(result.has_value());
    }

    SECTION("Batch entity lookup without registry returns empty") {
        std::vector<EntityId> fake_entities = {EntityId(12345), EntityId(67890)};
        auto results = data.getDataByEntityIds(fake_entities);
        REQUIRE(std::ranges::distance(results) == 0);
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - Observer notification",
                   "[ragged][data][observer]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    int notification_count = 0;
    static_cast<void>(data.addObserver([&notification_count]() {
        notification_count++;
    }));

    SECTION("addAtTime with NotifyObservers::Yes triggers observer") {
        Traits::add(data, TimeFrameIndex(0), Traits::sample1(), NotifyObservers::Yes);
        REQUIRE(notification_count == 1);
    }

    SECTION("addAtTime with NotifyObservers::No does not trigger") {
        Traits::add(data, TimeFrameIndex(0), Traits::sample1(), NotifyObservers::No);
        REQUIRE(notification_count == 0);
    }

    SECTION("clearAtTime with NotifyObservers::Yes triggers observer") {
        Traits::add(data, TimeFrameIndex(0), Traits::sample1(), NotifyObservers::No);
        REQUIRE(notification_count == 0);

        REQUIRE(data.clearAtTime(TimeIndexAndFrame(0, nullptr), NotifyObservers::Yes));
        REQUIRE(notification_count == 1);
    }

    SECTION("Manual notifyObservers triggers observer once") {
        Traits::add(data, TimeFrameIndex(0), Traits::sample1(), NotifyObservers::No);
        Traits::add(data, TimeFrameIndex(1), Traits::sample2(), NotifyObservers::No);
        REQUIRE(notification_count == 0);

        data.notifyObservers();
        REQUIRE(notification_count == 1);
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - Edge cases",
                   "[ragged][data][edge]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    SECTION("Get at non-existent time returns empty") {
        REQUIRE(data.getAtTime(TimeFrameIndex(999)).empty());
    }

    SECTION("Add-clear-add preserves consistency") {
        Traits::add(data, TimeFrameIndex(5), Traits::sample1());

        REQUIRE(data.clearAtTime(TimeIndexAndFrame(5, nullptr), NotifyObservers::No));

        Traits::add(data, TimeFrameIndex(5), Traits::sample2());

        auto result = data.getAtTime(TimeFrameIndex(5));
        REQUIRE(result.size() == 1);
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - getElementsInRange",
                   "[ragged][data][range]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    std::vector<int> times = {5, 10, 15, 20, 25};
    auto timeframe = std::make_shared<TimeFrame>(times);
    data.setTimeFrame(timeframe);

    // Add data at multiple time points
    Traits::add(data, TimeFrameIndex(5), Traits::sample1());
    Traits::add(data, TimeFrameIndex(10), Traits::sample1());
    Traits::add(data, TimeFrameIndex(10), Traits::sample2());// 2nd at same time
    Traits::add(data, TimeFrameIndex(15), Traits::sample3());
    Traits::add(data, TimeFrameIndex(20), Traits::sample1());
    Traits::add(data, TimeFrameIndex(25), Traits::sample2());

    SECTION("Range includes some data") {
        TimeFrameInterval interval{TimeFrameIndex(10), TimeFrameIndex(20)};
        size_t count = 0;
        for (auto [time, entity_id, data_ref]: data.getElementsInRange(interval)) {
            (void) entity_id;
            (void) data_ref;
            REQUIRE(time.getValue() >= 10);
            REQUIRE(time.getValue() <= 20);
            count++;
        }
        REQUIRE(count == 4);// 2 at 10, 1 at 15, 1 at 20
    }

    SECTION("Range includes all data") {
        TimeFrameInterval interval{TimeFrameIndex(0), TimeFrameIndex(30)};
        size_t count = 0;
        for (auto [time, entity_id, data_ref]: data.getElementsInRange(interval)) {
            (void) time;
            (void) entity_id;
            (void) data_ref;
            count++;
        }
        REQUIRE(count == 6);
    }

    SECTION("Range includes no data") {
        TimeFrameInterval interval{TimeFrameIndex(100), TimeFrameIndex(200)};
        size_t count = 0;
        for (auto [time, entity_id, data_ref]: data.getElementsInRange(interval)) {
            (void) time;
            (void) entity_id;
            (void) data_ref;
            count++;
        }
        REQUIRE(count == 0);
    }

    SECTION("Range with single time point") {
        TimeFrameInterval interval{TimeFrameIndex(15), TimeFrameIndex(15)};
        size_t count = 0;
        for (auto [time, entity_id, data_ref]: data.getElementsInRange(interval)) {
            (void) entity_id;
            (void) data_ref;
            REQUIRE(time.getValue() == 15);
            count++;
        }
        REQUIRE(count == 1);
    }

    SECTION("Range with start > end returns empty") {
        TimeFrameInterval interval{TimeFrameIndex(20), TimeFrameIndex(10)};
        size_t count = 0;
        for (auto [time, entity_id, data_ref]: data.getElementsInRange(interval)) {
            (void) time;
            (void) entity_id;
            (void) data_ref;
            count++;
        }
        REQUIRE(count == 0);
    }

    SECTION("Range with same source/target timeframe") {
        TimeFrameInterval interval{TimeFrameIndex(10), TimeFrameIndex(20)};
        size_t count = 0;
        for (auto [time, entity_id, data_ref]: data.getElementsInRange(interval, *timeframe)) {
            (void) entity_id;
            (void) data_ref;
            REQUIRE(time.getValue() >= 10);
            REQUIRE(time.getValue() <= 20);
            count++;
        }
        REQUIRE(count == 4);
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - getElementsInRange with timeframe conversion",
                   "[ragged][data][range][timeframe]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    // Source timeframe (video frames)
    std::vector<int> video_times = {0, 10, 20, 30, 40};
    auto video_timeframe = std::make_shared<TimeFrame>(video_times);

    // Target timeframe (data sampling — 2× resolution)
    std::vector<int> data_times = {0, 5, 10, 15, 20, 25, 30, 35, 40};
    auto data_timeframe = std::make_shared<TimeFrame>(data_times);

    data.setTimeFrame(data_timeframe);

    // Data at data-timeframe indices 2 (time=10), 3 (time=15), 4 (time=20)
    Traits::add(data, TimeFrameIndex(2), Traits::sample1());
    Traits::add(data, TimeFrameIndex(3), Traits::sample2());
    Traits::add(data, TimeFrameIndex(4), Traits::sample3());

    // Query video frames 1–2 (times 10–20) → should map to data indices 2–4
    TimeFrameInterval video_interval{TimeFrameIndex(1), TimeFrameIndex(2)};
    size_t count = 0;
    for (auto [time, entity_id, data_ref]: data.getElementsInRange(video_interval, *video_timeframe)) {
        (void) entity_id;
        (void) data_ref;
        REQUIRE(time.getValue() >= 2);
        REQUIRE(time.getValue() <= 4);
        count++;
    }
    REQUIRE(count == 3);
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - hasDataAtTime, getCountAtTime, and getSpanAtTime",
                   "[ragged][data][span]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    TestType data;

    CHECK_FALSE(data.hasDataAtTime(TimeFrameIndex(10)));
    CHECK(data.getCountAtTime(TimeFrameIndex(10)) == 0);
    CHECK(data.getSpanAtTime(TimeFrameIndex(10)).empty());

    Traits::add(data, TimeFrameIndex(10), Traits::sample1());
    Traits::add(data, TimeFrameIndex(10), Traits::sample2());
    Traits::add(data, TimeFrameIndex(20), Traits::sample3());

    CHECK(data.hasDataAtTime(TimeFrameIndex(10)));
    CHECK_FALSE(data.hasDataAtTime(TimeFrameIndex(15)));
    CHECK(data.getCountAtTime(TimeFrameIndex(10)) == 2);
    CHECK(data.getCountAtTime(TimeFrameIndex(20)) == 1);
    CHECK(data.getCountAtTime(TimeFrameIndex(15)) == 0);

    auto const span10 = data.getSpanAtTime(TimeFrameIndex(10));
    REQUIRE(span10.size() == 2);
    auto const span20 = data.getSpanAtTime(TimeFrameIndex(20));
    REQUIRE(span20.size() == 1);
    CHECK(data.getSpanAtTime(TimeFrameIndex(15)).empty());

    auto const src = std::make_shared<TestType>();
    Traits::add(*src, TimeFrameIndex(10), Traits::sample1());
    Traits::add(*src, TimeFrameIndex(10), Traits::sample2());
    Traits::add(*src, TimeFrameIndex(20), Traits::sample3());
    auto const view = TestType::createView(src, TimeFrameIndex(10), TimeFrameIndex(10));
    REQUIRE(view != nullptr);
    CHECK(view->getSpanAtTime(TimeFrameIndex(10)).size() == 2);
    CHECK(view->getSpanAtTime(TimeFrameIndex(20)).empty());
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - ClockTicks queries, mutations, ranges, and views",
                   "[ragged][data][clock_ticks]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;

    SECTION("Nearest vs Exact queries on non-uniform clock with dropout gap") {
        // Frame 0 -> 100, Frame 1 -> 200, Frame 2 -> 5000, Frame 3 -> 5100
        auto const tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
                ClockTicks{100}, ClockTicks{200}, ClockTicks{5000}, ClockTicks{5100}});

        TestType data;
        data.setTimeFrame(tf);
        data.addAtTime(ClockTicks{100}, Traits::sample1(), NotifyObservers::No);
        data.addAtTime(ClockTicks{200}, Traits::sample2(), NotifyObservers::No);
        data.addAtTime(ClockTicks{200}, Traits::sample3(), NotifyObservers::No);
        data.addAtTime(ClockTicks{5000}, Traits::sample1(), NotifyObservers::No);

        // Exact hits work in both Nearest (default) and Exact modes
        CHECK(data.hasDataAtTime(ClockTicks{100}));
        CHECK(data.hasDataAtTime(ClockTicks{100}, ClockLookupMode::Exact));
        CHECK(data.getCountAtTime(ClockTicks{200}) == 2);
        CHECK(data.getCountAtTime(ClockTicks{200}, ClockLookupMode::Exact) == 2);
        CHECK(data.getSpanAtTime(ClockTicks{200}, ClockLookupMode::Exact).size() == 2);
        CHECK(data.getAtTime(ClockTicks{5000}, ClockLookupMode::Exact).size() == 1);
        CHECK(data.getEntityIdsAtTime(ClockTicks{200}, ClockLookupMode::Exact).size() == 2);

        // Nearest snaps across interior points, midpoint tie breaks toward preceding, and clamps out-of-bounds
        CHECK(data.getCountAtTime(ClockTicks{140}, ClockLookupMode::Nearest) == 1); // snaps to 100
        CHECK(data.getCountAtTime(ClockTicks{150}, ClockLookupMode::Nearest) == 1); // midpoint -> 100
        CHECK(data.getCountAtTime(ClockTicks{160}, ClockLookupMode::Nearest) == 2); // snaps to 200
        CHECK(data.getCountAtTime(ClockTicks{0}, ClockLookupMode::Nearest) == 1);   // clamps to 100
        CHECK(data.getCountAtTime(ClockTicks{9999}, ClockLookupMode::Nearest) == 0);// clamps to 5100 (empty)

        // Exact misses return empty / 0 / false without snapping
        CHECK_FALSE(data.hasDataAtTime(ClockTicks{150}, ClockLookupMode::Exact));
        CHECK(data.getCountAtTime(ClockTicks{160}, ClockLookupMode::Exact) == 0);
        CHECK(data.getSpanAtTime(ClockTicks{160}, ClockLookupMode::Exact).empty());
        CHECK(data.getAtTime(ClockTicks{160}, ClockLookupMode::Exact).empty());
        CHECK(data.getEntityIdsAtTime(ClockTicks{160}, ClockLookupMode::Exact).empty());
        CHECK_FALSE(data.hasDataAtTime(ClockTicks{0}, ClockLookupMode::Exact));
        CHECK_FALSE(data.hasDataAtTime(ClockTicks{5100}, ClockLookupMode::Exact));
    }

    SECTION("Cross-clock queries align via shared physical ClockTicks") {
        auto const fast_tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
                ClockTicks{0}, ClockTicks{10}, ClockTicks{20}, ClockTicks{30}, ClockTicks{40}, ClockTicks{50}, ClockTicks{60}});
        auto const coarse_tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
                ClockTicks{0}, ClockTicks{30}, ClockTicks{60}});

        TestType coarse_data;
        coarse_data.setTimeFrame(coarse_tf);
        coarse_data.addAtTime(ClockTicks{30}, Traits::sample2(), NotifyObservers::No);

        // Fast index 3 is tick 30 (exact hit on coarse frame 1); fast index 2 is tick 20 (nearest -> coarse frame 1)
        ClockTicks const fast_t3 = fast_tf->getTimeAtIndex(TimeFrameIndex{3});
        ClockTicks const fast_t2 = fast_tf->getTimeAtIndex(TimeFrameIndex{2});

        CHECK(coarse_data.getCountAtTime(fast_t3, ClockLookupMode::Exact) == 1);
        CHECK(coarse_data.getCountAtTime(fast_t2, ClockLookupMode::Nearest) == 1);
        CHECK(coarse_data.getCountAtTime(fast_t2, ClockLookupMode::Exact) == 0);
    }

    SECTION("ClockTicks mutators and clearAtTimeWithReceipt respect Nearest and Exact") {
        auto const tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
                ClockTicks{10}, ClockTicks{20}, ClockTicks{30}});
        TestType data;
        data.setTimeFrame(tf);

        // Exact miss on addAtTime is a clean no-op (no mutation, no version bump)
        auto const version_before = data.version();
        auto const sample1_lval = Traits::sample1();
        CHECK(data.addAtTime(ClockTicks{15}, sample1_lval, NotifyObservers::No, ClockLookupMode::Exact) ==
              EntityId{0});
        CHECK(data.addAtTime(ClockTicks{15}, Traits::sample2(), NotifyObservers::No, ClockLookupMode::Exact) ==
              EntityId{0});
        data.addAtTime(ClockTicks{15}, std::vector{Traits::sample1(), Traits::sample2()}, NotifyObservers::No, ClockLookupMode::Exact);
        CHECK(data.getTotalEntryCount() == 0);
        CHECK(data.version() == version_before);

        // Exact hit inserts cleanly
        (void) data.addAtTime(ClockTicks{20}, Traits::sample1(), NotifyObservers::No, ClockLookupMode::Exact);
        data.addAtTime(ClockTicks{30}, std::vector{Traits::sample2(), Traits::sample3()}, NotifyObservers::No, ClockLookupMode::Exact);
        CHECK(data.getCountAtTime(ClockTicks{20}, ClockLookupMode::Exact) == 1);
        CHECK(data.getCountAtTime(ClockTicks{30}, ClockLookupMode::Exact) == 2);

        // Exact miss on clearAtTime / clearAtTimeWithReceipt does not mutate
        CHECK_FALSE(data.clearAtTime(ClockTicks{21}, NotifyObservers::No, ClockLookupMode::Exact));
        auto const miss_receipt = data.clearAtTimeWithReceipt(ClockTicks{21}, NotifyObservers::No, ClockLookupMode::Exact);
        CHECK(miss_receipt.removed_count == 0);
        CHECK(data.getCountAtTime(ClockTicks{20}, ClockLookupMode::Exact) == 1);

        // Nearest clear removes frame 1 (tick 20) via tick 21; Exact receipt clears frame 2 (tick 30)
        CHECK(data.clearAtTime(ClockTicks{21}, NotifyObservers::No, ClockLookupMode::Nearest));
        CHECK(data.getCountAtTime(ClockTicks{20}, ClockLookupMode::Exact) == 0);

        auto const hit_receipt = data.clearAtTimeWithReceipt(ClockTicks{30}, NotifyObservers::No, ClockLookupMode::Exact);
        CHECK(hit_receipt.removed_count == 2);
        CHECK(data.getTotalEntryCount() == 0);
    }

    SECTION("Empty TimeFrame safely returns empty/no-op and nullptr TimeFrame falls back 1:1") {
        auto const empty_tf = std::make_shared<TimeFrame>();
        TestType empty_clock_data;
        empty_clock_data.setTimeFrame(empty_tf);

        auto const v0 = empty_clock_data.version();
        CHECK(empty_clock_data.addAtTime(ClockTicks{10}, Traits::sample1(), NotifyObservers::No) == EntityId{0});
        CHECK(empty_clock_data.version() == v0);
        CHECK(empty_clock_data.getTotalEntryCount() == 0);
        CHECK_FALSE(empty_clock_data.hasDataAtTime(ClockTicks{10}));
        CHECK(empty_clock_data.getCountAtTime(ClockTicks{10}) == 0);
        CHECK(empty_clock_data.getSpanAtTime(ClockTicks{10}).empty());
        CHECK(empty_clock_data.getAtTime(ClockTicks{10}).empty());
        CHECK(empty_clock_data.getEntityIdsAtTime(ClockTicks{10}).empty());
        CHECK_FALSE(empty_clock_data.clearAtTime(ClockTicks{10}, NotifyObservers::No));

        // Unbound container (_time_frame == nullptr) falls back 1:1
        TestType unbound;
        (void) unbound.addAtTime(ClockTicks{7}, Traits::sample1(), NotifyObservers::No, ClockLookupMode::Exact);
        CHECK(unbound.hasDataAtTime(ClockTicks{7}, ClockLookupMode::Exact));
        CHECK(unbound.getCountAtTime(ClockTicks{7}) == 1);
        CHECK(unbound.getAtTime(ClockTicks{7}).size() == 1);
        CHECK(unbound.clearAtTime(ClockTicks{7}, NotifyObservers::No, ClockLookupMode::Exact));
        CHECK(unbound.getTotalEntryCount() == 0);
    }

    SECTION("ClockTicksInterval range queries and createView use exact inclusive physical bounds") {
        auto const tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
                ClockTicks{100}, ClockTicks{200}, ClockTicks{5000}, ClockTicks{5100}});
        auto const src = std::make_shared<TestType>();
        src->setTimeFrame(tf);
        src->setImageSize(ImageSize{.width = 640, .height = 480});
        src->addAtTime(ClockTicks{100}, Traits::sample1(), NotifyObservers::No);
        src->addAtTime(ClockTicks{200}, Traits::sample2(), NotifyObservers::No);
        src->addAtTime(ClockTicks{5000}, Traits::sample3(), NotifyObservers::No);
        src->addAtTime(ClockTicks{5100}, Traits::sample1(), NotifyObservers::No);

        // [150, 5099] must include ONLY ticks 200 and 5000 (must NOT snap 5099 up to 5100)
        auto in_range = src->getElementsInRange(ClockTicksInterval{ClockTicks{150}, ClockTicks{5099}});
        std::size_t range_count = 0;
        for (auto const & elem: in_range) {
            (void) elem;
            ++range_count;
        }
        CHECK(range_count == 2);

        auto const view = TestType::createView(src, ClockTicks{150}, ClockTicks{5099});
        REQUIRE(view != nullptr);
        CHECK(view->isView());
        CHECK(view->getTotalEntryCount() == 2);
        CHECK(view->getImageSize() == ImageSize{.width = 640, .height = 480});
        CHECK(view->getTimeFrame() == tf);
        CHECK_FALSE(view->hasDataAtTime(ClockTicks{100}, ClockLookupMode::Exact));
        CHECK(view->hasDataAtTime(ClockTicks{200}, ClockLookupMode::Exact));
        CHECK(view->hasDataAtTime(ClockTicks{5000}, ClockLookupMode::Exact));
        CHECK_FALSE(view->hasDataAtTime(ClockTicks{5100}, ClockLookupMode::Exact));

        // Empty gaps between frames, before first, after last, and inverted intervals produce empty views
        auto const gap_view = TestType::createView(src, ClockTicksInterval{ClockTicks{250}, ClockTicks{4900}});
        REQUIRE(gap_view != nullptr);
        CHECK(gap_view->getTotalEntryCount() == 0);
        CHECK(gap_view->getImageSize() == ImageSize{.width = 640, .height = 480});

        auto const before_view = TestType::createView(src, ClockTicks{0}, ClockTicks{50});
        REQUIRE(before_view != nullptr);
        CHECK(before_view->getTotalEntryCount() == 0);

        auto const after_view = TestType::createView(src, ClockTicks{6000}, ClockTicks{7000});
        REQUIRE(after_view != nullptr);
        CHECK(after_view->getTotalEntryCount() == 0);

        auto const reversed_view = TestType::createView(src, ClockTicks{5000}, ClockTicks{100});
        REQUIRE(reversed_view != nullptr);
        CHECK(reversed_view->getTotalEntryCount() == 0);
    }

    SECTION("getClockTicksByEntityId resolves physical ticks for bound and unbound series") {
        EntityRegistry registry;
        auto const tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
                ClockTicks{100}, ClockTicks{250}, ClockTicks{900}});

        TestType data;
        data.setTimeFrame(tf);
        data.setIdentityContext("test_key", &registry);

        EntityId const id0 = data.addAtTime(ClockTicks{100}, Traits::sample1(), NotifyObservers::No);
        EntityId const id2 = data.addAtTime(ClockTicks{900}, Traits::sample2(), NotifyObservers::No);
        REQUIRE(id0.isValid());
        REQUIRE(id2.isValid());

        CHECK(data.getClockTicksByEntityId(id0) == ClockTicks{100});
        CHECK(data.getClockTicksByEntityId(id2) == ClockTicks{900});
        CHECK_FALSE(data.getClockTicksByEntityId(EntityId{0}).has_value());
        CHECK_FALSE(data.getClockTicksByEntityId(EntityId{999999}).has_value());

        // Unbound clock falls back 1:1
        data.setTimeFrame(nullptr);
        CHECK(data.getClockTicksByEntityId(id0) == ClockTicks{0});
        CHECK(data.getClockTicksByEntityId(id2) == ClockTicks{2});
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries - RaggedTimeSeriesBuilder zero-copy unbound construction",
                   "[ragged][data][builder]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;

    auto builder = TestType::builder();
    CHECK(builder.empty());
    CHECK(builder.size() == 0);

    builder.reserve(4);
    builder.append(TimeFrameIndex{0}, Traits::sample1());
    auto moved_sample = Traits::sample2();
    builder.append(TimeFrameIndex{0}, std::move(moved_sample));
    std::vector<typename Traits::ElementType> batch{Traits::sample3()};
    builder.appendBatch(TimeFrameIndex{2}, std::move(batch));

    CHECK_FALSE(builder.empty());
    CHECK(builder.size() == 3);

    auto const tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
            ClockTicks{10}, ClockTicks{20}, ClockTicks{30}});
    auto series = std::move(builder).build(tf);

    REQUIRE(series != nullptr);
    CHECK(series->isStorageContiguous());
    CHECK(series->getStorageCache().isValid());
    CHECK(series->version() == 1U);
    CHECK(series->getTimeFrame() == tf);
    CHECK(series->getTotalEntryCount() == 3);
    CHECK(series->getCountAtTime(ClockTicks{10}, ClockLookupMode::Exact) == 2);
    CHECK(series->getCountAtTime(ClockTicks{20}, ClockLookupMode::Exact) == 0);
    CHECK(series->getCountAtTime(ClockTicks{30}, ClockLookupMode::Exact) == 1);
}

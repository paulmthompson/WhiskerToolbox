
#include <catch2/catch_test_macros.hpp>

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <fstream>
#include <vector>

namespace {
// Helper to create a simple TimeFrame for testing
std::shared_ptr<TimeFrame> makeTestTimeFrame(int64_t num_frames) {
    std::vector<int> times;
    times.reserve(static_cast<size_t>(num_frames));
    for (int64_t i = 0; i < num_frames; ++i) {
        times.push_back(static_cast<int>(i));
    }
    return std::make_shared<TimeFrame>(times);
}

void assignTestTimeFrame(DigitalEventSeries & series, int64_t num_frames = 100) {
    series.setTimeFrame(makeTestTimeFrame(num_frames));
}
}// namespace

TEST_CASE("Digital Event Series - Constructor", "[DataManager]") {
    DigitalEventSeries des;
    REQUIRE(des.size() == 0);

    std::vector<TimeFrameIndex> events = {TimeFrameIndex(3), TimeFrameIndex(1), TimeFrameIndex(2)};
    DigitalEventSeries des2(events);
    assignTestTimeFrame(des2);

    // Verify that the constructor sorts the events
    REQUIRE(des2.size() == 3);
    std::vector<ClockTicks> collected;
    for (auto event: des2.view()) {
        collected.push_back(event.time());
    }
    REQUIRE(collected[0] == ClockTicks(1));
    REQUIRE(collected[1] == ClockTicks(2));
    REQUIRE(collected[2] == ClockTicks(3));
}

TEST_CASE("Digital Event Series - Add Event", "[DataManager]") {
    DigitalEventSeries des;

    // Add events in arbitrary order
    des.addEvent(ClockTicks{3});
    des.addEvent(ClockTicks{1});
    des.addEvent(ClockTicks{5});
    des.addEvent(ClockTicks{2});

    assignTestTimeFrame(des);

    // Verify that events are sorted after each addition
    REQUIRE(des.size() == 4);
    std::vector<ClockTicks> collected;
    for (auto event: des.view()) {
        collected.push_back(event.time());
    }
    REQUIRE(collected[0] == ClockTicks(1));
    REQUIRE(collected[1] == ClockTicks(2));
    REQUIRE(collected[2] == ClockTicks(3));
    REQUIRE(collected[3] == ClockTicks(5));
}

TEST_CASE("Digital Event Series - Remove Event", "[DataManager]") {
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(1), TimeFrameIndex(2), TimeFrameIndex(3), TimeFrameIndex(4), TimeFrameIndex(5)};
    DigitalEventSeries des(events);
    assignTestTimeFrame(des);

    // Remove an event that exists
    bool removed = des.removeEvent(ClockTicks{3});
    REQUIRE(removed);

    // Check that the event was removed
    REQUIRE(des.size() == 4);
    std::vector<ClockTicks> collected;
    for (auto event: des.view()) {
        collected.push_back(event.time());
    }
    REQUIRE(collected[0] == ClockTicks(1));
    REQUIRE(collected[1] == ClockTicks(2));
    REQUIRE(collected[2] == ClockTicks(4));
    REQUIRE(collected[3] == ClockTicks(5));

    // Try to remove an event that doesn't exist
    removed = des.removeEvent(ClockTicks{10});
    REQUIRE_FALSE(removed);
    REQUIRE(des.size() == 4);
}

TEST_CASE("Digital Event Series - Clear", "[DataManager]") {
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(1), TimeFrameIndex(2), TimeFrameIndex(3)};
    DigitalEventSeries des(events);

    REQUIRE(des.size() == 3);

    des.clear();
    REQUIRE(des.size() == 0);
}

TEST_CASE("Digital Event Series - Duplicate Events", "[DataManager]") {
    DigitalEventSeries des;

    // Add duplicate events
    des.addEvent(ClockTicks{2});
    des.addEvent(ClockTicks{1});
    des.addEvent(ClockTicks{2});
    des.addEvent(ClockTicks{3});
    des.addEvent(ClockTicks{1});

    assignTestTimeFrame(des);

    // Verify that duplicates are not added and sorted
    REQUIRE(des.size() == 3);
    std::vector<ClockTicks> collected;
    for (auto event: des.view()) {
        collected.push_back(event.time());
    }
    REQUIRE(collected[0] == ClockTicks(1));
    REQUIRE(collected[1] == ClockTicks(2));
    REQUIRE(collected[2] == ClockTicks(3));
}

TEST_CASE("Digital Event Series - Empty Series", "[DataManager]") {
    DigitalEventSeries des;
    assignTestTimeFrame(des);

    // Test with empty series
    REQUIRE(des.size() == 0);
    REQUIRE(std::ranges::empty(des.view()));

    // Removing from empty series should return false
    bool removed = des.removeEvent(ClockTicks{1});
    REQUIRE_FALSE(removed);

    // Add and then remove to get back to empty
    des.addEvent(ClockTicks{5});
    REQUIRE(des.size() == 1);

    des.removeEvent(ClockTicks{5});
    REQUIRE(des.size() == 0);
}

TEST_CASE("DigitalEventSeries - Range-based access (C++20)", "[DataManager]") {
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(1), TimeFrameIndex(2), TimeFrameIndex(3), TimeFrameIndex(5), TimeFrameIndex(7), TimeFrameIndex(10)};
    DigitalEventSeries des(events);
    auto tf = makeTestTimeFrame(100);
    des.setTimeFrame(tf);

    SECTION("viewTimesInRange returns correct view") {
        // Get events between 2 and 8 inclusive
        auto range = des.viewTimesInRange(ClockTicks{2}, ClockTicks{8});

        // Count elements in the range
        size_t count = 0;
        std::vector<ClockTicks> collected;
        for (ClockTicks event: range) {
            collected.push_back(event);
            count++;
        }

        REQUIRE(count == 4);
        REQUIRE(collected[0] == ClockTicks(2));
        REQUIRE(collected[1] == ClockTicks(3));
        REQUIRE(collected[2] == ClockTicks(5));
        REQUIRE(collected[3] == ClockTicks(7));
    }

    SECTION("viewInRange returns ClockTickWithId objects") {
        // Get events between 3 and 9 inclusive
        auto range = des.viewInRange(ClockTicks{3}, ClockTicks{9});

        std::vector<ClockTicks> collected;
        for (auto event: range) {
            collected.push_back(event.time());
        }

        REQUIRE(collected.size() == 3);
        REQUIRE(collected[0] == ClockTicks(3));
        REQUIRE(collected[1] == ClockTicks(5));
        REQUIRE(collected[2] == ClockTicks(7));
    }
}

TEST_CASE("DigitalEventSeries - Range edge cases", "[DataManager]") {
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(1), TimeFrameIndex(2), TimeFrameIndex(3), TimeFrameIndex(4), TimeFrameIndex(5)};
    DigitalEventSeries des(events);
    auto tf = makeTestTimeFrame(100);
    des.setTimeFrame(tf);

    SECTION("Exact boundary matches") {
        auto range = des.viewTimesInRange(ClockTicks{2}, ClockTicks{4});
        std::vector<ClockTicks> collected;
        for (auto t: range) { collected.push_back(t); }
        REQUIRE(collected.size() == 3);
        REQUIRE(collected[0] == ClockTicks(2));
        REQUIRE(collected[1] == ClockTicks(3));
        REQUIRE(collected[2] == ClockTicks(4));
    }

    SECTION("Range includes all events") {
        auto range = des.viewTimesInRange(ClockTicks{0}, ClockTicks{10});
        REQUIRE(std::ranges::distance(range) == 5);
    }

    SECTION("Range outside all events (before)") {
        auto range = des.viewTimesInRange(ClockTicks{-5}, ClockTicks{0});
        REQUIRE(std::ranges::empty(range));
    }

    SECTION("Range outside all events (after)") {
        auto range = des.viewTimesInRange(ClockTicks{6}, ClockTicks{10});
        REQUIRE(std::ranges::empty(range));
    }

    SECTION("Single point range") {
        auto range = des.viewTimesInRange(ClockTicks{3}, ClockTicks{3});
        std::vector<ClockTicks> collected;
        for (auto t: range) { collected.push_back(t); }
        REQUIRE(collected.size() == 1);
        REQUIRE(collected[0] == ClockTicks(3));
    }
}

TEST_CASE("DigitalEventSeries - Range with empty series", "[DataManager]") {
    DigitalEventSeries des;
    auto tf = makeTestTimeFrame(100);
    des.setTimeFrame(tf);

    auto range = des.viewTimesInRange(ClockTicks{1}, ClockTicks{10});
    REQUIRE(std::ranges::empty(range));

    auto range_with_ids = des.viewInRange(ClockTicks{1}, ClockTicks{10});
    REQUIRE(std::ranges::empty(range_with_ids));
}

TEST_CASE("DigitalEventSeries - Range with duplicate events", "[DataManager]") {
    // Duplicates in the input vector must be removed by the constructor
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(1), TimeFrameIndex(2), TimeFrameIndex(2), TimeFrameIndex(3), TimeFrameIndex(3), TimeFrameIndex(3)};
    DigitalEventSeries des(events);
    auto tf = makeTestTimeFrame(100);
    des.setTimeFrame(tf);

    // size() must reflect the deduplicated count, not the input count
    REQUIRE(des.size() == 3);

    auto range = des.viewTimesInRange(ClockTicks{2}, ClockTicks{3});
    std::vector<ClockTicks> collected;
    for (auto t: range) { collected.push_back(t); }
    REQUIRE(collected.size() == 2);
    REQUIRE(collected[0] == ClockTicks(2));
    REQUIRE(collected[1] == ClockTicks(3));
}

TEST_CASE("DigitalEventSeries - Constructor deduplication", "[DataManager]") {
    SECTION("All duplicates are removed, correct size reported") {
        std::vector<TimeFrameIndex> events = {
                TimeFrameIndex(5), TimeFrameIndex(5), TimeFrameIndex(5)};
        DigitalEventSeries des(events);
        assignTestTimeFrame(des);
        REQUIRE(des.size() == 1);
        auto collected = std::vector<ClockTicks>();
        for (auto e: des.view()) { collected.push_back(e.time()); }
        REQUIRE(collected[0] == ClockTicks(5));
    }

    SECTION("Unsorted input with duplicates is sorted and deduplicated") {
        std::vector<TimeFrameIndex> events = {
                TimeFrameIndex(10), TimeFrameIndex(1), TimeFrameIndex(5),
                TimeFrameIndex(1), TimeFrameIndex(10), TimeFrameIndex(5)};
        DigitalEventSeries des(events);
        assignTestTimeFrame(des);
        REQUIRE(des.size() == 3);
        std::vector<ClockTicks> collected;
        for (auto e: des.view()) { collected.push_back(e.time()); }
        REQUIRE(collected[0] == ClockTicks(1));
        REQUIRE(collected[1] == ClockTicks(5));
        REQUIRE(collected[2] == ClockTicks(10));
    }

    SECTION("No duplicates in input is unchanged") {
        std::vector<TimeFrameIndex> events = {TimeFrameIndex(2), TimeFrameIndex(4), TimeFrameIndex(6)};
        DigitalEventSeries des(events);
        REQUIRE(des.size() == 3);
    }

    SECTION("Empty input produces empty series") {
        std::vector<TimeFrameIndex> events;
        DigitalEventSeries des(events);
        REQUIRE(des.size() == 0);
    }
}

TEST_CASE("DigitalEventSeries - Range interaction with add/remove", "[DataManager]") {
    DigitalEventSeries des;
    auto tf = makeTestTimeFrame(100);
    des.setTimeFrame(tf);

    // Add events
    des.addEvent(ClockTicks{1});
    des.addEvent(ClockTicks{3});
    des.addEvent(ClockTicks{5});

    // Helper to collect range
    auto collectRange = [&](TimeFrameIndex start, TimeFrameIndex stop) {
        std::vector<ClockTicks> result;
        for (auto t: des.viewTimesInRange(tf->getTimeAtIndex(start), tf->getTimeAtIndex(stop))) {
            result.push_back(t);
        }
        return result;
    };

    // Initial check
    auto collected = collectRange(TimeFrameIndex(2), TimeFrameIndex(6));
    REQUIRE(collected.size() == 2);
    REQUIRE(collected[0] == ClockTicks(3));
    REQUIRE(collected[1] == ClockTicks(5));

    // Add another event in range
    des.addEvent(ClockTicks{4});
    collected = collectRange(TimeFrameIndex(2), TimeFrameIndex(6));
    REQUIRE(collected.size() == 3);
    REQUIRE(collected[0] == ClockTicks(3));
    REQUIRE(collected[1] == ClockTicks(4));
    REQUIRE(collected[2] == ClockTicks(5));

    // Remove an event
    des.removeEvent(ClockTicks{3});
    collected = collectRange(TimeFrameIndex(2), TimeFrameIndex(6));
    REQUIRE(collected.size() == 2);
    REQUIRE(collected[0] == ClockTicks(4));
    REQUIRE(collected[1] == ClockTicks(5));
}

// =============================================================================
// Test view() method - primary iteration interface
// =============================================================================

TEST_CASE("DigitalEventSeries - view() method", "[DataManager][view]") {
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(1), TimeFrameIndex(3), TimeFrameIndex(5)};
    DigitalEventSeries des(events);
    assignTestTimeFrame(des);

    SECTION("Basic iteration with EventWithId accessors") {
        std::vector<ClockTicks> collected_times;
        std::vector<ClockTicks> collected_values;
        std::vector<EntityId> collected_ids;

        for (auto event: des.view()) {
            collected_times.push_back(event.time());
            collected_values.push_back(event.value());
            collected_ids.push_back(event.id());
        }

        REQUIRE(collected_times.size() == 3);
        REQUIRE(collected_times[0] == ClockTicks(1));
        REQUIRE(collected_times[1] == ClockTicks(3));
        REQUIRE(collected_times[2] == ClockTicks(5));

        // For events, value() returns the same as time()
        REQUIRE(collected_times[0] == collected_values[0]);
        REQUIRE(collected_times[1] == collected_values[1]);
        REQUIRE(collected_times[2] == collected_values[2]);
    }

    SECTION("Empty series") {
        DigitalEventSeries empty_des;
        assignTestTimeFrame(empty_des);

        size_t count = 0;
        for ([[maybe_unused]] auto event: empty_des.view()) {
            count++;
        }
        REQUIRE(count == 0);
    }

    SECTION("Direct member access via event_time and entity_id") {
        auto v = des.view();
        auto it = std::ranges::begin(v);
        auto first_event = *it;

        // Test direct member access
        REQUIRE(first_event.event_time == ClockTicks(1));
        REQUIRE(first_event.time() == ClockTicks(1));
    }

    SECTION("Works with range algorithms") {
        // Count elements in range
        auto count = std::ranges::distance(des.view());
        REQUIRE(count == 3);
    }
}

TEST_CASE("DigitalEventSeries - view() concept-compliant iteration", "[DataManager][view]") {
    std::vector<TimeFrameIndex> events = {TimeFrameIndex(10), TimeFrameIndex(20), TimeFrameIndex(30)};
    DigitalEventSeries des(events);
    assignTestTimeFrame(des);

    SECTION("EventWithId satisfies concept requirements") {
        std::vector<ClockTicks> collected_times;
        std::vector<EntityId> collected_ids;
        std::vector<ClockTicks> collected_values;

        for (auto event: des.view()) {
            collected_times.push_back(event.time());
            collected_ids.push_back(event.id());
            collected_values.push_back(event.value());
        }

        REQUIRE(collected_times.size() == 3);
        REQUIRE(collected_times[0] == ClockTicks(10));
        REQUIRE(collected_times[1] == ClockTicks(20));
        REQUIRE(collected_times[2] == ClockTicks(30));

        // For events, value() returns the same as time()
        REQUIRE(collected_times[0] == collected_values[0]);
        REQUIRE(collected_times[1] == collected_values[1]);
        REQUIRE(collected_times[2] == collected_values[2]);
    }
}

TEST_CASE("DigitalEventSeries - deleteByEntityIdsWithReceipt produces exact survivor bitmask and zero-alloc no-op",
          "[DataManager][events][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");
    DigitalEventSeries des({TimeFrameIndex(10), TimeFrameIndex(20), TimeFrameIndex(30), TimeFrameIndex(40)});
    static_cast<void>(des.bindAndRebuildEntityIds("events", registry, clock_id));

    EntityId const id0 = des.getStoredEntityId(0U);
    EntityId const id1 = des.getStoredEntityId(1U);
    EntityId const id2 = des.getStoredEntityId(2U);
    EntityId const id3 = des.getStoredEntityId(3U);

    // No-op returns empty receipt with zero heap capacity and leaves version unchanged
    std::uint32_t const v_before = des.version();
    auto const noop = des.deleteByEntityIdsWithReceipt({EntityId{999999U}}, NotifyObservers::No);
    CHECK_FALSE(static_cast<bool>(noop));
    CHECK(noop.removed_count == 0U);
    CHECK(noop.survivors.allocatedBytes() == 0U);
    CHECK(des.version() == v_before);

    // Delete positions 1 and 3 -> survivors map dst 0 -> src 0 (id0) and dst 1 -> src 2 (id2)
    auto const receipt = des.deleteByEntityIdsWithReceipt({id1, id3}, NotifyObservers::No);
    REQUIRE(static_cast<bool>(receipt));
    CHECK(receipt.removed_count == 2U);
    CHECK(receipt.survivors.sourceCount() == 4U);
    CHECK(receipt.survivors.survivorCount() == 2U);
    CHECK(receipt.survivors.mapDstToSrc(0U) == 0U);
    CHECK(receipt.survivors.mapDstToSrc(1U) == 2U);
    CHECK(des.size() == 2U);
    CHECK(des.getStoredEntityId(0U) == id0);
    CHECK(des.getStoredEntityId(1U) == id2);
    CHECK_FALSE(registry->isAlive(id1));
    CHECK_FALSE(registry->isAlive(id3));
}

TEST_CASE("DigitalEventSeries - moveByEntityIdsWithReceipt tracks survivors, moved slots, retained runs, and collision skips",
          "[DataManager][events][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");

    DigitalEventSeries src({TimeFrameIndex(10), TimeFrameIndex(20), TimeFrameIndex(30), TimeFrameIndex(40)});
    DigitalEventSeries dst({TimeFrameIndex(15), TimeFrameIndex(30)});// 30 collides with src[2]!
    static_cast<void>(src.bindAndRebuildEntityIds("src_events", registry, clock_id));
    static_cast<void>(dst.bindAndRebuildEntityIds("dst_events", registry, clock_id));

    EntityId const s0 = src.getStoredEntityId(0U);
    EntityId const s1 = src.getStoredEntityId(1U);
    EntityId const s2 = src.getStoredEntityId(2U);
    EntityId const s3 = src.getStoredEntityId(3U);

    // Request moving s0 (t=10), s2 (t=30, collides -> skipped!), and s3 (t=40)
    std::unordered_set<EntityId> actually_moved;
    auto const tr = src.moveByEntityIdsWithReceipt(
            dst, {s0, s2, s3}, NotifyObservers::No, &actually_moved);
    REQUIRE(static_cast<bool>(tr));
    CHECK(tr.moved_count == 2U);
    CHECK(actually_moved == std::unordered_set<EntityId>{s0, s3});

    // Source after: [20 (s1 <- src 1), 30 (s2 <- src 2)]
    CHECK(tr.src_survivors.sourceCount() == 4U);
    CHECK(tr.src_survivors.survivorCount() == 2U);
    CHECK(tr.src_survivors.mapDstToSrc(0U) == 1U);
    CHECK(tr.src_survivors.mapDstToSrc(1U) == 2U);

    // Destination after: [10 (dst 0 <- src 0), 15 (dst 1 <- dst_before 0), 30 (dst 2 <- dst_before 1), 40 (dst 3 <- src 3)]
    std::vector<std::size_t> scratch;
    tr.dst_from_src.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    tr.dst_from_src.mapDstToSrc(3U, scratch);
    CHECK(scratch == std::vector<std::size_t>{3U});
    tr.dst_retained.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    tr.dst_retained.mapDstToSrc(2U, scratch);
    CHECK(scratch == std::vector<std::size_t>{1U});
}

TEST_CASE("DigitalEventSeries - copyByEntityIdsWithReceipt reads View sources directly without materializing",
          "[DataManager][events][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");

    auto backing = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex(5), TimeFrameIndex(15), TimeFrameIndex(25), TimeFrameIndex(35)});
    static_cast<void>(backing->bindAndRebuildEntityIds("backing_events", registry, clock_id));
    auto view_src = DigitalEventSeries::createView(backing, ClockTicks{10}, ClockTicks{30});
    REQUIRE(view_src->isView());
    REQUIRE(view_src->size() == 2U);// [15 (idx 0), 25 (idx 1)]

    DigitalEventSeries dst({TimeFrameIndex(20)});
    static_cast<void>(dst.bindAndRebuildEntityIds("dst_events", registry, clock_id));

    std::unordered_set<EntityId> minted;
    auto const cr = view_src->copyByEntityIdsWithReceipt(
            dst,
            {view_src->getStoredEntityId(0U), view_src->getStoredEntityId(1U)},
            NotifyObservers::No,
            &minted);
    REQUIRE(static_cast<bool>(cr));
    CHECK(cr.copied_count == 2U);
    CHECK(minted.size() == 2U);
    REQUIRE(dst.size() == 3U);// [15 (copied view 0), 20 (retained dst 0), 25 (copied view 1)]

    std::vector<std::size_t> scratch;
    cr.dst_from_src.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    cr.dst_retained_or_absorbed.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    cr.dst_from_src.mapDstToSrc(2U, scratch);
    CHECK(scratch == std::vector<std::size_t>{1U});
}

TEST_CASE("DigitalEventSeries - cross-clock moveByEntityIdsWithReceipt and copyByEntityIdsWithReceipt convert via bound TimeFrames",
          "[DataManager][events][lineage][ClockTicks]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const fast_clk = registry->registerTimeFrame("fast");
    EntityId const slow_clk = registry->registerTimeFrame("slow");

    // fast: frames 0..60 at ticks 0, 1, ..., 60
    auto const fast_tf = makeTestTimeFrame(61);

    // slow: frames 0..6 at ticks 0, 10, 20, 30, 40, 50, 60
    auto const slow_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60});

    DigitalEventSeries src({TimeFrameIndex(21), TimeFrameIndex(22), TimeFrameIndex(51)});
    src.setTimeFrame(fast_tf);
    static_cast<void>(src.bindAndRebuildEntityIds("fast_events", registry, fast_clk));

    DigitalEventSeries dst;
    dst.setTimeFrame(slow_tf);
    static_cast<void>(dst.bindAndRebuildEntityIds("slow_events", registry, slow_clk));

    EntityId const id_21 = src.getStoredEntityId(0U);
    EntityId const id_22 = src.getStoredEntityId(1U);
    EntityId const id_51 = src.getStoredEntityId(2U);

    // Cross-clock copy derives clocks from bound _time_frame pointers:
    // 21 & 22 both snap to slow frame 2 (collision skips 22); 51 snaps to slow frame 5.
    std::unordered_set<EntityId> minted;
    auto const cr = src.copyByEntityIdsWithReceipt(dst, {id_21, id_22, id_51}, NotifyObservers::No, &minted);
    REQUIRE(cr.copied_count == 2U);
    CHECK(minted.size() == 2U);
    REQUIRE(dst.size() == 2U);
    CHECK(dst.getStoredEvent(0U) == TimeFrameIndex(2));
    CHECK(dst.getStoredEvent(1U) == TimeFrameIndex(5));

    // Cross-clock move into a fresh slow target records exact original source frames for lossless undo
    DigitalEventSeries dst_move;
    dst_move.setTimeFrame(slow_tf);
    static_cast<void>(dst_move.bindAndRebuildEntityIds("slow_events_move", registry, slow_clk));

    std::unordered_set<EntityId> moved_ids;
    std::unordered_map<EntityId, TimeFrameIndex> orig_src_times;
    auto const tr = src.moveByEntityIdsWithReceipt(
            dst_move, {id_21, id_22, id_51}, NotifyObservers::No, &moved_ids, &orig_src_times);
    REQUIRE(tr.moved_count == 2U);
    CHECK(moved_ids == std::unordered_set<EntityId>{id_21, id_51});
    CHECK(orig_src_times.size() == 2U);
    CHECK(orig_src_times.at(id_21) == TimeFrameIndex(21));
    CHECK(orig_src_times.at(id_51) == TimeFrameIndex(51));
    // Colliding id_22 remains intact in src
    REQUIRE(src.size() == 1U);
    CHECK(src.getStoredEntityId(0U) == id_22);
    REQUIRE(dst_move.size() == 2U);
    CHECK(dst_move.getStoredEvent(0U) == TimeFrameIndex(2));
    CHECK(dst_move.getStoredEvent(1U) == TimeFrameIndex(5));

    // id_21 (21 -> 20 ticks) and id_51 (51 -> 50 ticks) shifted physical ClockTicks -> edit_version bumped;
    // unmoved id_22 remains at version 1 in src.
    std::array<EntityId, 3> const ev_ids{id_21, id_22, id_51};
    std::array<std::uint32_t, 3> ev_versions{};
    registry->resolveBatchEditVersions(ev_ids, ev_versions);
    CHECK(ev_versions == std::array<std::uint32_t, 3>{2U, 1U, 2U});
}

TEST_CASE("DigitalEventSeries - owningEventsSpan and owningEntityIdsSpan expose zero-copy owning buffers only",
          "[DataManager][events][lineage]") {
    auto registry = std::make_shared<EntityRegistry>();
    EntityId const clock_id = registry->registerTimeFrame("time");

    auto owning = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex(10), TimeFrameIndex(25), TimeFrameIndex(40)});
    assignTestTimeFrame(*owning);
    static_cast<void>(owning->bindAndRebuildEntityIds("owning_events", registry, clock_id));

    auto const events_span = owning->owningEventsSpan();
    auto const ids_span = owning->owningEntityIdsSpan();
    REQUIRE(events_span.size() == 3U);
    REQUIRE(ids_span.size() == 3U);
    for (std::size_t i = 0U; i < 3U; ++i) {
        CHECK(events_span[i] == owning->getStoredEvent(i));
        CHECK(ids_span[i] == owning->getStoredEntityId(i));
    }

    auto view_series = DigitalEventSeries::createView(owning, ClockTicks{0}, ClockTicks{30});
    REQUIRE(view_series->isView());
    CHECK(view_series->owningEventsSpan().empty());
    CHECK(view_series->owningEntityIdsSpan().empty());

    std::vector<EventWithId> const lazy_backing{
            EventWithId(TimeFrameIndex(12), EntityId{101U}),
            EventWithId(TimeFrameIndex(24), EntityId{102U})};
    auto lazy_series = DigitalEventSeries::createFromView(
            std::views::all(lazy_backing), lazy_backing.size(), owning->getTimeFrame());
    REQUIRE(lazy_series->isLazy());
    CHECK(lazy_series->owningEventsSpan().empty());
    CHECK(lazy_series->owningEntityIdsSpan().empty());

    auto relative_series = DigitalEventSeries::createFromRelativeClockTicks(
            {ClockTicks{-5}, ClockTicks{0}, ClockTicks{15}});
    REQUIRE(relative_series->storesRelativeTimes());
    CHECK(relative_series->owningEventsSpan().empty());
    CHECK(relative_series->owningEntityIdsSpan().empty());
}

TEST_CASE("DigitalEventSeries - Constructor with aligned EntityIds sorts and deduplicates",
          "[DataManager][events]") {
    std::vector<TimeFrameIndex> const events{
            TimeFrameIndex{30}, TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{10}};
    std::vector<EntityId> const ids{
            EntityId{300}, EntityId{100}, EntityId{200}, EntityId{999}};

    DigitalEventSeries series(events, ids);
    REQUIRE(series.size() == 3U);
    CHECK(series.getStoredEvent(0U) == TimeFrameIndex{10});
    CHECK(series.getStoredEntityId(0U) == EntityId{100});
    CHECK(series.getStoredEvent(1U) == TimeFrameIndex{20});
    CHECK(series.getStoredEntityId(1U) == EntityId{200});
    CHECK(series.getStoredEvent(2U) == TimeFrameIndex{30});
    CHECK(series.getStoredEntityId(2U) == EntityId{300});
    CHECK(series.findTimeByEntityId(EntityId{200}) == TimeFrameIndex{20});
    CHECK_FALSE(series.findTimeByEntityId(EntityId{999}).has_value());

    REQUIRE_THROWS_AS(
            DigitalEventSeries(std::vector<TimeFrameIndex>{TimeFrameIndex{1}},
                               std::vector<EntityId>{EntityId{1}, EntityId{2}}),
            std::invalid_argument);
}

TEST_CASE("DigitalEventSeries - ClockTicks addEvent and removeEvent honor Nearest, Exact, unbound, and empty clocks",
          "[DataManager][events][ClockTicks]") {
    SECTION("Non-identity bound clock with Nearest vs Exact") {
        // Frames 0..4 at physical ticks {0, 10, 20, 30, 40}
        auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40});
        DigitalEventSeries series;
        series.setTimeFrame(tf);

        // Exact hit succeeds; Exact miss is a no-op
        series.addEvent(ClockTicks{20}, ClockLookupMode::Exact);
        series.addEvent(ClockTicks{24}, ClockLookupMode::Exact);
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredEvent(0U) == TimeFrameIndex{2});

        // Nearest (default) snaps tick 33 -> frame 3 (tick 30) and tick 999 -> frame 4 (tick 40)
        series.addEvent(ClockTicks{33});
        series.addEvent(ClockTicks{999});
        REQUIRE(series.size() == 3U);
        CHECK(series.getStoredEvent(1U) == TimeFrameIndex{3});
        CHECK(series.getStoredEvent(2U) == TimeFrameIndex{4});

        // removeEvent with Exact miss returns false without modifying storage
        CHECK_FALSE(series.removeEvent(ClockTicks{33}, ClockLookupMode::Exact));
        CHECK(series.size() == 3U);

        // removeEvent with Nearest snaps tick 33 -> frame 3 and removes it
        CHECK(series.removeEvent(ClockTicks{33}));
        CHECK(series.size() == 2U);

        // removeEvent with Exact hit removes frame 2
        CHECK(series.removeEvent(ClockTicks{20}, ClockLookupMode::Exact));
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredEvent(0U) == TimeFrameIndex{4});
    }

    SECTION("Unbound series falls back 1:1 to TimeFrameIndex") {
        DigitalEventSeries series;
        series.addEvent(ClockTicks{5});
        series.addEvent(ClockTicks{12}, ClockLookupMode::Exact);
        REQUIRE(series.size() == 2U);
        CHECK(series.getStoredEvent(0U) == TimeFrameIndex{5});
        CHECK(series.getStoredEvent(1U) == TimeFrameIndex{12});

        CHECK(series.removeEvent(ClockTicks{5}, ClockLookupMode::Exact));
        REQUIRE(series.size() == 1U);
        CHECK(series.getStoredEvent(0U) == TimeFrameIndex{12});
    }

    SECTION("Empty bound clock is a safe no-op") {
        auto const empty_tf = std::make_shared<TimeFrame>();
        DigitalEventSeries series;
        series.setTimeFrame(empty_tf);

        series.addEvent(ClockTicks{0});
        series.addEvent(ClockTicks{10}, ClockLookupMode::Exact);
        CHECK(series.size() == 0U);
        CHECK_FALSE(series.removeEvent(ClockTicks{0}));
    }
}

TEST_CASE("DigitalEventSeries - ClockTicks viewInRange, viewTimesInRange, and createView",
          "[DataManager][events][ClockTicks]") {
    // Frames 0..5 at physical ticks {10, 20, 30, 40, 50, 60}
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{10, 20, 30, 40, 50, 60});
    auto const series = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{4}, TimeFrameIndex{5}},
            std::vector<EntityId>{EntityId{11}, EntityId{22}, EntityId{33}, EntityId{44}});
    series->setTimeFrame(tf);

    SECTION("Inclusive physical ClockTicks range query and view") {
        // Physical [15, 50] spans frames 1..4 -> stored events at frame 2 (tick 30) and frame 4 (tick 50)
        std::vector<ClockTicks> got_times;
        std::vector<EntityId> got_ids;
        for (auto const ev: series->viewInRange(ClockTicks{15}, ClockTicks{50})) {
            got_times.push_back(ev.time());
            got_ids.push_back(ev.id());
        }
        CHECK(got_times == std::vector<ClockTicks>{ClockTicks{30}, ClockTicks{50}});
        CHECK(got_ids == std::vector<EntityId>{EntityId{22}, EntityId{33}});

        std::vector<ClockTicks> times_only;
        for (auto const t: series->viewTimesInRange(ClockTicksInterval{ClockTicks{15}, ClockTicks{50}})) {
            times_only.push_back(t);
        }
        CHECK(times_only == std::vector<ClockTicks>{ClockTicks{30}, ClockTicks{50}});

        auto const view = DigitalEventSeries::createView(
                series, ClockTicksInterval{ClockTicks{15}, ClockTicks{50}});
        REQUIRE(view != nullptr);
        REQUIRE(view->isView());
        REQUIRE(view->size() == 2U);
        CHECK(view->getStoredEvent(0U) == TimeFrameIndex{2});
        CHECK(view->getStoredEvent(1U) == TimeFrameIndex{4});
    }

    SECTION("Sub-frame gap, out-of-range, inverted, and empty-clock ranges return empty") {
        // Gap strictly between frame 1 (tick 20) and frame 2 (tick 30)
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{21}, ClockTicks{29})));
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{0}, ClockTicks{9})));
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{61}, ClockTicks{100})));
        CHECK(std::ranges::empty(series->viewInRange(ClockTicks{50}, ClockTicks{10})));

        auto const empty_view = DigitalEventSeries::createView(series, ClockTicks{21}, ClockTicks{29});
        REQUIRE(empty_view != nullptr);
        CHECK(empty_view->isView());
        CHECK(empty_view->size() == 0U);
        CHECK(DigitalEventSeries::createView(
                      std::shared_ptr<DigitalEventSeries const>{}, ClockTicks{0}, ClockTicks{10}) ==
              nullptr);

        auto const empty_clock_series = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}});
        empty_clock_series->setTimeFrame(std::make_shared<TimeFrame>());
        CHECK(std::ranges::empty(empty_clock_series->viewInRange(ClockTicks{0}, ClockTicks{100})));
        auto const empty_clock_view = DigitalEventSeries::createView(
                empty_clock_series, ClockTicks{0}, ClockTicks{100});
        REQUIRE(empty_clock_view != nullptr);
        CHECK(empty_clock_view->size() == 0U);
    }

    SECTION("Relative-time series supports ClockTicks viewInRange, viewTimesInRange, and createView") {
        auto const rel = DigitalEventSeries::createFromRelativeClockTicks(
                {ClockTicks{-20}, ClockTicks{-5}, ClockTicks{0}, ClockTicks{15}, ClockTicks{40}},
                {EntityId{1}, EntityId{2}, EntityId{3}, EntityId{4}, EntityId{5}});

        std::vector<ClockTicks> rel_times;
        for (auto const t: rel->viewTimesInRange(ClockTicks{-5}, ClockTicks{15})) {
            rel_times.push_back(t);
        }
        CHECK(rel_times == std::vector<ClockTicks>{ClockTicks{-5}, ClockTicks{0}, ClockTicks{15}});

        auto const rel_view = DigitalEventSeries::createView(rel, ClockTicks{-5}, ClockTicks{15});
        REQUIRE(rel_view != nullptr);
        REQUIRE(rel_view->storesRelativeTimes());
        REQUIRE(rel_view->size() == 3U);
        CHECK(rel_view->getStoredRelativeEvent(0U) == ClockTicks{-5});
        CHECK(rel_view->getStoredEntityId(2U) == EntityId{4});
    }
}

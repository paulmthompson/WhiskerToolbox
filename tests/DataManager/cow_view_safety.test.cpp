/**
 * @file cow_view_safety.test.cpp
 * @brief Standalone TDD test suite for Copy-on-Write (CoW) mutation-safe views
 *        across DigitalEventSeries, DigitalIntervalSeries, AnalogTimeSeries,
 *        TensorData, and GatherResult.
 *
 * Organized by roadmap phase tags:
 * - [cow][phase1]: DigitalEventSeries CoW snapshot safety
 * - [cow][phase2]: DigitalIntervalSeries CoW snapshot safety
 * - [cow][phase3a]: AnalogTimeSeries & MemoryMappedAnalogDataStorage views
 * - [cow][phase3b]: TensorData & TensorColumnAnalogStorage view safety
 * - [cow][phase5]: GatherResult snapshot freezing & alignment EntityIds
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "AnalogTimeSeries/storage/MmapAnalogConfig.hpp"
#include "AnalogTimeSeries/storage/TensorColumnAnalogStorage.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/storage/DigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/DigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/ViewDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/ViewDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "GatherResult/GatherResult.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/DenseTensorStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <latch>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

std::shared_ptr<TimeFrame> makeIdentityTimeFrame(int count) {
    std::vector<int> times(static_cast<std::size_t>(count));
    std::ranges::iota(times, 0);
    return std::make_shared<TimeFrame>(std::move(times));
}

}// namespace

// =============================================================================
// Phase 0: Monotonic version() Counter & Cache Coherence
// =============================================================================

TEST_CASE("CoW Phase 0: DigitalEventSeries version() starts at 1, increments on real mutations, and ignores no-ops",
          "[cow][phase0][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    CHECK(tf->version() == 1U);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("ver_events", &registry);
    CHECK(source->version() == 1U);

    // No-op clear on empty series
    source->clear();
    CHECK(source->version() == 1U);

    // Real addEvent increments
    source->addEvent(TimeFrameIndex{1000});
    CHECK(source->version() == 2U);
    source->addEvent(TimeFrameIndex{2000});
    CHECK(source->version() == 3U);

    // Duplicate addEvent is a no-op
    source->addEvent(TimeFrameIndex{1000});
    CHECK(source->version() == 3U);

    // Missing removeEvent is a no-op
    CHECK_FALSE(source->removeEvent(TimeFrameIndex{9999}));
    CHECK(source->version() == 3U);

    // Real removeEvent increments
    CHECK(source->removeEvent(TimeFrameIndex{1000}));
    CHECK(source->version() == 4U);

    // No-op deleteByEntityIds / moveByEntityIds
    auto target = std::make_shared<DigitalEventSeries>();
    target->setTimeFrame(tf);
    target->setIdentityContext("ver_events_target", &registry);
    CHECK(source->deleteByEntityIdsWithReceipt({EntityId{99999}}, NotifyObservers::No).removed_count == 0);
    CHECK(source->version() == 4U);
    CHECK(source->moveByEntityIdsWithReceipt(*target, {EntityId{99999}}, NotifyObservers::No).moved_count == 0);
    CHECK(source->version() == 4U);
    CHECK(target->version() == 1U);

    // copyByEntityIdsWithReceipt increments only target
    EntityId const id_2000 = source->getStoredEntityId(0);
    CHECK(source->copyByEntityIdsWithReceipt(*target, {id_2000}, NotifyObservers::No).copied_count == 1);
    CHECK(source->version() == 4U);
    CHECK(target->version() == 2U);

    // moveByEntityIdsWithReceipt increments both source and target
    auto target2 = std::make_shared<DigitalEventSeries>();
    target2->setTimeFrame(tf);
    target2->setIdentityContext("ver_events_target2", &registry);
    CHECK(source->moveByEntityIdsWithReceipt(*target2, {id_2000}, NotifyObservers::No).moved_count == 1);
    CHECK(source->version() == 5U);
    CHECK(target2->version() == 2U);

    // rebuildAllEntityIds increments iff non-empty
    source->rebuildAllEntityIds();// empty -> no-op
    CHECK(source->version() == 5U);
    target2->rebuildAllEntityIds();// 1 event -> increments
    CHECK(target2->version() == 3U);

    // clear() on non-empty increments; second clear() is a no-op
    target2->clear();
    CHECK(target2->version() == 4U);
    target2->clear();
    CHECK(target2->version() == 4U);
}

TEST_CASE("CoW Phase 0: DigitalIntervalSeries version() starts at 1, increments on real mutations, and ignores no-ops",
          "[cow][phase0][DigitalIntervalSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("ver_intervals", &registry);
    CHECK(source->version() == 1U);

    source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{500}});
    CHECK(source->version() == 2U);

    // Contained interval in Disjoint layout is a no-op
    source->addEvent(TimeFrameInterval{TimeFrameIndex{200}, TimeFrameIndex{300}});
    CHECK(source->version() == 2U);

    // Missing removeInterval / removeIntervals are no-ops
    CHECK_FALSE(source->removeInterval(TimeFrameInterval{TimeFrameIndex{900}, TimeFrameIndex{950}}));
    CHECK(source->version() == 2U);
    CHECK(source->removeIntervals({TimeFrameInterval{TimeFrameIndex{900}, TimeFrameIndex{950}}}) == 0);
    CHECK(source->version() == 2U);

    // setEventAtTime(t, false) outside existing intervals is a no-op
    source->setEventAtTime(TimeFrameIndex{999}, false);
    CHECK(source->version() == 2U);

    // Split via setEventAtTime(t, false) increments
    source->setEventAtTime(TimeFrameIndex{300}, false);
    CHECK(source->version() == 3U);

    // rebuildAllEntityIds increments when non-empty
    source->rebuildAllEntityIds();
    CHECK(source->version() == 4U);

    // Real removeInterval increments
    CHECK(source->removeInterval(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{299}}));
    CHECK(source->version() == 5U);
}

TEST_CASE("CoW Phase 0: AnalogTimeSeries and RaggedAnalogTimeSeries start at version() == 1",
          "[cow][phase0][AnalogTimeSeries]") {
    AnalogTimeSeries const empty_ats;
    CHECK(empty_ats.version() == 1U);

    std::vector<float> const vals{1.0f, 2.0f, 3.0f};
    AnalogTimeSeries const dense_ats(vals, 3);
    CHECK(dense_ats.version() == 1U);

    std::vector<TimeFrameIndex> const times{TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}};
    AnalogTimeSeries const sparse_ats(vals, times);
    CHECK(sparse_ats.version() == 1U);

    std::map<int, float> const m{{0, 1.0f}, {5, 2.0f}};
    AnalogTimeSeries const map_ats(m);
    CHECK(map_ats.version() == 1U);

    RaggedAnalogTimeSeries ragged_ats;
    CHECK(ragged_ats.version() == 1U);
    ragged_ats.clearAll(NotifyObservers::No);// empty -> no-op
    CHECK(ragged_ats.version() == 1U);
    ragged_ats.addAtTime(ClockTicks{10}, std::vector<float>{}, NotifyObservers::No);// empty -> no-op
    CHECK(ragged_ats.version() == 1U);
    ragged_ats.addAtTime(ClockTicks{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
    CHECK(ragged_ats.version() == 2U);
    CHECK_FALSE(ragged_ats.clearAtTime(ClockTicks{99}, NotifyObservers::No));
    CHECK(ragged_ats.version() == 2U);
    CHECK(ragged_ats.clearAtTime(ClockTicks{10}, NotifyObservers::No));
    CHECK(ragged_ats.version() == 3U);
}

// =============================================================================
// Phase 1: DigitalEventSeries CoW Snapshot Safety
// =============================================================================

TEST_CASE("CoW Phase 1: DigitalEventSeries view is unaffected by deletes before, inside, and after range",
          "[cow][phase1][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(20000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_events_delete", &registry);

    // Use timestamps 1000..9000 so EntityIds (1..9) never accidentally equal timestamps.
    for (int i = 1; i <= 9; ++i) {
        source->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 1000)});
    }
    REQUIRE(source->size() == 9);

    std::vector<EntityId> original_ids;
    for (auto const & ev: source->view()) {
        original_ids.push_back(ev.id());
    }

    // View covers {3000, 4000, 5000, 6000, 7000} (indices 2..6)
    auto view = DigitalEventSeries::createView(source, TimeFrameIndex{3000}, TimeFrameIndex{7000});
    REQUIRE(view->isView());
    REQUIRE(view->size() == 5);

    // Delete before (1000), inside (5000), and after (9000) the view range
    REQUIRE(source->removeEvent(TimeFrameIndex{1000}));
    REQUIRE(source->removeEvent(TimeFrameIndex{5000}));
    REQUIRE(source->removeEvent(TimeFrameIndex{9000}));
    REQUIRE(source->size() == 6);

    // View MUST still observe its exact frozen snapshot {3000, 4000, 5000, 6000, 7000}
    REQUIRE(view->size() == 5);
    CHECK(view->view()[0].time() == ClockTicks{3000});
    CHECK(view->view()[1].time() == ClockTicks{4000});
    CHECK(view->view()[2].time() == ClockTicks{5000});
    CHECK(view->view()[3].time() == ClockTicks{6000});
    CHECK(view->view()[4].time() == ClockTicks{7000});
    CHECK(view->view()[0].id() == original_ids[2]);
    CHECK(view->view()[2].id() == original_ids[4]);
    CHECK(view->view()[4].id() == original_ids[6]);

    // Source sees its own updated elements without stale cache
    CHECK(source->view()[0].time() == ClockTicks{2000});
    CHECK(source->view()[5].time() == ClockTicks{8000});
}

TEST_CASE("CoW Phase 1: DigitalEventSeries view survives source inserts forcing reallocation",
          "[cow][phase1][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(20000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_events_realloc", &registry);

    for (int i = 0; i < 1000; ++i) {
        source->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 10)});
    }

    auto view = DigitalEventSeries::createView(source, TimeFrameIndex{2000}, TimeFrameIndex{6000});
    REQUIRE(view->size() == 401);
    EntityId const first_id = view->view()[0].id();
    EntityId const last_id = view->view()[400].id();

    // Insert 5,000 new events to force multiple vector reallocations in source
    for (int i = 1000; i < 6000; ++i) {
        source->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 10)});
    }
    REQUIRE(source->size() == 6000);

    // Reading view must remain valid (no ASan heap-use-after-free on _cached_storage)
    REQUIRE(view->size() == 401);
    CHECK(view->view()[0].time() == ClockTicks{2000});
    CHECK(view->view()[0].id() == first_id);
    CHECK(view->view()[400].time() == ClockTicks{6000});
    CHECK(view->view()[400].id() == last_id);
}

TEST_CASE("CoW Phase 1: DigitalEventSeries nested view-of-a-view survives clear and re-insert",
          "[cow][phase1][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    EntityRegistry registry;

    auto root = std::make_shared<DigitalEventSeries>();
    root->setTimeFrame(tf);
    root->setIdentityContext("cow_events_nested", &registry);
    for (int i = 1; i <= 10; ++i) {
        root->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 100)});
    }

    std::shared_ptr<DigitalEventSeries> view2;
    {
        auto view1 = DigitalEventSeries::createView(root, TimeFrameIndex{200}, TimeFrameIndex{800});
        view2 = DigitalEventSeries::createView(view1, TimeFrameIndex{400}, TimeFrameIndex{600});
    }
    REQUIRE(view2->size() == 3);

    // Clear root and insert completely different timestamps
    root->clear();
    REQUIRE(root->size() == 0);
    root->addEvent(TimeFrameIndex{9999});
    REQUIRE(root->size() == 1);

    // Nested view2 still holds its frozen snapshot {400, 500, 600}
    REQUIRE(view2->size() == 3);
    CHECK(view2->view()[0].time() == ClockTicks{400});
    CHECK(view2->view()[1].time() == ClockTicks{500});
    CHECK(view2->view()[2].time() == ClockTicks{600});
}

TEST_CASE("CoW Phase 1: DigitalEventSeries sparse EntityId view survives deleteByEntityIds and moveByEntityIds",
          "[cow][phase1][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_events_sparse", &registry);

    auto target = std::make_shared<DigitalEventSeries>();
    target->setTimeFrame(tf);
    target->setIdentityContext("cow_events_target", &registry);

    for (int i = 1; i <= 6; ++i) {
        source->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 500)});
    }

    EntityId const id_1000 = source->view()[1].id();
    EntityId const id_2000 = source->view()[3].id();
    EntityId const id_3000 = source->view()[5].id();
    std::unordered_set<EntityId> const filter{id_1000, id_2000, id_3000};

    auto view = DigitalEventSeries::createView(source, filter);
    REQUIRE(view->size() == 3);

    // Move one and delete another directly from source
    REQUIRE(source->moveByEntityIdsWithReceipt(*target, {id_1000}, NotifyObservers::No).moved_count == 1);
    REQUIRE(source->deleteByEntityIdsWithReceipt({id_2000}, NotifyObservers::No).removed_count == 1);
    REQUIRE(source->size() == 4);
    REQUIRE(target->size() == 1);

    // Sparse view still observes its frozen snapshot
    REQUIRE(view->size() == 3);
    CHECK(view->view()[0].time() == ClockTicks{1000});
    CHECK(view->view()[1].time() == ClockTicks{2000});
    CHECK(view->view()[2].time() == ClockTicks{3000});
}

TEST_CASE("CoW Phase 1: DigitalEventSeries rebuildAllEntityIds while view is alive",
          "[cow][phase1][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    EntityRegistry reg1;
    EntityRegistry reg2;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("key_v1", &reg1);
    source->addEvent(TimeFrameIndex{1000});
    source->addEvent(TimeFrameIndex{2000});
    source->addEvent(TimeFrameIndex{3000});

    EntityId const old_id_0 = source->view()[0].id();
    auto view = DigitalEventSeries::createView(source, TimeFrameIndex{1000}, TimeFrameIndex{3000});
    REQUIRE(view->view()[0].id() == old_id_0);

    // Pre-allocate offset IDs in reg2 so rebuilt IDs differ from old_id_0
    (void) reg2.mintElementId("dummy", EntityKind::EventEntity);
    (void) reg2.mintElementId("dummy", EntityKind::EventEntity);
    (void) reg2.mintElementId("dummy", EntityKind::EventEntity);

    source->setIdentityContext("key_v2", &reg2);
    source->rebuildAllEntityIds();

    CHECK(source->view()[0].id() != old_id_0);
    CHECK(view->view()[0].id() == old_id_0);
}

TEST_CASE("CoW Phase 1: DigitalEventStorageWrapper copy, burst-once detach, no-op, and post-view zero-copy",
          "[cow][phase1][DigitalEventStorage]") {
    OwningDigitalEventStorage init;
    init.reserve(256);
    for (int i = 0; i < 100; ++i) {
        init.addEvent(TimeFrameIndex{static_cast<int64_t>(i * 10)}, EntityId{static_cast<std::uint64_t>(i + 1)});
    }
    DigitalEventStorageWrapper owner{std::move(init)};
    TimeFrameIndex const * const initial_ptr = owner.tryGetCache().events_ptr;
    REQUIRE(initial_ptr != nullptr);

    SECTION("Unshared mutation mutates in place without cloning") {
        REQUIRE(owner.addEvent(TimeFrameIndex{2000}, EntityId{999}));
        CHECK(owner.tryGetCache().events_ptr == initial_ptr);
    }

    SECTION("Copied wrapper detaches independently on mutation") {
        DigitalEventStorageWrapper const snapshot = owner;
        REQUIRE(owner.removeEvent(TimeFrameIndex{0}));
        CHECK(owner.size() == 99);
        CHECK(snapshot.size() == 100);
        CHECK(snapshot.getEvent(0) == TimeFrameIndex{0});
        CHECK(owner.tryGetCache().events_ptr != initial_ptr);
    }

    SECTION("Burst of 50 mutations with live view detaches only once") {
        auto shared = owner.getSharedOwningStorage();
        ViewDigitalEventStorage view{shared};
        view.filterByTimeRange(TimeFrameIndex{0}, TimeFrameIndex{990});

        // First edit detaches
        REQUIRE(owner.removeEvent(TimeFrameIndex{0}));
        TimeFrameIndex const * const detached_ptr = owner.tryGetCache().events_ptr;
        CHECK(detached_ptr != initial_ptr);

        // Next 49 edits must stay in place on the detached buffer
        for (int i = 1; i < 50; ++i) {
            REQUIRE(owner.removeEvent(TimeFrameIndex{static_cast<int64_t>(i) * 10}));
            CHECK(owner.tryGetCache().events_ptr == detached_ptr);
        }
        CHECK(view.size() == 100);
        CHECK(view.getEvent(0) == TimeFrameIndex{0});
    }

    SECTION("Mutation after view is destroyed does NOT detach") {
        {
            auto shared = owner.getSharedOwningStorage();
            ViewDigitalEventStorage view{shared};
            view.filterByTimeRange(TimeFrameIndex{0}, TimeFrameIndex{500});
            REQUIRE(view.size() == 51);
        }
        // View is gone -> use_count() == 1 -> mutate in place!
        REQUIRE(owner.addEvent(TimeFrameIndex{5000}, EntityId{5000}));
        CHECK(owner.tryGetCache().events_ptr == initial_ptr);
    }

    SECTION("No-op mutations while view is alive do NOT detach") {
        auto shared = owner.getSharedOwningStorage();
        ViewDigitalEventStorage view{shared};
        view.filterByTimeRange(TimeFrameIndex{0}, TimeFrameIndex{500});
        REQUIRE(owner.isStorageShared());

        CHECK_FALSE(owner.addEvent(TimeFrameIndex{0}, EntityId{999}));// Duplicate
        CHECK_FALSE(owner.removeEvent(TimeFrameIndex{99999}));        // Missing
        CHECK_FALSE(owner.removeByEntityId(EntityId{99999}));         // Missing EntityId
        owner.reserve(100);                                           // Already reserved 256
        CHECK(owner.tryGetCache().events_ptr == initial_ptr);
        CHECK(owner.isStorageShared());
    }
}

TEST_CASE("CoW Phase 1: DigitalEventSeries non-owning view rejects all mutations without touching source",
          "[cow][phase1][DigitalEventSeries]") {
    auto tf = makeIdentityTimeFrame(5000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_events_ro", &registry);
    source->addEvent(TimeFrameIndex{100});
    source->addEvent(TimeFrameIndex{200});
    source->addEvent(TimeFrameIndex{300});

    auto view = DigitalEventSeries::createView(source, TimeFrameIndex{100}, TimeFrameIndex{300});
    auto target = std::make_shared<DigitalEventSeries>();
    target->setTimeFrame(tf);

    CHECK_THROWS_AS(view->addEvent(TimeFrameIndex{400}), std::runtime_error);
    CHECK_THROWS_AS(view->addEvent(TimeFrameIndex{400}, EntityId{99}, NotifyObservers::No), std::runtime_error);
    CHECK_THROWS_AS(view->removeEvent(TimeFrameIndex{100}), std::runtime_error);
    CHECK_THROWS_AS(view->clear(), std::runtime_error);
    CHECK_THROWS_AS(static_cast<void>(view->deleteByEntityIdsWithReceipt({source->getStoredEntityId(0)}, NotifyObservers::No)), std::runtime_error);
    CHECK_THROWS_AS(static_cast<void>(view->moveByEntityIdsWithReceipt(*target, {source->getStoredEntityId(0)}, NotifyObservers::No)), std::runtime_error);
    CHECK_THROWS_AS(static_cast<void>(source->moveByEntityIdsWithReceipt(*view, {source->getStoredEntityId(0)}, NotifyObservers::No)), std::runtime_error);

    CHECK(source->size() == 3);
    CHECK(view->size() == 3);
}

TEST_CASE("CoW Phase 1: DigitalEventSeries worker-thread snapshot handoff is race-free",
          "[cow][phase1][DigitalEventSeries][threading]") {
    auto tf = makeIdentityTimeFrame(50000);
    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    for (int i = 0; i < 500; ++i) {
        source->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 10)});
    }

    // Create 50 views on main thread
    std::vector<std::shared_ptr<DigitalEventSeries>> views;
    views.reserve(50);
    std::int64_t expected_sum = 0;
    for (int t = 0; t < 50; ++t) {
        auto v = DigitalEventSeries::createView(
                source, TimeFrameIndex{static_cast<int64_t>(t * 100)}, TimeFrameIndex{t * 100 + 90});
        for (auto const & ev: v->view()) {
            expected_sum += ev.time().getValue();
        }
        views.push_back(std::move(v));
    }

    std::atomic<bool> start{false};
    std::atomic<bool> ok{true};

    // Worker thread repeatedly reads all 50 views while main thread mutates source
    std::thread worker([&] {
        while (!start.load(std::memory_order_acquire)) {}
        for (int iter = 0; iter < 50; ++iter) {
            std::int64_t sum = 0;
            for (auto const & v: views) {
                for (auto const & ev: v->view()) {
                    sum += ev.time().getValue();
                }
            }
            if (sum != expected_sum) {
                ok.store(false, std::memory_order_relaxed);
                break;
            }
        }
    });

    start.store(true, std::memory_order_release);
    for (int i = 0; i < 200; ++i) {
        source->removeEvent(TimeFrameIndex{static_cast<int64_t>(i * 10)});
        source->addEvent(TimeFrameIndex{20000 + i * 10});
    }
    source->clear();
    worker.join();

    CHECK(ok.load());
}

// =============================================================================
// Phase 2: DigitalIntervalSeries CoW Snapshot Safety
// =============================================================================

TEST_CASE("CoW Phase 2: DigitalIntervalSeries view survives disjoint merge and split",
          "[cow][phase2][DigitalIntervalSeries]") {
    auto tf = makeIdentityTimeFrame(5000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_intervals_merge", &registry);
    source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{400}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{500}, TimeFrameIndex{600}});
    REQUIRE(source->size() == 3);

    auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{250}, TimeFrameIndex{650});
    REQUIRE(view->size() == 2);
    EntityId const id_300 = view->view()[0].entity_id;
    EntityId const id_500 = view->view()[1].entity_id;

    SECTION("Disjoint merge collapsing 3 intervals into 1 does not corrupt live view") {
        source->addEvent(TimeFrameInterval{TimeFrameIndex{150}, TimeFrameIndex{550}});
        REQUIRE(source->size() == 1);
        CHECK(source->view()[0].interval.start == ClockTicks{100});
        CHECK(source->view()[0].interval.end == ClockTicks{600});

        REQUIRE(view->size() == 2);
        CHECK(view->view()[0].interval.start == ClockTicks{300});
        CHECK(view->view()[0].interval.end == ClockTicks{400});
        CHECK(view->view()[0].entity_id == id_300);
        CHECK(view->view()[1].interval.start == ClockTicks{500});
        CHECK(view->view()[1].interval.end == ClockTicks{600});
        CHECK(view->view()[1].entity_id == id_500);
    }

    SECTION("Disjoint split via setEventAtTime(t, false) does not corrupt live view") {
        source->setEventAtTime(TimeFrameIndex{350}, false);
        REQUIRE(source->size() == 4);

        REQUIRE(view->size() == 2);
        CHECK(view->view()[0].interval.start == ClockTicks{300});
        CHECK(view->view()[0].interval.end == ClockTicks{400});
        CHECK(view->view()[1].interval.start == ClockTicks{500});
        CHECK(view->view()[1].interval.end == ClockTicks{600});
    }
}

TEST_CASE("CoW Phase 2: DigitalIntervalSeries rebuildAllEntityIds updates owning cache and preserves view IDs",
          "[cow][phase2][DigitalIntervalSeries]") {
    auto tf = makeIdentityTimeFrame(5000);
    EntityRegistry reg1;
    EntityRegistry reg2;

    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("iv_key_1", &reg1);
    source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{400}});

    EntityId const old_id_0 = source->view()[0].entity_id;
    auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{500});
    REQUIRE(view->view()[0].entity_id == old_id_0);

    (void) reg2.mintElementId("dummy", EntityKind::IntervalEntity);
    (void) reg2.mintElementId("dummy", EntityKind::IntervalEntity);
    source->setIdentityContext("iv_key_2", &reg2);
    source->rebuildAllEntityIds();

    CHECK(source->view()[0].entity_id != old_id_0);
    CHECK(view->view()[0].entity_id == old_id_0);
}

TEST_CASE("CoW Phase 2: DigitalIntervalSeries Overlapping layout view survives mutations",
          "[cow][phase2][DigitalIntervalSeries]") {
    auto tf = makeIdentityTimeFrame(5000);
    EntityRegistry registry;

    auto source = DigitalIntervalSeries::createOverlapping(
            {TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{300}},
             TimeFrameInterval{TimeFrameIndex{150}, TimeFrameIndex{250}},
             TimeFrameInterval{TimeFrameIndex{200}, TimeFrameIndex{400}}},
            tf);
    source->setIdentityContext("cow_overlapping", &registry);
    source->rebuildAllEntityIds();
    REQUIRE(source->layout() == IntervalLayout::Overlapping);
    REQUIRE(source->size() == 3);

    auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{120}, TimeFrameIndex{260});
    REQUIRE(view->size() == 3);
    EntityId const id0 = view->view()[0].entity_id;
    EntityId const id1 = view->view()[1].entity_id;
    EntityId const id2 = view->view()[2].entity_id;

    // Insert overlapping intervals + remove an existing interval on source
    source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{500}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{175}, TimeFrameIndex{225}});
    REQUIRE(source->removeInterval(TimeFrameInterval{TimeFrameIndex{150}, TimeFrameIndex{250}}));
    REQUIRE(source->size() == 4);

    // Live view must retain original 3 overlapping intervals & EntityIds
    REQUIRE(view->size() == 3);
    CHECK(view->view()[0].interval.start == ClockTicks{100});
    CHECK(view->view()[0].interval.end == ClockTicks{300});
    CHECK(view->view()[0].entity_id == id0);
    CHECK(view->view()[1].interval.start == ClockTicks{150});
    CHECK(view->view()[1].interval.end == ClockTicks{250});
    CHECK(view->view()[1].entity_id == id1);
    CHECK(view->view()[2].interval.start == ClockTicks{200});
    CHECK(view->view()[2].interval.end == ClockTicks{400});
    CHECK(view->view()[2].entity_id == id2);
}

TEST_CASE("CoW Phase 2: DigitalIntervalSeries nested view-of-a-view and sparse EntityId view survive mutations",
          "[cow][phase2][DigitalIntervalSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_iv_nested", &registry);
    for (int i = 1; i <= 20; ++i) {
        source->addEvent(TimeFrameInterval{TimeFrameIndex{static_cast<int64_t>(i * 100)}, TimeFrameIndex{i * 100 + 50}});
    }
    REQUIRE(source->size() == 20);

    // Contiguous outer view [500, 1550] -> intervals 5..15 (11 intervals)
    auto outer_view = DigitalIntervalSeries::createView(source, TimeFrameIndex{500}, TimeFrameIndex{1550});
    REQUIRE(outer_view->size() == 11);

    // Nested view-of-a-view [800, 1250] -> intervals 8..12 (5 intervals)
    auto nested_view = DigitalIntervalSeries::createView(outer_view, TimeFrameIndex{800}, TimeFrameIndex{1250});
    REQUIRE(nested_view->size() == 5);

    // Sparse EntityId view picking indices 2, 9, 17 from source (3 intervals)
    EntityId const id_2 = source->view()[2].entity_id;
    EntityId const id_9 = source->view()[9].entity_id;
    EntityId const id_17 = source->view()[17].entity_id;
    std::unordered_set<EntityId> const filter_ids{id_2, id_9, id_17};
    auto sparse_view = DigitalIntervalSeries::createView(source, filter_ids);
    REQUIRE(sparse_view->size() == 3);

    // Heavy mutations on source: removeIntervals, merge, split, rebuildAllEntityIds
    std::vector<TimeFrameInterval> const to_remove{
            TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{350}},
            TimeFrameInterval{TimeFrameIndex{1000}, TimeFrameIndex{1050}},
            TimeFrameInterval{TimeFrameIndex{1800}, TimeFrameIndex{1850}},
    };
    REQUIRE(source->removeIntervals(to_remove) == 3);
    source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{2050}});// collapses everything into 1!
    source->setEventAtTime(TimeFrameIndex{900}, false);                            // splits into 2
    source->rebuildAllEntityIds();
    REQUIRE(source->size() == 2);

    // Outer view, nested view, and sparse view must all remain exact snapshots
    REQUIRE(outer_view->size() == 11);
    CHECK(outer_view->view()[0].interval.start == ClockTicks{500});
    CHECK(outer_view->view()[10].interval.end == ClockTicks{1550});

    REQUIRE(nested_view->size() == 5);
    CHECK(nested_view->view()[0].interval.start == ClockTicks{800});
    CHECK(nested_view->view()[4].interval.end == ClockTicks{1250});

    REQUIRE(sparse_view->size() == 3);
    CHECK(sparse_view->view()[0].entity_id == id_2);
    CHECK(sparse_view->view()[1].entity_id == id_9);
    CHECK(sparse_view->view()[2].entity_id == id_17);
    auto const iv_9 = sparse_view->getIntervalByEntityId(id_9);
    CHECK(iv_9.has_value());
    if (iv_9.has_value()) {
        CHECK(iv_9->start == ClockTicks{1000});
    }
}

TEST_CASE("CoW Phase 2: DigitalIntervalStorageWrapper CoW invariants",
          "[cow][phase2][DigitalIntervalStorage]") {
    DigitalIntervalStorageWrapper owner;
    owner.reserve(256);
    for (int i = 0; i < 100; ++i) {
        REQUIRE(owner.addInterval(
                TimeFrameInterval{TimeFrameIndex{static_cast<int64_t>(i) * 20}, TimeFrameIndex{static_cast<int64_t>(i) * 20 + 10}},
                EntityId{static_cast<std::uint64_t>(i + 1)}));
    }
    TimeFrameInterval const * const initial_ptr = owner.tryGetCache().intervals_ptr;
    REQUIRE(initial_ptr != nullptr);
    CHECK_FALSE(owner.isStorageShared());

    SECTION("Unshared mutation stays in place (pointer identity preserved)") {
        REQUIRE(owner.addInterval(
                TimeFrameInterval{TimeFrameIndex{3000}, TimeFrameIndex{3010}},
                EntityId{1001}));
        CHECK(owner.tryGetCache().intervals_ptr == initial_ptr);
        REQUIRE(owner.removeInterval(TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{10}}));
        CHECK(owner.tryGetCache().intervals_ptr == initial_ptr);
        REQUIRE(owner.removeByEntityId(EntityId{2}));
        CHECK(owner.tryGetCache().intervals_ptr == initial_ptr);
    }

    SECTION("Copied wrapper detaches independently without mutating copy") {
        DigitalIntervalStorageWrapper const copy = owner;
        CHECK(owner.isStorageShared());
        CHECK(copy.isStorageShared());
        CHECK(copy.tryGetCache().intervals_ptr == initial_ptr);

        REQUIRE(owner.removeInterval(TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{10}}));
        CHECK(owner.tryGetCache().intervals_ptr != initial_ptr);
        CHECK(copy.tryGetCache().intervals_ptr == initial_ptr);
        CHECK_FALSE(owner.isStorageShared());
        CHECK_FALSE(copy.isStorageShared());
        CHECK(owner.size() == 99);
        CHECK(copy.size() == 100);
    }

    SECTION("Burst of 50 edits while view is alive detaches once, next 49 stay in place") {
        auto shared = owner.getSharedOwningStorage();
        ViewDigitalIntervalStorage view{shared};
        view.setAllIndices();
        REQUIRE(owner.isStorageShared());

        REQUIRE(owner.removeInterval(TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{10}}));
        TimeFrameInterval const * const detached_ptr = owner.tryGetCache().intervals_ptr;
        CHECK(detached_ptr != initial_ptr);

        for (int i = 1; i < 50; ++i) {
            REQUIRE(owner.removeInterval(
                    TimeFrameInterval{TimeFrameIndex{static_cast<int64_t>(i) * 20}, TimeFrameIndex{static_cast<int64_t>(i) * 20 + 10}}));
            CHECK(owner.tryGetCache().intervals_ptr == detached_ptr);
        }
        CHECK(view.size() == 100);
        CHECK(view.getInterval(0).start == TimeFrameIndex{0});
    }

    SECTION("Mutation after view is destroyed does NOT detach") {
        {
            auto shared = owner.getSharedOwningStorage();
            ViewDigitalIntervalStorage view{shared};
            view.filterByOverlappingRange(TimeFrameIndex{0}, TimeFrameIndex{500});
            REQUIRE(!view.empty());
        }
        REQUIRE(owner.addInterval(
                TimeFrameInterval{TimeFrameIndex{5000}, TimeFrameIndex{5010}},
                EntityId{5000}));
        CHECK(owner.tryGetCache().intervals_ptr == initial_ptr);
    }

    SECTION("No-op mutations while view is alive do NOT detach") {
        auto shared = owner.getSharedOwningStorage();
        ViewDigitalIntervalStorage view{shared};
        view.filterByOverlappingRange(TimeFrameIndex{0}, TimeFrameIndex{500});
        REQUIRE(owner.isStorageShared());

        CHECK_FALSE(owner.addInterval(
                TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{10}}, EntityId{999}));// Duplicate
        CHECK_FALSE(owner.removeInterval(
                TimeFrameInterval{TimeFrameIndex{99999}, TimeFrameIndex{100000}}));// Missing
        CHECK_FALSE(owner.removeByEntityId(EntityId{99999}));                      // Missing EntityId
        owner.reserve(100);                                                        // Already reserved 256
        CHECK(owner.tryGetCache().intervals_ptr == initial_ptr);
        CHECK(owner.isStorageShared());
    }

    SECTION("O(1) CoW clear() preserves assumeDisjointIntervals() flag for both layouts") {
        for (bool const disjoint_flag: {true, false}) {
            OwningDigitalIntervalStorage owning;
            owning.setAssumeDisjointIntervals(disjoint_flag);
            owning.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
            DigitalIntervalStorageWrapper wrapper{std::move(owning)};

            auto shared = wrapper.getSharedOwningStorage();
            ViewDigitalIntervalStorage view{shared};
            view.setAllIndices();
            REQUIRE(wrapper.isStorageShared());

            wrapper.clear();
            CHECK(wrapper.empty());
            CHECK_FALSE(wrapper.isStorageShared());
            REQUIRE(wrapper.tryGetOwning() != nullptr);
            CHECK(wrapper.tryGetOwning()->assumeDisjointIntervals() == disjoint_flag);
            CHECK(view.size() == 1);
            CHECK(view.getInterval(0).start == TimeFrameIndex{10});
        }
    }
}

TEST_CASE("CoW Phase 2: Mutating a view-backed DigitalIntervalSeries materializes independently without altering source",
          "[cow][phase2][DigitalIntervalSeries]") {
    auto tf = makeIdentityTimeFrame(5000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("cow_iv_materialize", &registry);
    source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{400}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{500}, TimeFrameIndex{600}});

    auto view_a = DigitalIntervalSeries::createView(source, TimeFrameIndex{100}, TimeFrameIndex{600});
    auto view_b = DigitalIntervalSeries::createView(source, TimeFrameIndex{100}, TimeFrameIndex{600});
    REQUIRE(view_a->isView());
    REQUIRE(view_b->isView());

    SECTION("addEvent on view materializes view without modifying source or sibling view") {
        view_a->addEvent(TimeFrameInterval{TimeFrameIndex{700}, TimeFrameIndex{800}});
        CHECK_FALSE(view_a->isView());
        CHECK(view_a->size() == 4);
        CHECK(source->size() == 3);
        CHECK(view_b->isView());
        CHECK(view_b->size() == 3);
    }

    SECTION("removeInterval on view materializes view without modifying source or sibling view") {
        REQUIRE(view_a->removeInterval(TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{400}}));
        CHECK_FALSE(view_a->isView());
        CHECK(view_a->size() == 2);
        CHECK(source->size() == 3);
        CHECK(view_b->size() == 3);
    }

    SECTION("setEventAtTime on view materializes view without modifying source or sibling view") {
        view_a->setEventAtTime(TimeFrameIndex{350}, false);
        CHECK_FALSE(view_a->isView());
        CHECK(view_a->size() == 4);
        CHECK(source->size() == 3);
        CHECK(view_b->size() == 3);
    }

    SECTION("No-op removeInterval on view does NOT materialize or touch source") {
        CHECK_FALSE(view_a->removeInterval(TimeFrameInterval{TimeFrameIndex{999}, TimeFrameIndex{1000}}));
        CHECK(view_a->isView());
        CHECK(source->size() == 3);
    }
}

TEST_CASE("CoW Phase 2: DigitalIntervalSeries worker-thread snapshot handoff is race-free",
          "[cow][phase2][DigitalIntervalSeries][threading]") {
    auto tf = makeIdentityTimeFrame(50000);
    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(tf);
    for (int i = 0; i < 400; ++i) {
        source->addEvent(TimeFrameInterval{TimeFrameIndex{static_cast<int64_t>(i * 20)}, TimeFrameIndex{i * 20 + 10}});
    }

    // Create 40 snapshot views on main thread
    std::vector<std::shared_ptr<DigitalIntervalSeries>> views;
    views.reserve(40);
    std::int64_t expected_sum = 0;
    for (int t = 0; t < 40; ++t) {
        auto v = DigitalIntervalSeries::createView(
                source, TimeFrameIndex{static_cast<int64_t>(t * 200)}, TimeFrameIndex{t * 200 + 190});
        for (auto const & iv: v->view()) {
            expected_sum += iv.interval.start.getValue() + iv.interval.end.getValue();
        }
        views.push_back(std::move(v));
    }

    std::atomic<bool> start{false};
    std::atomic<bool> ok{true};

    // Worker thread repeatedly reads all 40 views while main thread merges/splits/removes on source
    std::thread worker([&] {
        while (!start.load(std::memory_order_acquire)) {}
        for (int iter = 0; iter < 50; ++iter) {
            std::int64_t sum = 0;
            for (auto const & v: views) {
                for (auto const & iv: v->view()) {
                    sum += iv.interval.start.getValue() + iv.interval.end.getValue();
                }
            }
            if (sum != expected_sum) {
                ok.store(false, std::memory_order_relaxed);
                break;
            }
        }
    });

    start.store(true, std::memory_order_release);
    for (int i = 0; i < 100; ++i) {
        source->removeInterval(TimeFrameInterval{TimeFrameIndex{static_cast<int64_t>(i * 20)}, TimeFrameIndex{i * 20 + 10}});
        source->setEventAtTime(TimeFrameIndex{(i + 150) * 20 + 5}, false);
    }
    source->addEvent(TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{10000}});// Giant merge!
    worker.join();

    CHECK(ok.load());
}

// =============================================================================
// Phase 3a: AnalogTimeSeries & MemoryMappedAnalogDataStorage Views
// =============================================================================

TEST_CASE("CoW Phase 3a: AnalogTimeSeries vector and nested views survive source destruction",
          "[cow][phase3a][AnalogTimeSeries]") {
    std::vector<float> samples(500);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(i) * 1.5f;
    }
    auto source = std::make_shared<AnalogTimeSeries>(std::move(samples), 500);

    auto view1 = AnalogTimeSeries::createView(source, TimeFrameIndex{100}, TimeFrameIndex{300});
    auto view2 = AnalogTimeSeries::createView(view1, TimeFrameIndex{150}, TimeFrameIndex{200});

    // Drop source handle completely (AnalogTimeSeries has no public data mutators)
    source.reset();

    REQUIRE(view1->getNumSamples() == 201);
    CHECK(view1->getAnalogTimeSeries()[0] == Catch::Approx(150.0f));
    REQUIRE(view2->getNumSamples() == 51);
    CHECK(view2->getAnalogTimeSeries()[0] == Catch::Approx(225.0f));
    CHECK(view2->getAnalogTimeSeries()[50] == Catch::Approx(300.0f));
}

TEST_CASE("CoW Phase 3a: AnalogTimeSeries::createView works on single-channel Float32 MemoryMapped storage",
          "[cow][phase3a][AnalogTimeSeries][mmap]") {
    std::filesystem::path const temp_file =
            std::filesystem::temp_directory_path() / "test_cow_mmap_float32.bin";

    constexpr std::size_t kSamples = 1000;
    std::vector<float> raw(kSamples);
    for (std::size_t i = 0; i < kSamples; ++i) {
        raw[i] = static_cast<float>(i) * 3.0f;
    }
    {
        std::ofstream out(temp_file, std::ios::binary);
        out.write(reinterpret_cast<char const *>(raw.data()),
                  static_cast<std::streamsize>(raw.size() * sizeof(float)));
    }

    MmapStorageConfig config;
    config.file_path = temp_file;
    config.data_type = MmapDataType::Float32;
    config.num_samples = kSamples;
    config.stride = 1;
    config.scale_factor = 1.0f;
    config.offset_value = 0.0f;

    std::vector<TimeFrameIndex> times;
    times.reserve(kSamples);
    for (std::size_t i = 0; i < kSamples; ++i) {
        times.emplace_back(static_cast<std::int64_t>(i));
    }

    auto mmap_series = AnalogTimeSeries::createMemoryMapped(config, times);
    REQUIRE(mmap_series->getNumSamples() == kSamples);
    auto const root_span = mmap_series->getAnalogTimeSeries();
    REQUIRE(root_span.size() == kSamples);
    float const * const root_ptr = root_span.data();

    auto view1 = AnalogTimeSeries::createView(mmap_series, TimeFrameIndex{100}, TimeFrameIndex{300});
    REQUIRE(view1->getNumSamples() == 201);
    CHECK(view1->getAnalogTimeSeries().data() == root_ptr + 100);
    CHECK(view1->getAnalogTimeSeries()[0] == Catch::Approx(300.0f));
    CHECK(view1->getAnalogTimeSeries()[200] == Catch::Approx(900.0f));

    auto view2 = AnalogTimeSeries::createView(view1, TimeFrameIndex{150}, TimeFrameIndex{200});
    REQUIRE(view2->getNumSamples() == 51);
    CHECK(view2->getAnalogTimeSeries().data() == root_ptr + 150);
    CHECK(view2->getAnalogTimeSeries()[0] == Catch::Approx(450.0f));

    // Dropping original mmap_series handle must leave mmap views intact
    mmap_series.reset();
    CHECK(view1->getAnalogTimeSeries()[0] == Catch::Approx(300.0f));
    CHECK(view2->getAnalogTimeSeries()[0] == Catch::Approx(450.0f));

    view2.reset();
    view1.reset();
    std::error_code ec;
    std::filesystem::remove(temp_file, ec);
}

TEST_CASE("CoW Phase 3a: MemoryMappedAnalogDataStorage edge cases (aligned header, unaligned header, strided Int16, scaled Float32, sparse timestamps)",
          "[cow][phase3a][AnalogTimeSeries][mmap]") {
    SECTION("Aligned header + non-zero element offset is contiguous zero-copy") {
        std::filesystem::path const temp_file =
                std::filesystem::temp_directory_path() / "test_cow_mmap_aligned_hdr.bin";
        constexpr std::size_t kHeaderBytes = 16;
        constexpr std::size_t kOffsetElems = 4;
        constexpr std::size_t kTotalFloats = 200;
        constexpr std::size_t kSamples = kTotalFloats - kOffsetElems;

        std::vector<char> header(kHeaderBytes, 0x5A);
        std::vector<float> raw(kTotalFloats);
        for (std::size_t i = 0; i < kTotalFloats; ++i) {
            raw[i] = static_cast<float>(i) * 2.0f;
        }
        {
            std::ofstream out(temp_file, std::ios::binary);
            out.write(header.data(), static_cast<std::streamsize>(header.size()));
            out.write(reinterpret_cast<char const *>(raw.data()),
                      static_cast<std::streamsize>(raw.size() * sizeof(float)));
        }

        MmapStorageConfig config;
        config.file_path = temp_file;
        config.header_size = kHeaderBytes;
        config.offset = kOffsetElems;
        config.stride = 1;
        config.data_type = MmapDataType::Float32;
        config.scale_factor = 1.0f;
        config.offset_value = 0.0f;
        config.num_samples = kSamples;

        std::vector<TimeFrameIndex> times;
        times.reserve(kSamples);
        for (std::size_t i = 0; i < kSamples; ++i) {
            times.emplace_back(static_cast<std::int64_t>(i));
        }

        auto mmap_series = AnalogTimeSeries::createMemoryMapped(config, times);
        auto const root_span = mmap_series->getAnalogTimeSeries();
        REQUIRE(root_span.size() == kSamples);
        CHECK(root_span[0] == Catch::Approx(8.0f));// raw[4] = 8.0f

        auto view = AnalogTimeSeries::createView(mmap_series, TimeFrameIndex{10}, TimeFrameIndex{30});
        REQUIRE(view->getNumSamples() == 21);
        CHECK(view->getAnalogTimeSeries().data() == root_span.data() + 10);
        CHECK(view->getAnalogTimeSeries()[0] == Catch::Approx(28.0f));// raw[14] = 28.0f

        mmap_series.reset();
        CHECK(view->getAnalogTimeSeries()[20] == Catch::Approx(68.0f));// raw[34] = 68.0f

        view.reset();
        std::error_code ec;
        std::filesystem::remove(temp_file, ec);
    }

    SECTION("Unaligned header_size falls back safely to slice materialization without UB") {
        std::filesystem::path const temp_file =
                std::filesystem::temp_directory_path() / "test_cow_mmap_unaligned_hdr.bin";
        constexpr std::size_t kHeaderBytes = 5;// Not a multiple of alignof(float)
        constexpr std::size_t kSamples = 100;

        std::vector<char> header(kHeaderBytes, 0x11);
        std::vector<float> raw(kSamples);
        for (std::size_t i = 0; i < kSamples; ++i) {
            raw[i] = static_cast<float>(i) + 0.25f;
        }
        {
            std::ofstream out(temp_file, std::ios::binary);
            out.write(header.data(), static_cast<std::streamsize>(header.size()));
            out.write(reinterpret_cast<char const *>(raw.data()),
                      static_cast<std::streamsize>(raw.size() * sizeof(float)));
        }

        MmapStorageConfig config;
        config.file_path = temp_file;
        config.header_size = kHeaderBytes;
        config.stride = 1;
        config.data_type = MmapDataType::Float32;
        config.num_samples = kSamples;

        std::vector<TimeFrameIndex> times;
        times.reserve(kSamples);
        for (std::size_t i = 0; i < kSamples; ++i) {
            times.emplace_back(static_cast<std::int64_t>(i));
        }

        auto mmap_series = AnalogTimeSeries::createMemoryMapped(config, times);
        CHECK(mmap_series->getAnalogTimeSeries().empty());// Unaligned -> non-contiguous

        auto view = AnalogTimeSeries::createView(mmap_series, TimeFrameIndex{20}, TimeFrameIndex{40});
        REQUIRE(view->getNumSamples() == 21);
        CHECK(view->getAnalogTimeSeries()[0] == Catch::Approx(20.25f));
        CHECK(view->getAnalogTimeSeries()[20] == Catch::Approx(40.25f));

        mmap_series.reset();
        CHECK(view->getAnalogTimeSeries()[10] == Catch::Approx(30.25f));

        view.reset();
        std::error_code ec;
        std::filesystem::remove(temp_file, ec);
    }

    SECTION("Strided Int16 mmap with scale and offset materializes only requested slice") {
        std::filesystem::path const temp_file =
                std::filesystem::temp_directory_path() / "test_cow_mmap_strided_int16.bin";
        constexpr std::size_t kSamples = 200;
        constexpr std::size_t kChannels = 3;

        std::vector<std::int16_t> interleaved(kSamples * kChannels);
        for (std::size_t i = 0; i < kSamples; ++i) {
            interleaved[i * kChannels + 0] = static_cast<std::int16_t>(i);
            interleaved[i * kChannels + 1] = static_cast<std::int16_t>(i * 2);
            interleaved[i * kChannels + 2] = static_cast<std::int16_t>(i * 3);
        }
        {
            std::ofstream out(temp_file, std::ios::binary);
            out.write(reinterpret_cast<char const *>(interleaved.data()),
                      static_cast<std::streamsize>(interleaved.size() * sizeof(std::int16_t)));
        }

        MmapStorageConfig config;
        config.file_path = temp_file;
        config.offset = 1;// Channel 1
        config.stride = kChannels;
        config.data_type = MmapDataType::Int16;
        config.scale_factor = 0.5f;
        config.offset_value = 10.0f;
        config.num_samples = kSamples;

        std::vector<TimeFrameIndex> times;
        times.reserve(kSamples);
        for (std::size_t i = 0; i < kSamples; ++i) {
            times.emplace_back(static_cast<std::int64_t>(i));
        }

        auto mmap_series = AnalogTimeSeries::createMemoryMapped(config, times);
        CHECK(mmap_series->getAnalogTimeSeries().empty());

        auto view1 = AnalogTimeSeries::createView(mmap_series, TimeFrameIndex{50}, TimeFrameIndex{100});
        REQUIRE(view1->getNumSamples() == 51);
        // Channel 1 at i=50 -> raw=100 -> 100 * 0.5 + 10 = 60.0
        CHECK(view1->getAnalogTimeSeries()[0] == Catch::Approx(60.0f));
        CHECK(view1->getAnalogTimeSeries()[50] == Catch::Approx(110.0f));

        auto view2 = AnalogTimeSeries::createView(view1, TimeFrameIndex{60}, TimeFrameIndex{70});
        REQUIRE(view2->getNumSamples() == 11);
        CHECK(view2->getAnalogTimeSeries().data() == view1->getAnalogTimeSeries().data() + 10);
        CHECK(view2->getAnalogTimeSeries()[0] == Catch::Approx(70.0f));

        mmap_series.reset();
        view1.reset();
        CHECK(view2->getAnalogTimeSeries()[10] == Catch::Approx(80.0f));

        view2.reset();
        std::error_code ec;
        std::filesystem::remove(temp_file, ec);
    }

    SECTION("Sparse timestamps on contiguous Float32 mmap preserve zero-copy span and exact times") {
        std::filesystem::path const temp_file =
                std::filesystem::temp_directory_path() / "test_cow_mmap_sparse.bin";
        constexpr std::size_t kSamples = 50;
        std::vector<float> raw(kSamples);
        std::vector<TimeFrameIndex> sparse_times;
        sparse_times.reserve(kSamples);
        for (std::size_t i = 0; i < kSamples; ++i) {
            raw[i] = static_cast<float>(i) * 5.0f;
            sparse_times.emplace_back(static_cast<std::int64_t>(i * 10));// 0, 10, 20, ...
        }
        {
            std::ofstream out(temp_file, std::ios::binary);
            out.write(reinterpret_cast<char const *>(raw.data()),
                      static_cast<std::streamsize>(raw.size() * sizeof(float)));
        }

        MmapStorageConfig config;
        config.file_path = temp_file;
        config.data_type = MmapDataType::Float32;
        config.num_samples = kSamples;

        auto mmap_series = AnalogTimeSeries::createMemoryMapped(config, sparse_times);
        float const * const root_ptr = mmap_series->getAnalogTimeSeries().data();
        REQUIRE(root_ptr != nullptr);

        // Request [105, 255] -> matches sparse times 110..250 (indices 11..25, 15 samples)
        auto view = AnalogTimeSeries::createView(mmap_series, TimeFrameIndex{105}, TimeFrameIndex{255});
        REQUIRE(view->getNumSamples() == 15);
        CHECK(view->getAnalogTimeSeries().data() == root_ptr + 11);
        CHECK(view->getAnalogTimeSeries()[0] == Catch::Approx(55.0f));
        CHECK(view->getAtTime(TimeFrameIndex{110}).value_or(0.0f) == Catch::Approx(55.0f));
        CHECK(view->getAtTime(TimeFrameIndex{250}).value_or(0.0f) == Catch::Approx(125.0f));
        CHECK_FALSE(view->getAtTime(TimeFrameIndex{100}).has_value());

        mmap_series.reset();
        CHECK(view->getAtTime(TimeFrameIndex{200}).value_or(0.0f) == Catch::Approx(100.0f));

        view.reset();
        std::error_code ec;
        std::filesystem::remove(temp_file, ec);
    }
}

TEST_CASE("CoW Phase 3a: AnalogTimeSeries 32-channel TensorColumn view-of-a-view and worker-thread handoff",
          "[cow][phase3a][AnalogTimeSeries][threading]") {
    constexpr std::size_t kRows = 2000;
    constexpr std::size_t kChannels = 32;
    auto tf = makeIdentityTimeFrame(static_cast<int>(kRows));
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);

    std::vector<float> flat(kRows * kChannels);
    for (std::size_t r = 0; r < kRows; ++r) {
        for (std::size_t c = 0; c < kChannels; ++c) {
            flat[r * kChannels + c] = static_cast<float>(c * 10000 + r);
        }
    }

    auto tensor = std::make_shared<TensorData>(
            TensorData::createTimeSeries2D(flat, kRows, kChannels, time_storage, tf));

    // Wrap channel 17 as an AnalogTimeSeries, create trial views + nested subviews
    auto ch17 = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 17)), time_storage);
    float const * const ch17_ptr = ch17->getAnalogTimeSeries().data();
    REQUIRE(ch17_ptr != nullptr);

    std::vector<std::shared_ptr<AnalogTimeSeries>> trial_views;
    trial_views.reserve(20);
    double expected_sum = 0.0;
    for (std::size_t t = 0; t < 20; ++t) {
        auto const start = static_cast<std::int64_t>(t * 100);
        auto v1 = AnalogTimeSeries::createView(ch17, TimeFrameIndex{start}, TimeFrameIndex{start + 80});
        auto v2 = AnalogTimeSeries::createView(v1, TimeFrameIndex{start + 10}, TimeFrameIndex{start + 50});
        REQUIRE(v2->getNumSamples() == 41);
        CHECK(v2->getAnalogTimeSeries().data() == ch17_ptr + start + 10);
        for (float const sample: v2->getAnalogTimeSeries()) {
            expected_sum += static_cast<double>(sample);
        }
        trial_views.push_back(std::move(v2));
    }

    // Drop channel and tensor local handles; views keep backing storage alive
    ch17.reset();
    tensor.reset();

    std::atomic<bool> ok{true};
    std::thread worker([&] {
        for (int iter = 0; iter < 50; ++iter) {
            double sum = 0.0;
            for (auto const & v: trial_views) {
                for (float const sample: v->getAnalogTimeSeries()) {
                    sum += static_cast<double>(sample);
                }
            }
            if (sum != expected_sum) {
                ok.store(false, std::memory_order_relaxed);
                break;
            }
        }
    });

    // Main thread reads the same views concurrently
    double main_sum = 0.0;
    for (auto const & v: trial_views) {
        for (float const sample: v->getAnalogTimeSeries()) {
            main_sum += static_cast<double>(sample);
        }
    }
    worker.join();

    CHECK(ok.load());
    CHECK(main_sum == Catch::Approx(expected_sum));
}

// =============================================================================
// Phase 3b: TensorData & TensorColumnAnalogStorage View Safety
// =============================================================================

TEST_CASE("CoW Phase 3b: Small Ordinal TensorData appendRow detaches cleanly without dangling TensorColumnAnalogStorage",
          "[cow][phase3b][TensorData]") {
    constexpr std::size_t kRows = 64;
    constexpr std::size_t kCols = 4;
    std::vector<float> flat(kRows * kCols, 0.0f);
    for (std::size_t r = 0; r < kRows; ++r) {
        flat[r * kCols + 1] = static_cast<float>(r) * 10.0f;
    }

    auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);

    auto col_storage = TensorColumnAnalogStorage(tensor, 1);
    auto ch1 = AnalogTimeSeries::createFromStorage(AnalogDataStorageWrapper(col_storage), time_storage);
    auto slice = AnalogTimeSeries::createView(ch1, TimeFrameIndex{10}, TimeFrameIndex{30});
    REQUIRE(slice->getNumSamples() == 21);
    CHECK(slice->getAnalogTimeSeries()[0] == Catch::Approx(100.0f));

    // Mutate underlying TensorData by appending rows (triggers Armadillo matrix reallocation!)
    std::vector<float> new_row{1.0f, 999.0f, 2.0f, 3.0f};
    for (int i = 0; i < 32; ++i) {
        tensor->appendRow(new_row);
    }
    REQUIRE(tensor->numRows() == kRows + 32);

    // Channel view and its trial slice must stay valid snapshots (no ASan heap-use-after-free)
    CHECK(ch1->getNumSamples() == kRows);
    CHECK(ch1->getAnalogTimeSeries().size() == kRows);
    CHECK(ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));
    CHECK(slice->getAnalogTimeSeries()[0] == Catch::Approx(100.0f));
    CHECK(slice->getAnalogTimeSeries()[20] == Catch::Approx(300.0f));
}

TEST_CASE("CoW Phase 3b: TimeFrameIndex TensorData upsertRows keeps TensorColumnAnalogStorage snapshot alive and fixed-size",
          "[cow][phase3b][TensorData][upsertRows]") {
    constexpr std::size_t kRows = 64;
    constexpr std::size_t kCols = 4;
    auto tf = makeIdentityTimeFrame(256);
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);

    std::vector<float> flat(kRows * kCols, 0.0f);
    for (std::size_t r = 0; r < kRows; ++r) {
        flat[r * kCols + 1] = static_cast<float>(r) * 10.0f;
    }

    auto tensor = std::make_shared<TensorData>(
            TensorData::createTimeSeries2D(flat, kRows, kCols, time_storage, tf));

    auto col_storage = TensorColumnAnalogStorage(tensor, 1);
    auto ch1 = AnalogTimeSeries::createFromStorage(AnalogDataStorageWrapper(col_storage), time_storage);
    auto slice = AnalogTimeSeries::createView(ch1, TimeFrameIndex{10}, TimeFrameIndex{30});
    REQUIRE(ch1->getNumSamples() == kRows);
    REQUIRE(slice->getNumSamples() == 21);
    CHECK(slice->getAnalogTimeSeries()[0] == Catch::Approx(100.0f));

    // Upsert overwrites frame 10 AND appends 20 new frames (replaces _storage in place!)
    std::vector<std::pair<int, std::vector<float>>> frame_rows;
    frame_rows.emplace_back(10, std::vector<float>{0.0f, -999.0f, 0.0f, 0.0f});
    for (int f = static_cast<int>(kRows); std::cmp_less(f, kRows + 20); ++f) {
        frame_rows.emplace_back(f, std::vector<float>{1.0f, 777.0f, 2.0f, 3.0f});
    }
    tensor->upsertRows(frame_rows, tf);
    REQUIRE(tensor->numRows() == kRows + 20);

    // Live column view and its trial slice must keep old storage alive AND keep frozen size kRows
    CHECK(ch1->getNumSamples() == kRows);
    CHECK(ch1->getAnalogTimeSeries().size() == kRows);
    CHECK(ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));
    CHECK(ch1->getAnalogTimeSeries()[kRows - 1] == Catch::Approx(static_cast<float>(kRows - 1) * 10.0f));
    CHECK(slice->getAnalogTimeSeries()[0] == Catch::Approx(100.0f));
    CHECK(slice->getAnalogTimeSeries()[20] == Catch::Approx(300.0f));
}

TEST_CASE("CoW Phase 3b: TensorData setRow and toArmadillo shallow-copy column views stay isolated snapshots",
          "[cow][phase3b][TensorData][setRow]") {
    constexpr std::size_t kRows = 64;
    constexpr std::size_t kCols = 4;
    std::vector<float> flat(kRows * kCols, 0.0f);
    for (std::size_t r = 0; r < kRows; ++r) {
        flat[r * kCols + 1] = static_cast<float>(r) * 10.0f;
    }

    auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);

    // Direct column view (TensorColumnViews pattern)
    auto direct_ch1 = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
    auto direct_slice = AnalogTimeSeries::createView(direct_ch1, TimeFrameIndex{10}, TimeFrameIndex{20});

    // Shallow-copy column view (exact TensorToAnalog.cpp pattern: std::make_shared<TensorData>(input.toArmadillo()))
    auto shallow_tensor = std::make_shared<TensorData>(tensor->toArmadillo());
    auto shallow_ch1 = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(TensorColumnAnalogStorage(shallow_tensor, 1)), time_storage);

    REQUIRE(direct_ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));
    REQUIRE(shallow_ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));

    // In-place setRow on source tensor must detach storage rather than mutating live views
    std::vector<float> const modified_row{1.0f, -555.0f, 2.0f, 3.0f};
    tensor->setRow(10, modified_row);

    CHECK(tensor->at(std::array<std::size_t, 2>{10, 1}) == Catch::Approx(-555.0f));
    CHECK(direct_ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));
    CHECK(direct_slice->getAnalogTimeSeries()[0] == Catch::Approx(100.0f));
    CHECK(shallow_ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));
}

TEST_CASE("CoW Phase 3b: TensorData insertRow, DenseTensorStorage, version(), pointer identity, and worker-thread handoff",
          "[cow][phase3b][TensorData]") {
    constexpr std::size_t kRows = 64;
    constexpr std::size_t kCols = 4;
    std::vector<float> flat(kRows * kCols, 0.0f);
    for (std::size_t r = 0; r < kRows; ++r) {
        flat[r * kCols + 1] = static_cast<float>(r) * 10.0f;
    }

    SECTION("insertRow detaches cleanly and preserves live column view snapshot") {
        auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
        auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);
        auto ch1 = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
        REQUIRE(tensor->isStorageShared());

        std::vector<float> const inserted{0.0f, -123.0f, 0.0f, 0.0f};
        tensor->insertRow(0, inserted);

        CHECK(tensor->numRows() == kRows + 1);
        CHECK(tensor->at(std::array<std::size_t, 2>{0, 1}) == Catch::Approx(-123.0f));
        CHECK_FALSE(tensor->isStorageShared());
        CHECK(ch1->getNumSamples() == kRows);
        CHECK(ch1->getAnalogTimeSeries()[0] == Catch::Approx(0.0f));
        CHECK(ch1->getAnalogTimeSeries()[10] == Catch::Approx(100.0f));
    }

    SECTION("DenseTensorStorage column view stays an isolated snapshot on setRow") {
        auto tf = makeIdentityTimeFrame(static_cast<int>(kRows));
        auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);
        DenseTensorStorage dense_storage(flat, {kRows, kCols});
        auto tensor = std::make_shared<TensorData>(TensorData::createTimeSeries2DFromStorage(
                TensorStorageWrapper(std::move(dense_storage)), time_storage, tf));

        auto ch1 = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
        REQUIRE(tensor->isStorageShared());
        REQUIRE(ch1->getAtTime(TimeFrameIndex{10}).value_or(0.0f) == Catch::Approx(100.0f));

        std::vector<float> const modified{0.0f, -888.0f, 0.0f, 0.0f};
        tensor->setRow(10, modified);

        CHECK(tensor->at(std::array<std::size_t, 2>{10, 1}) == Catch::Approx(-888.0f));
        CHECK(ch1->getNumSamples() == kRows);
        CHECK(ch1->getAtTime(TimeFrameIndex{10}).value_or(0.0f) == Catch::Approx(100.0f));
    }

    SECTION("Unshared and post-view-destruction setRow mutate in place without reallocating") {
        auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
        auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);
        float const * const initial_ptr = tensor->asArmadilloMatrix().colptr(1);
        REQUIRE_FALSE(tensor->isStorageShared());

        std::vector<float> const row_a{0.0f, 42.0f, 0.0f, 0.0f};
        tensor->setRow(5, row_a);
        CHECK(tensor->asArmadilloMatrix().colptr(1) == initial_ptr);

        {
            auto ch1 = AnalogTimeSeries::createFromStorage(
                    AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
            REQUIRE(tensor->isStorageShared());
            // Invalid row width must throw WITHOUT detaching storage
            std::vector<float> const bad_row{1.0f, 2.0f};
            CHECK_THROWS_AS(tensor->setRow(5, bad_row), std::invalid_argument);
            CHECK(tensor->isStorageShared());
            CHECK(tensor->asArmadilloMatrix().colptr(1) == initial_ptr);
        }

        // View destroyed -> unshared again -> setRow stays in place!
        REQUIRE_FALSE(tensor->isStorageShared());
        std::vector<float> const row_b{0.0f, 84.0f, 0.0f, 0.0f};
        tensor->setRow(6, row_b);
        CHECK(tensor->asArmadilloMatrix().colptr(1) == initial_ptr);
    }

    SECTION("version() starts at 1 and increments monotonically on mutations") {
        auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
        CHECK(tensor->version() == 1U);

        std::vector<float> const valid_row{1.0f, 2.0f, 3.0f, 4.0f};
        std::vector<float> const bad_row{1.0f};
        CHECK_THROWS_AS(tensor->setRow(0, bad_row), std::invalid_argument);
        CHECK(tensor->version() == 1U);

        tensor->setRow(0, valid_row);
        CHECK(tensor->version() == 2U);
        tensor->appendRow(valid_row);
        CHECK(tensor->version() == 3U);
        tensor->insertRow(0, valid_row);
        CHECK(tensor->version() == 4U);

        auto tf = makeIdentityTimeFrame(256);
        tensor->upsertRows({{0, valid_row}}, tf);
        CHECK(tensor->version() == 5U);

        tensor->setColumnNames({"c0", "c1", "c2", "c3"});
        CHECK(tensor->version() == 6U);
    }

    SECTION("Worker-thread snapshot handoff of column views while main thread mutates TensorData") {
        auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
        auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);

        auto ch1 = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
        auto slice = AnalogTimeSeries::createView(ch1, TimeFrameIndex{10}, TimeFrameIndex{50});

        double expected_sum = 0.0;
        for (float const v: slice->getAnalogTimeSeries()) {
            expected_sum += static_cast<double>(v);
        }

        std::atomic<bool> start{false};
        std::atomic<bool> ok{true};
        std::thread worker([&] {
            while (!start.load(std::memory_order_acquire)) {}
            for (int iter = 0; iter < 100; ++iter) {
                double sum = 0.0;
                for (float const v: slice->getAnalogTimeSeries()) {
                    sum += static_cast<double>(v);
                }
                if (sum != expected_sum) {
                    ok.store(false, std::memory_order_relaxed);
                    break;
                }
            }
        });

        start.store(true, std::memory_order_release);
        std::vector<float> const new_row{1.0f, -999.0f, 2.0f, 3.0f};
        for (std::size_t i = 0; i < 32; ++i) {
            tensor->setRow(i, new_row);
            tensor->appendRow(new_row);
        }
        worker.join();

        CHECK(ok.load());
        CHECK(ch1->getNumSamples() == kRows);
        CHECK(slice->getNumSamples() == 41);
    }
}

// =============================================================================
// Phase 5: GatherResult Alignment Snapshot Coherence (Spike-Sorting Workflow)
// =============================================================================

TEST_CASE("CoW Phase 5: GatherResult alignment_points snapshot stays in sync when spikes are deleted",
          "[cow][phase5][GatherResult]") {
    auto tf = makeIdentityTimeFrame(20000);
    EntityRegistry registry;

    // 10 spikes at timestamps 1000..10000 (EntityIds 1..10 != timestamps)
    auto spikes = std::make_shared<DigitalEventSeries>();
    spikes->setTimeFrame(tf);
    spikes->setIdentityContext("probe_spikes", &registry);
    for (int i = 1; i <= 10; ++i) {
        spikes->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 1000)});
    }

    // Channel 1 analog waveform
    std::vector<float> ch1_samples(12000, 0.0f);
    for (std::size_t i = 0; i < ch1_samples.size(); ++i) {
        ch1_samples[i] = static_cast<float>(i);
    }
    auto ch1 = std::make_shared<AnalogTimeSeries>(std::move(ch1_samples), 12000);
    ch1->setTimeFrame(tf);

    // Build gather windows around each spike
    std::vector<TimeFrameInterval> win_vec;
    win_vec.reserve(10);
    for (int i = 1; i <= 10; ++i) {
        win_vec.push_back(TimeFrameInterval{TimeFrameIndex{i * 1000 - 50}, TimeFrameIndex{i * 1000 + 50}});
    }
    auto windows = std::make_shared<DigitalIntervalSeries>(win_vec);
    windows->setTimeFrame(tf);

    auto gathered = gather(ch1, windows, std::shared_ptr<DigitalEventSeries const>(spikes));
    REQUIRE(gathered.size() == 10);
    REQUIRE(gathered.alignmentPoints() != nullptr);
    REQUIRE(gathered.alignmentPoints()->size() == 10);

    EntityId const noise_id_0 = spikes->view()[0].id();
    EntityId const noise_id_1 = spikes->view()[1].id();
    REQUIRE(noise_id_0.id != 1000);// Guard against accidental EntityId == timestamp collision

    // User deletes 2 noise spikes from owning DigitalEventSeries
    REQUIRE(spikes->deleteByEntityIdsWithReceipt({noise_id_0, noise_id_1}, NotifyObservers::No).removed_count == 2);
    REQUIRE(spikes->size() == 8);

    // Held GatherResult must keep _alignment_points frozen at size 10 matching _views.size()!
    REQUIRE(gathered.size() == 10);
    REQUIRE(gathered.alignmentPoints()->size() == 10);
    CHECK(gathered.alignmentPoints()->getStoredEntityId(0) == noise_id_0);
    CHECK(gathered.alignmentPoints()->getStoredEntityId(1) == noise_id_1);
}

TEST_CASE("CoW Phase 5: GatherResult with view-backed alignment subset survives root mutations",
          "[cow][phase5][GatherResult][view-alignment]") {
    auto tf = makeIdentityTimeFrame(120000);
    EntityRegistry registry;

    // 100 alignment events at timestamps 1000..100000 (EntityIds 1..100 != timestamps)
    auto all_events = std::make_shared<DigitalEventSeries>();
    all_events->setTimeFrame(tf);
    all_events->setIdentityContext("all_align_events", &registry);
    for (int i = 1; i <= 100; ++i) {
        all_events->addEvent(TimeFrameIndex{static_cast<int64_t>(i * 1000)});
    }
    REQUIRE(all_events->size() == 100);

    std::vector<float> ch1_samples(110000, 0.0f);
    for (std::size_t i = 0; i < ch1_samples.size(); ++i) {
        ch1_samples[i] = static_cast<float>(i);
    }
    auto ch1 = std::make_shared<AnalogTimeSeries>(std::move(ch1_samples), 110000);
    ch1->setTimeFrame(tf);

    SECTION("Contiguous time-range view subset (10 of 100 events) survives deletes in root") {
        // Subset of 10 events: timestamps 41000..50000 (indices 40..49)
        auto subset_10 = DigitalEventSeries::createView(
                all_events, TimeFrameIndex{41000}, TimeFrameIndex{50000});
        REQUIRE(subset_10->isView());
        REQUIRE(subset_10->size() == 10);

        std::vector<EntityId> expected_ids;
        std::vector<TimeFrameInterval> win_vec;
        for (auto const & ev: subset_10->view()) {
            expected_ids.push_back(ev.id());
            auto const t = ev.time().getValue();
            win_vec.push_back(TimeFrameInterval{TimeFrameIndex{t - 50}, TimeFrameIndex{t + 50}});
        }
        auto windows = std::make_shared<DigitalIntervalSeries>(win_vec);
        windows->setTimeFrame(tf);

        auto gathered = gather(ch1, windows, std::shared_ptr<DigitalEventSeries const>(subset_10));
        REQUIRE(gathered.size() == 10);
        REQUIRE(gathered.alignmentPoints() != nullptr);
        REQUIRE(gathered.alignmentPoints()->size() == 10);

        // Delete events in root BEFORE subset (1000..10000), INSIDE subset (41000, 45000), and AFTER (95000)
        for (int i = 1; i <= 10; ++i) {
            REQUIRE(all_events->removeEvent(TimeFrameIndex{static_cast<int64_t>(i) * 1000}));
        }
        REQUIRE(all_events->deleteByEntityIdsWithReceipt({expected_ids[0], expected_ids[4]}, NotifyObservers::No).removed_count == 2);
        REQUIRE(all_events->removeEvent(TimeFrameIndex{95000}));
        REQUIRE(all_events->size() == 87);

        // Both subset_10 and gathered._alignment_points must stay frozen at exact 10 original events + EntityIds
        REQUIRE(subset_10->size() == 10);
        REQUIRE(gathered.size() == 10);
        REQUIRE(gathered.alignmentPoints()->size() == 10);
        for (std::size_t i = 0; i < 10; ++i) {
            CHECK(gathered.alignmentTimeAt(i) == ClockTicks{static_cast<std::int64_t>((41 + i) * 1000)});
            CHECK(gathered.alignmentPoints()->getStoredEntityId(i) == expected_ids[i]);
        }
    }

    SECTION("Sparse EntityId-filtered view subset (10 of 100 events) survives deletes and clear in root") {
        // Pick every 10th event (indices 4, 14, 24, ..., 94 -> timestamps 5000, 15000, ..., 95000)
        std::unordered_set<EntityId> filter_ids;
        std::vector<EntityId> expected_ids;
        std::vector<ClockTicks> expected_times;
        for (std::size_t idx = 4; idx < 100; idx += 10) {
            EntityId const eid = all_events->getStoredEntityId(idx);
            filter_ids.insert(eid);
            expected_ids.push_back(eid);
            expected_times.push_back(all_events->view()[idx].time());
        }
        REQUIRE(expected_ids.size() == 10);

        auto subset_10 = DigitalEventSeries::createView(all_events, filter_ids);
        REQUIRE(subset_10->isView());
        REQUIRE(subset_10->size() == 10);

        std::vector<TimeFrameInterval> win_vec;
        win_vec.reserve(expected_times.size());
        for (auto const t: expected_times) {
            win_vec.push_back(TimeFrameInterval{
                    TimeFrameIndex{t.getValue() - 50}, TimeFrameIndex{t.getValue() + 50}});
        }
        auto windows = std::make_shared<DigitalIntervalSeries>(win_vec);
        windows->setTimeFrame(tf);

        auto gathered = gather(ch1, windows, std::shared_ptr<DigitalEventSeries const>(subset_10));
        REQUIRE(gathered.size() == 10);
        REQUIRE(gathered.alignmentPoints()->size() == 10);

        // Delete several root events, then clear root entirely
        REQUIRE(all_events->deleteByEntityIdsWithReceipt({expected_ids[0], expected_ids[5]}, NotifyObservers::No).removed_count == 2);
        all_events->clear();
        REQUIRE(all_events->size() == 0);

        // Sparse view subset and GatherResult must stay frozen and intact
        REQUIRE(subset_10->size() == 10);
        REQUIRE(gathered.size() == 10);
        REQUIRE(gathered.alignmentPoints()->size() == 10);
        for (std::size_t i = 0; i < 10; ++i) {
            CHECK(gathered.alignmentTimeAt(i) == expected_times[i]);
            CHECK(gathered.alignmentPoints()->getStoredEntityId(i) == expected_ids[i]);
        }
    }
}

TEST_CASE("CoW Phase 5: EntityRegistry rebindOwners and markDeleted integrate with DigitalEventSeries",
          "[cow][phase5][EntityRegistry]") {
    auto tf = makeIdentityTimeFrame(20000);
    EntityRegistry registry;

    auto source = std::make_shared<DigitalEventSeries>();
    source->setTimeFrame(tf);
    source->setIdentityContext("spikes_all", &registry);

    auto cluster_b = std::make_shared<DigitalEventSeries>();
    cluster_b->setTimeFrame(tf);
    cluster_b->setIdentityContext("spikes_cluster_b", &registry);

    source->addEvent(TimeFrameIndex{1000});
    source->addEvent(TimeFrameIndex{2000});
    source->addEvent(TimeFrameIndex{3000});

    EntityId const id_1000 = source->getStoredEntityId(0);
    EntityId const id_2000 = source->getStoredEntityId(1);
    EntityId const id_3000 = source->getStoredEntityId(2);
    REQUIRE(registry.isAlive(id_1000));
    REQUIRE(registry.isAlive(id_2000));
    REQUIRE(registry.isAlive(id_3000));
    REQUIRE_FALSE(registry.isAlive(EntityId{999999}));

    // Move id_2000 from spikes_all to spikes_cluster_b
    REQUIRE(source->moveByEntityIdsWithReceipt(*cluster_b, {id_2000}, NotifyObservers::No).moved_count == 1);
    CHECK(registry.isAlive(id_2000));
    auto const moved_own = registry.findLiveOwnership(id_2000);
    REQUIRE(moved_own.has_value());
    if (moved_own.has_value()) {
        CHECK(moved_own->owner_container_id == cluster_b->containerId());
        CHECK(moved_own->owner_key_id == registry.findInternedKeyId("spikes_cluster_b"));
    }
    CHECK_FALSE(source->findTimeByEntityId(id_2000).has_value());
    CHECK(cluster_b->findTimeByEntityId(id_2000) == TimeFrameIndex{2000});

    // Delete id_1000 from spikes_all -> tombstoned, zero-alloc historical record preserved, no resurrection
    REQUIRE(source->deleteByEntityIdsWithReceipt({id_1000}, NotifyObservers::No).removed_count == 1);
    CHECK_FALSE(registry.isAlive(id_1000));
    CHECK_FALSE(registry.findLiveOwnership(id_1000).has_value());
    CHECK_FALSE(source->findTimeByEntityId(id_1000).has_value());
    auto const deleted_hist = registry.getHistorical(id_1000);
    REQUIRE(deleted_hist.has_value());
    if (deleted_hist.has_value()) {
        CHECK_FALSE(deleted_hist->is_alive);
        CHECK(deleted_hist->current_owner_key_id == registry.findInternedKeyId("spikes_all"));
        CHECK_FALSE(deleted_hist->time_entity_frame.has_value());
    }

    // Adding a new event at t=1000 allocates a fresh EntityId rather than resurrecting id_1000
    source->addEvent(TimeFrameIndex{1000});
    EntityId const new_id_1000 = source->getStoredEntityId(0);
    CHECK(new_id_1000 != id_1000);
    CHECK(registry.isAlive(new_id_1000));
    CHECK_FALSE(registry.isAlive(id_1000));
}

TEST_CASE("CoW Phase 5: createFullView() snapshots owning, view, and lazy event/interval series",
          "[cow][phase5][createFullView]") {
    auto tf = makeIdentityTimeFrame(10000);
    EntityRegistry registry;

    SECTION("DigitalEventSeries::createFullView") {
        auto events = std::make_shared<DigitalEventSeries>();
        events->setTimeFrame(tf);
        events->setIdentityContext("full_view_events", &registry);
        events->addEvent(TimeFrameIndex{1000});
        events->addEvent(TimeFrameIndex{2000});
        events->addEvent(TimeFrameIndex{3000});

        auto full_snap = DigitalEventSeries::createFullView(events);
        REQUIRE(full_snap != nullptr);
        CHECK(full_snap->isView());
        CHECK(full_snap->size() == 3);

        // Passing an existing view returns the exact same shared_ptr (0 allocations)
        auto same_snap = DigitalEventSeries::createFullView(full_snap);
        CHECK(same_snap.get() == full_snap.get());

        // Mutating/clearing source leaves snapshot intact
        events->clear();
        REQUIRE(events->size() == 0);
        CHECK(full_snap->size() == 3);
        CHECK(full_snap->view()[1].time() == ClockTicks{2000});

        // Lazy event series materializes into an independent snapshot
        std::vector<EventWithId> lazy_src{
                EventWithId{TimeFrameIndex{500}, EntityId{41}},
                EventWithId{TimeFrameIndex{600}, EntityId{42}}};
        auto lazy_view = std::views::all(lazy_src);
        auto lazy_series = DigitalEventSeries::createFromView(lazy_view, lazy_src.size(), tf);
        REQUIRE(lazy_series->isLazy());
        auto lazy_snap = DigitalEventSeries::createFullView(lazy_series);
        REQUIRE(lazy_snap != nullptr);
        CHECK_FALSE(lazy_snap->isLazy());
        REQUIRE(lazy_snap->size() == 2);
        CHECK(lazy_snap->getStoredEntityId(0) == EntityId{41});
        CHECK(lazy_snap->getStoredEntityId(1) == EntityId{42});
    }

    SECTION("DigitalIntervalSeries::createFullView") {
        auto intervals = std::make_shared<DigitalIntervalSeries>();
        intervals->setTimeFrame(tf);
        intervals->setIdentityContext("full_view_intervals", &registry);
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{400}});

        auto full_snap = DigitalIntervalSeries::createFullView(intervals);
        REQUIRE(full_snap != nullptr);
        CHECK(full_snap->isView());
        CHECK(full_snap->size() == 2);

        // Passing an existing view returns the exact same shared_ptr
        auto same_snap = DigitalIntervalSeries::createFullView(full_snap);
        CHECK(same_snap.get() == full_snap.get());

        // Mutating source via merge leaves full snapshot intact
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{150}, TimeFrameIndex{350}});
        REQUIRE(intervals->size() == 1);
        CHECK(full_snap->size() == 2);
        CHECK(full_snap->getStoredInterval(0).end == TimeFrameIndex{200});
    }
}

TEST_CASE("CoW Phase 5: GatherResult alignmentEntityIdAt, reorder(), isStale(), and spike-sorting delete/move",
          "[cow][phase5][GatherResult]") {
    auto tf = makeIdentityTimeFrame(20000);
    EntityRegistry registry;

    auto spikes = std::make_shared<DigitalEventSeries>();
    spikes->setTimeFrame(tf);
    spikes->setIdentityContext("probe_spikes_e2e", &registry);
    for (std::int64_t i = 1; i <= 10; ++i) {
        spikes->addEvent(TimeFrameIndex{i * 1000});
    }

    auto cluster_b = std::make_shared<DigitalEventSeries>();
    cluster_b->setTimeFrame(tf);
    cluster_b->setIdentityContext("probe_cluster_b", &registry);

    std::vector<float> ch1_samples(12000, 0.0f);
    for (std::size_t i = 0; i < ch1_samples.size(); ++i) {
        ch1_samples[i] = static_cast<float>(i);
    }
    auto ch1 = std::make_shared<AnalogTimeSeries>(std::move(ch1_samples), 12000);
    ch1->setTimeFrame(tf);

    std::vector<TimeFrameInterval> win_vec;
    win_vec.reserve(10);
    for (std::int64_t i = 1; i <= 10; ++i) {
        win_vec.push_back(TimeFrameInterval{TimeFrameIndex{i * 1000 - 50}, TimeFrameIndex{i * 1000 + 50}});
    }
    auto windows = std::make_shared<DigitalIntervalSeries>(win_vec);
    windows->setTimeFrame(tf);
    windows->setIdentityContext("probe_windows", &registry);
    windows->rebuildAllEntityIds();

    auto gathered = gather(ch1, windows, std::shared_ptr<DigitalEventSeries const>(spikes));
    REQUIRE(gathered.size() == 10);
    CHECK_FALSE(gathered.isStale());

    // Capture real EntityIds (distinct from timestamps 1000..10000)
    std::vector<EntityId> real_ids;
    real_ids.reserve(10);
    for (std::size_t i = 0; i < 10; ++i) {
        auto const eid = gathered.alignmentEntityIdAt(i);
        REQUIRE(eid.has_value());
        if (eid.has_value()) {
            CHECK(eid->id != static_cast<std::uint64_t>((i + 1) * 1000));
            CHECK(*eid == spikes->getStoredEntityId(i));
            real_ids.push_back(*eid);
        }
    }
    REQUIRE(real_ids.size() == 10);

    // Reorder in reverse and verify alignmentEntityIdAt & alignmentTimeAt follow display order
    std::vector<std::size_t> const reverse_order{9, 8, 7, 6, 5, 4, 3, 2, 1, 0};
    auto reordered = gathered.reorder(reverse_order);
    CHECK_FALSE(reordered.isStale());
    REQUIRE(reordered.alignmentEntityIdAt(0).has_value());
    CHECK(reordered.alignmentEntityIdAt(0) == real_ids[9]);
    CHECK(reordered.alignmentTimeAt(0) == ClockTicks{10000});
    CHECK(reordered.alignmentEntityIdAt(9) == real_ids[0]);
    CHECK(reordered.alignmentTimeAt(9) == ClockTicks{1000});

    // Spike-sorting workflow: delete trials 0 & 3 as noise, move trials 1 & 2 to cluster_b
    REQUIRE(spikes->deleteByEntityIdsWithReceipt({real_ids[0], real_ids[3]}, NotifyObservers::No).removed_count == 2);
    REQUIRE(spikes->moveByEntityIdsWithReceipt(*cluster_b, {real_ids[1], real_ids[2]}, NotifyObservers::No).moved_count == 2);
    REQUIRE(spikes->size() == 6);
    REQUIRE(cluster_b->size() == 2);

    // Held GatherResult and its reordered view stay frozen at size 10 AND report isStale() == true
    CHECK(gathered.isStale());
    CHECK(reordered.isStale());
    CHECK(gathered.alignmentPoints()->size() == 10);
    CHECK(gathered.alignmentEntityIdAt(0) == real_ids[0]);
    CHECK(reordered.alignmentEntityIdAt(9) == real_ids[0]);

    // EntityRegistry reflects deletions and data_key rebind
    CHECK_FALSE(registry.isAlive(real_ids[0]));
    CHECK_FALSE(registry.isAlive(real_ids[3]));
    CHECK(registry.isAlive(real_ids[1]));
    CHECK(registry.findLiveOwnerKeyId(real_ids[1]) == registry.findInternedKeyId("probe_cluster_b"));

    // Interval-only gather (no companion alignment_points) falls back to window EntityId
    auto iv_gathered = gather(ch1, windows);
    REQUIRE(iv_gathered.size() == 10);
    CHECK_FALSE(iv_gathered.isStale());
    REQUIRE(iv_gathered.alignmentEntityIdAt(0).has_value());
    CHECK(iv_gathered.alignmentEntityIdAt(0) == windows->getStoredEntityId(0));

    // Mutating windows marks iv_gathered stale while keeping frozen snapshot size 10
    windows->removeInterval(win_vec[0]);
    CHECK(iv_gathered.isStale());
    CHECK(iv_gathered.windows()->size() == 10);
}

// =============================================================================
// Phase 6 (Step 3.2b): RaggedTimeSeries (PointData / LineData / MaskData) CoW Views
// =============================================================================

TEST_CASE("CoW Step 3.2b: PointData, LineData, and MaskData views remain frozen across all parent mutations",
          "[cow][step3_2b][RaggedTimeSeries]") {
    auto tf = makeIdentityTimeFrame(10000);
    std::vector<int> alt_times(10000);
    for (int i = 0; i < 10000; ++i) {
        alt_times[static_cast<std::size_t>(i)] = i * 2;
    }
    auto alt_tf = std::make_shared<TimeFrame>(std::move(alt_times));
    EntityRegistry registry;

    SECTION("PointData contiguous range, EntityId subset, nested view-of-view, full view, and withTimeFrame") {
        auto pts = std::make_shared<PointData>();
        pts->setTimeFrame(tf);
        pts->setImageSize(ImageSize{.width = 100, .height = 200});
        pts->setIdentityContext("cow_points_root", &registry);

        std::vector<EntityId> all_ids;
        // 10 timestamps (100..1000), 2 points per timestamp = 20 points
        for (int f = 1; f <= 10; ++f) {
            ClockTicks const t{static_cast<std::int64_t>(f * 100)};
            all_ids.push_back(pts->addAtTime(
                    t, Point2D<float>{static_cast<float>(f * 10), 1.0f}, NotifyObservers::No));
            all_ids.push_back(pts->addAtTime(
                    t, Point2D<float>{static_cast<float>(f * 10), 2.0f}, NotifyObservers::No));
        }
        REQUIRE(pts->getTotalEntryCount() == 20);
        REQUIRE_FALSE(pts->isView());
        REQUIRE_FALSE(pts->isStorageShared());

        auto range_view = PointData::createView(pts, TimeFrameIndex{300}, TimeFrameIndex{700});
        REQUIRE(range_view != nullptr);
        CHECK(range_view->isView());
        CHECK_FALSE(range_view->isStorageContiguous());
        CHECK(range_view->containerId() == EntityId{0});
        CHECK(range_view->version() == 1U);
        CHECK(range_view->getTotalEntryCount() == 10);
        CHECK(range_view->getTimeCount() == 5);
        CHECK(pts->isStorageShared());

        // Nested view-of-a-view where intermediate view1 is destroyed immediately
        std::shared_ptr<PointData> nested_view;
        {
            auto view1 = PointData::createView(pts, TimeFrameIndex{200}, TimeFrameIndex{900});
            nested_view = PointData::createView(view1, TimeFrameIndex{400}, TimeFrameIndex{600});
        }
        REQUIRE(nested_view->getTotalEntryCount() == 6);
        CHECK(nested_view->getTimeCount() == 3);

        // Sparse EntityId-subset view & nested EntityId-from-range view
        std::unordered_set<EntityId> const subset_ids{all_ids[0], all_ids[9], all_ids[19]};
        auto eid_view = PointData::createView(pts, subset_ids);
        REQUIRE(eid_view->getTotalEntryCount() == 3);
        auto nested_eid_view = PointData::createView(range_view, subset_ids);
        REQUIRE(nested_eid_view->getTotalEntryCount() == 1);// Only all_ids[9] (t=500) lies inside [300, 700]
        CHECK(nested_eid_view->findTimeByEntityId(all_ids[9]) == TimeFrameIndex{500});

        // Full view & withTimeFrame overlay view
        auto full_view = PointData::createFullView(pts);
        REQUIRE(full_view->getTotalEntryCount() == 20);
        CHECK(PointData::createFullView(full_view).get() == full_view.get());

        auto tf_view = PointData::withTimeFrame(pts, alt_tf);
        REQUIRE(tf_view->isView());
        CHECK(tf_view->getTimeFrame() == alt_tf);
        CHECK(tf_view->containerId() == EntityId{0});
        CHECK(tf_view->getTotalEntryCount() == 20);

        // No-op mutations must NOT detach shared storage
        Point2D<float> const * const shared_data_ptr = pts->getStorageCache().data_ptr;
        std::uint32_t const ver_before_noops = pts->version();
        CHECK_FALSE(pts->clearByEntityId(EntityId{999999}, NotifyObservers::No));
        CHECK(pts->clearByEntityIdsWithReceipt({EntityId{999999}}, NotifyObservers::No).removed_count == 0);
        CHECK_FALSE(pts->clearAtTime(ClockTicks{9999}, NotifyObservers::No));
        CHECK_FALSE(pts->getMutableData(EntityId{999999}, NotifyObservers::No).has_value());
        PointData other_pts;
        CHECK(pts->moveByEntityIdsWithReceipt(other_pts, {EntityId{999999}}, NotifyObservers::No).moved_count == 0);
        pts->changeImageSize(ImageSize{.width = 100, .height = 200});
        CHECK(pts->version() == ver_before_noops);
        CHECK(pts->isStorageShared());
        CHECK(pts->getStorageCache().data_ptr == shared_data_ptr);

        // Read-only view must reject every mutation with std::runtime_error without registry side effects
        std::size_t const entity_count_before = registry.slotCount();
        CHECK_THROWS_AS(range_view->addAtTime(ClockTicks{300}, Point2D<float>{9.0f, 9.0f}, NotifyObservers::No),
                        std::runtime_error);
        CHECK_THROWS_AS(range_view->addEntryAtTime(TimeFrameIndex{300}, Point2D<float>{9.0f, 9.0f}, EntityId{0},
                                                   NotifyObservers::No),
                        std::runtime_error);
        CHECK_THROWS_AS(range_view->clearByEntityId(all_ids[5], NotifyObservers::No), std::runtime_error);
        CHECK_THROWS_AS((void) range_view->clearByEntityIdsWithReceipt({all_ids[5]}, NotifyObservers::No),
                        std::runtime_error);
        CHECK_THROWS_AS(range_view->clearAtTime(ClockTicks{300}, NotifyObservers::No),
                        std::runtime_error);
        CHECK_THROWS_AS(range_view->clearAll(NotifyObservers::No), std::runtime_error);
        CHECK_THROWS_AS((void) range_view->getMutableData(all_ids[5], NotifyObservers::No), std::runtime_error);
        CHECK_THROWS_AS(range_view->changeImageSize(ImageSize{.width = 200, .height = 400}), std::runtime_error);
        CHECK_THROWS_AS((void) range_view->moveByEntityIdsWithReceipt(other_pts, {all_ids[5]}, NotifyObservers::No),
                        std::runtime_error);
        CHECK_THROWS_AS((void) pts->moveByEntityIdsWithReceipt(*range_view, {all_ids[5]}, NotifyObservers::No),
                        std::runtime_error);
        CHECK(registry.slotCount() == entity_count_before);

        // Mutate parent across getMutableData, changeImageSize, deletes, reallocating inserts, move, rebuild, clearAll
        {
            auto mod = pts->getMutableData(all_ids[8], NotifyObservers::No);// t=500 first point
            REQUIRE(mod.has_value());
            if (mod.has_value()) {
                (*mod)->x = -777.0f;
            }
            // _cached_storage must ALREADY point to the detached buffer even while DataModifier is in scope!
            CHECK_FALSE(pts->isStorageShared());
            CHECK(pts->getStorageCache().data_ptr != shared_data_ptr);
        }
        auto const pt8_root = pts->getDataByEntityId(all_ids[8]);
        auto const pt8_view = range_view->getDataByEntityId(all_ids[8]);
        REQUIRE(pt8_root.has_value());
        REQUIRE(pt8_view.has_value());
        if (pt8_root.has_value() && pt8_view.has_value()) {
            CHECK(pt8_root->get().x == Catch::Approx(-777.0f));
            CHECK(pt8_view->get().x == Catch::Approx(50.0f));
        }

        pts->changeImageSize(ImageSize{.width = 200, .height = 400});
        auto const pt9_root = pts->getDataByEntityId(all_ids[9]);
        auto const pt9_view = range_view->getDataByEntityId(all_ids[9]);
        REQUIRE(pt9_root.has_value());
        REQUIRE(pt9_view.has_value());
        if (pt9_root.has_value() && pt9_view.has_value()) {
            CHECK(pt9_root->get().x == Catch::Approx(100.0f));
            CHECK(pt9_view->get().x == Catch::Approx(50.0f));
        }
        CHECK(range_view->getImageSize().width == 100);

        REQUIRE(pts->clearByEntityId(all_ids[0], NotifyObservers::No));
        REQUIRE(pts->clearAtTime(ClockTicks{500}, NotifyObservers::No));
        other_pts.setTimeFrame(tf);
        REQUIRE(pts->moveByEntityIdsWithReceipt(other_pts, {all_ids[10]}, NotifyObservers::No).moved_count == 1);
        for (int extra = 0; extra < 2000; ++extra) {
            pts->addAtTime(ClockTicks{2000 + extra}, Point2D<float>{1.0f, 1.0f}, NotifyObservers::No);
        }
        pts->rebuildAllEntityIds();
        pts->clearAll(NotifyObservers::No);
        REQUIRE(pts->getTotalEntryCount() == 0);

        // Every pinned view still sees its exact original frozen snapshot
        CHECK(range_view->getTotalEntryCount() == 10);
        CHECK(nested_view->getTotalEntryCount() == 6);
        CHECK(eid_view->getTotalEntryCount() == 3);
        CHECK(full_view->getTotalEntryCount() == 20);
        CHECK(tf_view->getTotalEntryCount() == 20);
        CHECK(range_view->findTimeByEntityId(all_ids[8]) == TimeFrameIndex{500});
        auto const pt8_frozen = range_view->getDataByEntityId(all_ids[8]);
        auto const pt0_frozen = eid_view->getDataByEntityId(all_ids[0]);
        REQUIRE(pt8_frozen.has_value());
        REQUIRE(pt0_frozen.has_value());
        if (pt8_frozen.has_value() && pt0_frozen.has_value()) {
            CHECK(pt8_frozen->get().x == Catch::Approx(50.0f));
            CHECK(pt0_frozen->get().x == Catch::Approx(10.0f));
        }
    }

    SECTION("LineData and MaskData out-of-order block views, lazy materialization views, and image scaling") {
        // Out-of-order LineData: append t=300, then t=100, then t=200
        auto lines = std::make_shared<LineData>();
        lines->setTimeFrame(tf);
        lines->setImageSize(ImageSize{.width = 64, .height = 64});
        lines->setIdentityContext("cow_lines_ooo", &registry);
        EntityId const l_300 = lines->addAtTime(
                ClockTicks{300}, Line2D{{3.0f, 6.0f}, {3.0f, 6.0f}}, NotifyObservers::No);
        EntityId const l_100 = lines->addAtTime(
                ClockTicks{100}, Line2D{{1.0f, 2.0f}, {1.0f, 2.0f}}, NotifyObservers::No);
        EntityId const l_200 = lines->addAtTime(
                ClockTicks{200}, Line2D{{2.0f, 4.0f}, {2.0f, 4.0f}}, NotifyObservers::No);

        auto full_lines = LineData::createFullView(lines);
        // Sub-view [200, 300] over out-of-order blocks (t=200 at idx 2, t=300 at idx 0 -> discontiguous!)
        auto sub_lines = LineData::createView(full_lines, TimeFrameIndex{200}, TimeFrameIndex{300});
        REQUIRE(sub_lines->getTotalEntryCount() == 2);
        CHECK(sub_lines->findTimeByEntityId(l_200) == TimeFrameIndex{200});
        CHECK(sub_lines->findTimeByEntityId(l_300) == TimeFrameIndex{300});
        CHECK_FALSE(sub_lines->findTimeByEntityId(l_100).has_value());

        lines->changeImageSize(ImageSize{.width = 128, .height = 128});
        auto const l200_root = lines->getDataByEntityId(l_200);
        auto const l200_sub = sub_lines->getDataByEntityId(l_200);
        REQUIRE(l200_root.has_value());
        REQUIRE(l200_sub.has_value());
        if (l200_root.has_value() && l200_sub.has_value()) {
            CHECK(l200_root->get().front().x == Catch::Approx(4.0f));
            CHECK(l200_sub->get().front().x == Catch::Approx(2.0f));
        }

        // MaskData CoW detach on resize_mask + clearAll
        auto masks = std::make_shared<MaskData>();
        masks->setTimeFrame(tf);
        masks->setImageSize(ImageSize{.width = 32, .height = 32});
        masks->setIdentityContext("cow_masks_root", &registry);
        EntityId const m0 = masks->addAtTime(
                ClockTicks{50}, Mask2D{{2U, 3U}, {4U, 5U}}, NotifyObservers::No);
        EntityId const m1 = masks->addAtTime(
                ClockTicks{150}, Mask2D{{10U, 12U}}, NotifyObservers::No);

        auto mask_view = MaskData::createView(masks, TimeFrameIndex{0}, TimeFrameIndex{100});
        REQUIRE(mask_view->getTotalEntryCount() == 1);
        auto mask_tf_view = MaskData::withTimeFrame(mask_view, alt_tf);
        REQUIRE(mask_tf_view->getTotalEntryCount() == 1);
        CHECK(mask_tf_view->getTimeFrame() == alt_tf);

        masks->changeImageSize(ImageSize{.width = 64, .height = 64});
        masks->clearAll(NotifyObservers::No);
        CHECK(masks->getTotalEntryCount() == 0);
        CHECK_FALSE(registry.isAlive(m0));
        CHECK_FALSE(registry.isAlive(m1));

        // View still retains exact original Mask2D pixels
        auto const frozen_mask = mask_view->getDataByEntityId(m0);
        REQUIRE(frozen_mask.has_value());
        if (frozen_mask.has_value()) {
            REQUIRE(frozen_mask->get().size() == 2U);
            CHECK(frozen_mask->get().points()[0].x == 2U);
            CHECK(frozen_mask->get().points()[0].y == 3U);
        }
    }
}

TEST_CASE("CoW Step 3.2b: 8-thread concurrent const readers on LineData views while parent mutates and detaches",
          "[cow][step3_2b][RaggedTimeSeries][concurrency]") {
    constexpr std::size_t kFrames = 256;
    constexpr std::size_t kThreads = 8;
    auto tf = makeIdentityTimeFrame(4096);
    EntityRegistry registry;

    auto root = std::make_shared<LineData>();
    root->setTimeFrame(tf);
    root->setImageSize(ImageSize{.width = 128, .height = 128});
    root->setIdentityContext("cow_concurrent_lines", &registry);

    std::vector<EntityId> root_ids;
    root_ids.reserve(kFrames * 2);
    for (std::size_t f = 0; f < kFrames; ++f) {
        ClockTicks const t{static_cast<std::int64_t>(f * 10)};
        root_ids.push_back(root->addAtTime(
                t,
                Line2D{{static_cast<float>(f), static_cast<float>(f) + 0.5f}, {1.0f, 2.0f}},
                NotifyObservers::No));
        root_ids.push_back(root->addAtTime(
                t,
                Line2D{{static_cast<float>(f) * 2.0f, static_cast<float>(f) * 2.0f + 0.5f}, {3.0f, 4.0f}},
                NotifyObservers::No));
    }

    // Contiguous range view [200, 1800] -> frames 20..180 (161 frames, 322 lines)
    std::shared_ptr<LineData const> const contig_view =
            LineData::createView(root, TimeFrameIndex{200}, TimeFrameIndex{1800});
    REQUIRE(contig_view->getTotalEntryCount() == 322);

    // Sparse EntityId view (forces Tier 2 LazyEntityIdIndex flat-hash build under concurrent const readers!)
    std::unordered_set<EntityId> sparse_filter;
    std::vector<EntityId> expected_sparse_ids;
    for (std::size_t idx = 3; idx < root_ids.size(); idx += 7) {
        sparse_filter.insert(root_ids[idx]);
        expected_sparse_ids.push_back(root_ids[idx]);
    }
    std::shared_ptr<LineData const> const sparse_view = LineData::createView(root, sparse_filter);
    REQUIRE(sparse_view->getTotalEntryCount() == expected_sparse_ids.size());

    double expected_contig_sum = 0.0;
    for (auto const elem: contig_view->elements()) {
        expected_contig_sum += static_cast<double>(elem.data().front().x) +
                               static_cast<double>(elem.time().getValue());
    }

    std::latch start_gate(static_cast<std::ptrdiff_t>(kThreads + 1));
    std::atomic<std::size_t> failures{0};
    std::vector<std::thread> readers;
    readers.reserve(kThreads);

    for (std::size_t tid = 0; tid < kThreads; ++tid) {
        readers.emplace_back([&, tid] {
            start_gate.arrive_and_wait();
            for (int iter = 0; iter < 40; ++iter) {
                double sum = 0.0;
                for (auto const elem: contig_view->elements()) {
                    sum += static_cast<double>(elem.data().front().x) +
                           static_cast<double>(elem.time().getValue());
                }
                if (sum != expected_contig_sum) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }

                // Exercise lazy rebased timeRanges(), getStorageCache(), and findByEntityId concurrently
                auto const & cache = contig_view->getStorageCache();
                if (!cache.isValid() || cache.cache_size != 322U) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
                if (contig_view->getTimeCount() != 161U) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
                std::size_t tr_count = 0;
                for (auto const t: contig_view->getTimesWithData()) {
                    (void) t;
                    ++tr_count;
                }
                if (tr_count != 161U) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }

                // Exercise Tier 2 lazy flat-hash lookup on sparse_view concurrently
                EntityId const probe_id = expected_sparse_ids[(tid + static_cast<std::size_t>(iter)) %
                                                              expected_sparse_ids.size()];
                if (!sparse_view->getDataByEntityId(probe_id).has_value() ||
                    !sparse_view->findTimeByEntityId(probe_id).has_value()) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
                (void) sparse_view->getStorageCache();
            }
        });
    }

    // Main thread concurrently mutates, detaches, scales, clears, and repopulates root
    start_gate.arrive_and_wait();
    for (std::size_t step = 0; step < 64; ++step) {
        if (step < root_ids.size()) {
            if (auto mod = root->getMutableData(root_ids[step], NotifyObservers::No)) {
                (*mod)->begin()->x = -9999.0f;
            }
            (void) root->clearByEntityId(root_ids[step], NotifyObservers::No);
        }
        root->addAtTime(
                ClockTicks{static_cast<std::int64_t>(2600 + step)},
                Line2D{{-1.0f, -2.0f}, {-3.0f, -4.0f}},
                NotifyObservers::No);
        if (step == 20U) {
            root->changeImageSize(ImageSize{.width = 256, .height = 256});
        }
        if (step == 45U) {
            root->clearAll(NotifyObservers::No);
        }
    }

    for (auto & th: readers) {
        th.join();
    }
    CHECK(failures.load() == 0U);
}

TEST_CASE("CoW RaggedAnalogTimeSeries: createView, createFullView, nested views, and withTimeFrame isolate parent mutations",
          "[cow][RaggedAnalogTimeSeries]") {
    auto tf_primary = makeIdentityTimeFrame(5000);
    auto tf_alt = makeIdentityTimeFrame(5000);

    auto source = std::make_shared<RaggedAnalogTimeSeries>();
    source->setTimeFrame(tf_primary);
    for (int t = 0; t < 10; ++t) {
        source->addAtTime(
                ClockTicks{static_cast<int64_t>(t * 10)},
                std::vector<float>{static_cast<float>(t), static_cast<float>(t) + 0.5f},
                NotifyObservers::No);
    }
    REQUIRE(source->getTotalEntryCount() == 20U);

    float const * const original_buf = source->getStorageCache().data_ptr;
    REQUIRE(original_buf != nullptr);

    auto range_view = RaggedAnalogTimeSeries::createView(source, TimeFrameIndex{20}, TimeFrameIndex{50});
    auto full_view = RaggedAnalogTimeSeries::createFullView(source);
    auto clock_view = RaggedAnalogTimeSeries::withTimeFrame(source, tf_alt);
    std::shared_ptr<RaggedAnalogTimeSeries> nested_view;
    {
        auto outer = RaggedAnalogTimeSeries::createView(source, TimeFrameIndex{10}, TimeFrameIndex{70});
        nested_view = RaggedAnalogTimeSeries::createView(outer, TimeFrameIndex{30}, TimeFrameIndex{40});
    }

    REQUIRE(range_view->isView());
    REQUIRE(full_view->isView());
    REQUIRE(clock_view->isView());
    REQUIRE(nested_view->isView());
    CHECK(source->isStorageShared());

    // Zero-copy sharing before parent mutation
    CHECK(full_view->getStorageCache().data_ptr == original_buf);
    CHECK(clock_view->getStorageCache().data_ptr == original_buf);
    CHECK(clock_view->getTimeFrame() == tf_alt);
    CHECK(range_view->getStorageCache().data_ptr == original_buf + 4);
    CHECK(nested_view->getStorageCache().data_ptr == original_buf + 6);
    CHECK(range_view->getTotalEntryCount() == 8U);
    CHECK(nested_view->getTotalEntryCount() == 4U);

    // Non-owning view rejects mutations cleanly
    CHECK_THROWS_AS(range_view->addAtTime(ClockTicks{20}, 9.0f, NotifyObservers::No), std::runtime_error);
    CHECK_THROWS_AS(
            (void) range_view->clearAtTime(ClockTicks{20}, NotifyObservers::No), std::runtime_error);
    CHECK_THROWS_AS(range_view->clearAll(NotifyObservers::No), std::runtime_error);

    // Mutate, overwrite, clear, and force reallocation on source
    CHECK(source->clearAtTime(ClockTicks{20}, NotifyObservers::No));
    source->addAtTime(ClockTicks{20}, std::vector<float>{-99.0f}, NotifyObservers::No);
    CHECK_FALSE(source->isStorageShared());
    CHECK(source->getStorageCache().data_ptr != original_buf);
    CHECK(source->clearAtTime(ClockTicks{30}, NotifyObservers::No));
    for (int i = 0; i < 200; ++i) {
        source->addAtTime(
                ClockTicks{static_cast<int64_t>(500 + i)}, static_cast<float>(i), NotifyObservers::No);
    }
    source->clearAll(NotifyObservers::No);
    CHECK(source->getTotalEntryCount() == 0U);

    // Every frozen view preserves its exact snapshot and pointers
    CHECK(full_view->getTotalEntryCount() == 20U);
    CHECK(clock_view->getTotalEntryCount() == 20U);
    CHECK(range_view->getTotalEntryCount() == 8U);
    CHECK(nested_view->getTotalEntryCount() == 4U);

    auto const span20 = range_view->getSpanAtTime(ClockTicks{20});
    REQUIRE(span20.size() == 2U);
    CHECK(span20[0] == 2.0f);
    CHECK(span20[1] == 2.5f);

    auto const span30 = nested_view->getSpanAtTime(ClockTicks{30});
    REQUIRE(span30.size() == 2U);
    CHECK(span30[0] == 3.0f);
    CHECK(span30[1] == 3.5f);

    // Out-of-order parent storage sparse range view stays isolated too
    auto ooo_source = std::make_shared<RaggedAnalogTimeSeries>();
    ooo_source->setTimeFrame(tf_primary);
    ooo_source->addAtTime(ClockTicks{50}, 50.0f, NotifyObservers::No);
    ooo_source->addAtTime(ClockTicks{10}, 10.0f, NotifyObservers::No);
    ooo_source->addAtTime(ClockTicks{30}, 30.0f, NotifyObservers::No);
    ooo_source->addAtTime(ClockTicks{50}, 50.5f, NotifyObservers::No);

    auto ooo_view = RaggedAnalogTimeSeries::createView(ooo_source, TimeFrameIndex{20}, TimeFrameIndex{50});
    REQUIRE(ooo_view->isView());
    CHECK(ooo_view->getTotalEntryCount() == 3U);
    ooo_source->clearAll(NotifyObservers::No);

    auto const ooo_span50 = ooo_view->getSpanAtTime(ClockTicks{50});
    REQUIRE(ooo_span50.size() == 2U);
    CHECK(ooo_span50[0] == 50.0f);
    CHECK(ooo_span50[1] == 50.5f);
    CHECK(ooo_view->getSpanAtTime(ClockTicks{30}).size() == 1U);
    CHECK(ooo_view->getSpanAtTime(ClockTicks{10}).empty());
}

TEST_CASE("CoW RaggedAnalogTimeSeries: worker-thread readers on CoW views are race-free across parent mutations",
          "[cow][RaggedAnalogTimeSeries][threading]") {
    auto tf = makeIdentityTimeFrame(5000);
    auto root = std::make_shared<RaggedAnalogTimeSeries>();
    root->setTimeFrame(tf);
    for (int t = 0; t < 200; ++t) {
        root->addAtTime(
                ClockTicks{static_cast<int64_t>(t * 10)},
                std::vector<float>{static_cast<float>(t), static_cast<float>(t) + 0.25f},
                NotifyObservers::No);
    }

    std::shared_ptr<RaggedAnalogTimeSeries const> const contig_view =
            RaggedAnalogTimeSeries::createView(root, TimeFrameIndex{200}, TimeFrameIndex{1800});
    REQUIRE(contig_view->getTotalEntryCount() == 322U);

    double expected_sum = 0.0;
    for (auto const elem: contig_view->elements()) {
        expected_sum += static_cast<double>(elem.value()) + static_cast<double>(elem.time().getValue());
    }

    constexpr std::size_t kThreads = 4U;
    std::latch start_gate(static_cast<std::ptrdiff_t>(kThreads + 1U));
    std::atomic<std::size_t> failures{0U};
    std::vector<std::thread> readers;
    readers.reserve(kThreads);

    for (std::size_t tid = 0; tid < kThreads; ++tid) {
        readers.emplace_back([&] {
            start_gate.arrive_and_wait();
            for (int iter = 0; iter < 40; ++iter) {
                double sum = 0.0;
                for (auto const elem: contig_view->elements()) {
                    sum += static_cast<double>(elem.value()) + static_cast<double>(elem.time().getValue());
                }
                if (sum != expected_sum) {
                    failures.fetch_add(1U, std::memory_order_relaxed);
                }
                auto const & cache = contig_view->getStorageCache();
                if (!cache.isValid() || cache.cache_size != 322U) {
                    failures.fetch_add(1U, std::memory_order_relaxed);
                }
                auto const span = contig_view->getSpanAtTime(ClockTicks{500});
                if (span.size() != 2U || span[0] != 50.0f) {
                    failures.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        });
    }

    start_gate.arrive_and_wait();
    for (int step = 0; step < 64; ++step) {
        (void) root->clearAtTime(ClockTicks{static_cast<int64_t>(step * 10)}, NotifyObservers::No);
        root->addAtTime(
                ClockTicks{static_cast<int64_t>(step * 10)},
                std::vector<float>{-1.0f, -2.0f, -3.0f},
                NotifyObservers::No);
        root->addAtTime(ClockTicks{static_cast<int64_t>(3000 + step)}, -99.0f, NotifyObservers::No);
        if (step == 32) {
            root->clearAll(NotifyObservers::No);
        }
    }

    for (auto & th: readers) {
        th.join();
    }
    CHECK(failures.load() == 0U);
}

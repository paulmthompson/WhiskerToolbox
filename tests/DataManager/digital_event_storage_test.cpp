/**
 * @file digital_event_storage_test.cpp
 * @brief Unit tests for DigitalEventStorage implementations
 * 
 * Tests the storage abstraction layer for DigitalEventSeries:
 * - OwningDigitalEventStorage: Basic owning storage with SoA layout
 * - ViewDigitalEventStorage: Zero-copy view/filter over owning storage
 * - LazyDigitalEventStorage: On-demand computation from transform views
 * - DigitalEventStorageWrapper: Type-erased wrapper with cache optimization
 */

#include <catch2/catch_test_macros.hpp>

#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/storage/DigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/RelativeOwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/ViewDigitalEventStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "fixtures/UniformIntervalTestTimeFrame.hpp"

#include <ranges>
#include <unordered_set>
#include <vector>

// =============================================================================
// OwningDigitalEventStorage Tests
// =============================================================================

TEST_CASE("OwningDigitalEventStorage basic operations", "[DigitalEventStorage]") {
    OwningDigitalEventStorage storage;

    SECTION("Empty storage") {
        CHECK(storage.size() == 0);
        CHECK(storage.empty());
        CHECK(storage.getStorageType() == DigitalEventStorageType::Owning);
        CHECK_FALSE(storage.isView());
        CHECK_FALSE(storage.isLazy());
    }

    SECTION("Add single event") {
        bool added = storage.addEvent(TimeFrameIndex{10}, EntityId{100});

        CHECK(added);
        CHECK(storage.size() == 1);
        CHECK_FALSE(storage.empty());

        CHECK(storage.getEvent(0) == TimeFrameIndex{10});
        CHECK(storage.getEntityId(0) == EntityId{100});
    }

    SECTION("Events are sorted") {
        storage.addEvent(TimeFrameIndex{30}, EntityId{3});
        storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        storage.addEvent(TimeFrameIndex{20}, EntityId{2});

        CHECK(storage.size() == 3);
        CHECK(storage.getEvent(0) == TimeFrameIndex{10});
        CHECK(storage.getEvent(1) == TimeFrameIndex{20});
        CHECK(storage.getEvent(2) == TimeFrameIndex{30});
    }

    SECTION("Duplicate events are rejected") {
        bool added1 = storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        bool added2 = storage.addEvent(TimeFrameIndex{10}, EntityId{2});

        CHECK(added1);
        CHECK_FALSE(added2);
        CHECK(storage.size() == 1);
        CHECK(storage.getEntityId(0) == EntityId{1});// First one kept
    }

    SECTION("Remove event by time") {
        storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        storage.addEvent(TimeFrameIndex{20}, EntityId{2});
        storage.addEvent(TimeFrameIndex{30}, EntityId{3});

        bool removed = storage.removeEvent(TimeFrameIndex{20});

        CHECK(removed);
        CHECK(storage.size() == 2);
        CHECK(storage.getEvent(0) == TimeFrameIndex{10});
        CHECK(storage.getEvent(1) == TimeFrameIndex{30});

        // Remove non-existent
        bool removed2 = storage.removeEvent(TimeFrameIndex{100});
        CHECK_FALSE(removed2);
    }

    SECTION("Remove event by EntityId") {
        storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        storage.addEvent(TimeFrameIndex{20}, EntityId{2});
        storage.addEvent(TimeFrameIndex{30}, EntityId{3});

        bool removed = storage.removeByEntityId(EntityId{2});

        CHECK(removed);
        CHECK(storage.size() == 2);

        auto opt = storage.findByEntityId(EntityId{2});
        CHECK_FALSE(opt.has_value());
    }

    SECTION("Clear") {
        storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        storage.addEvent(TimeFrameIndex{20}, EntityId{2});

        storage.clear();
        CHECK(storage.size() == 0);
        CHECK(storage.empty());
    }

    SECTION("Find by time") {
        storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        storage.addEvent(TimeFrameIndex{20}, EntityId{2});
        storage.addEvent(TimeFrameIndex{30}, EntityId{3});

        auto found = storage.findByTime(TimeFrameIndex{20});
        REQUIRE(found.has_value());
        CHECK(*found == 1);

        auto not_found = storage.findByTime(TimeFrameIndex{25});
        CHECK_FALSE(not_found.has_value());
    }

    SECTION("Find by EntityId") {
        storage.addEvent(TimeFrameIndex{10}, EntityId{100});
        storage.addEvent(TimeFrameIndex{20}, EntityId{200});
        storage.addEvent(TimeFrameIndex{30}, EntityId{300});

        auto found = storage.findByEntityId(EntityId{200});
        REQUIRE(found.has_value());
        CHECK(storage.getEvent(*found) == TimeFrameIndex{20});

        auto not_found = storage.findByEntityId(EntityId{999});
        CHECK_FALSE(not_found.has_value());
    }

    SECTION("Get time range") {
        storage.addEvent(TimeFrameIndex{10}, EntityId{1});
        storage.addEvent(TimeFrameIndex{20}, EntityId{2});
        storage.addEvent(TimeFrameIndex{30}, EntityId{3});
        storage.addEvent(TimeFrameIndex{40}, EntityId{4});
        storage.addEvent(TimeFrameIndex{50}, EntityId{5});

        auto [start, end] = storage.getTimeRange(TimeFrameIndex{15}, TimeFrameIndex{35});
        CHECK(start == 1);// Index of event at t=20
        CHECK(end == 3);  // Index after event at t=30
    }
}

TEST_CASE("OwningDigitalEventStorage construction from vectors", "[DigitalEventStorage]") {

    SECTION("Construct from event vector only") {
        std::vector<TimeFrameIndex> events = {
                TimeFrameIndex{30}, TimeFrameIndex{10}, TimeFrameIndex{20}};
        OwningDigitalEventStorage storage{events};

        CHECK(storage.size() == 3);
        // Events should be sorted
        CHECK(storage.getEvent(0) == TimeFrameIndex{10});
        CHECK(storage.getEvent(1) == TimeFrameIndex{20});
        CHECK(storage.getEvent(2) == TimeFrameIndex{30});
        // Entity IDs should be zero
        CHECK(storage.getEntityId(0) == EntityId{0});
    }

    SECTION("Construct from event and entity ID vectors") {
        std::vector<TimeFrameIndex> events = {
                TimeFrameIndex{30}, TimeFrameIndex{10}, TimeFrameIndex{20}};
        std::vector<EntityId> ids = {EntityId{3}, EntityId{1}, EntityId{2}};

        OwningDigitalEventStorage storage{events, ids};

        CHECK(storage.size() == 3);
        // Events and IDs should be sorted together
        CHECK(storage.getEvent(0) == TimeFrameIndex{10});
        CHECK(storage.getEntityId(0) == EntityId{1});
        CHECK(storage.getEvent(1) == TimeFrameIndex{20});
        CHECK(storage.getEntityId(1) == EntityId{2});
    }
}

TEST_CASE("OwningDigitalEventStorage cache optimization", "[DigitalEventStorage][cache]") {
    OwningDigitalEventStorage storage;

    // Add some events
    for (int i = 0; i < 10; ++i) {
        storage.addEvent(TimeFrameIndex{i * 10}, EntityId{static_cast<uint32_t>(i)});
    }

    SECTION("Cache is valid for owning storage") {
        auto cache = storage.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 10);
    }

    SECTION("Cache provides direct access") {
        auto cache = storage.tryGetCache();

        for (size_t i = 0; i < cache.cache_size; ++i) {
            CHECK(cache.getEvent(i) == storage.getEvent(i));
            CHECK(cache.getEntityId(i) == storage.getEntityId(i));
        }
    }
}

// =============================================================================
// ViewDigitalEventStorage Tests
// =============================================================================

TEST_CASE("ViewDigitalEventStorage basic operations", "[DigitalEventStorage][view]") {
    // Create source storage
    auto source = std::make_shared<OwningDigitalEventStorage>();
    source->addEvent(TimeFrameIndex{10}, EntityId{1});
    source->addEvent(TimeFrameIndex{20}, EntityId{2});
    source->addEvent(TimeFrameIndex{30}, EntityId{3});
    source->addEvent(TimeFrameIndex{40}, EntityId{4});
    source->addEvent(TimeFrameIndex{50}, EntityId{5});

    ViewDigitalEventStorage view{source};

    SECTION("Empty view initially") {
        CHECK(view.size() == 0);
        CHECK(view.empty());
        CHECK(view.getStorageType() == DigitalEventStorageType::View);
        CHECK(view.isView());
        CHECK_FALSE(view.isLazy());
    }

    SECTION("Set all indices") {
        view.setAllIndices();

        CHECK(view.size() == 5);
        CHECK(view.getEvent(0) == TimeFrameIndex{10});
        CHECK(view.getEvent(4) == TimeFrameIndex{50});
    }

    SECTION("Filter by time range") {
        view.filterByTimeRange(TimeFrameIndex{15}, TimeFrameIndex{35});

        CHECK(view.size() == 2);
        CHECK(view.getEvent(0) == TimeFrameIndex{20});
        CHECK(view.getEvent(1) == TimeFrameIndex{30});
    }

    SECTION("Filter by EntityIds") {
        std::unordered_set<EntityId> ids{EntityId{1}, EntityId{3}, EntityId{5}};
        view.filterByEntityIds(ids);

        CHECK(view.size() == 3);
        CHECK(view.getEntityId(0) == EntityId{1});
        CHECK(view.getEntityId(1) == EntityId{3});
        CHECK(view.getEntityId(2) == EntityId{5});
    }

    SECTION("Find operations in view") {
        view.setAllIndices();

        auto found = view.findByTime(TimeFrameIndex{30});
        REQUIRE(found.has_value());
        CHECK(*found == 2);

        auto found_id = view.findByEntityId(EntityId{3});
        REQUIRE(found_id.has_value());
        CHECK(view.getEvent(*found_id) == TimeFrameIndex{30});
    }

    SECTION("Get time range in view") {
        view.setAllIndices();

        auto [start, end] = view.getTimeRange(TimeFrameIndex{15}, TimeFrameIndex{35});
        CHECK(start == 1);
        CHECK(end == 3);
    }
}

TEST_CASE("ViewDigitalEventStorage cache optimization", "[DigitalEventStorage][view][cache]") {
    auto source = std::make_shared<OwningDigitalEventStorage>();
    for (int i = 0; i < 10; ++i) {
        source->addEvent(TimeFrameIndex{i * 10}, EntityId{static_cast<uint32_t>(i)});
    }

    ViewDigitalEventStorage view{source};

    SECTION("Contiguous view returns valid cache") {
        view.setAllIndices();

        auto cache = view.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 10);
    }

    SECTION("Non-contiguous view returns invalid cache") {
        // Filter to non-contiguous indices
        std::unordered_set<EntityId> ids{EntityId{0}, EntityId{2}, EntityId{4}};
        view.filterByEntityIds(ids);

        auto cache = view.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }

    SECTION("Contiguous time range returns valid cache") {
        // Events at indices 2,3,4 form a contiguous range
        view.filterByTimeRange(TimeFrameIndex{20}, TimeFrameIndex{40});

        auto cache = view.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 3);
    }
}

// =============================================================================
// LazyDigitalEventStorage Tests
// =============================================================================

TEST_CASE("LazyDigitalEventStorage basic operations", "[DigitalEventStorage][lazy]") {

    // Create a simple transform view that doubles event times
    std::vector<std::pair<TimeFrameIndex, EntityId>> data = {
            {TimeFrameIndex{10}, EntityId{1}},
            {TimeFrameIndex{20}, EntityId{2}},
            {TimeFrameIndex{30}, EntityId{3}}};

    auto view = data | std::views::transform([](auto const & p) {
                    return std::pair{TimeFrameIndex{p.first.getValue() * 2}, p.second};
                });

    LazyDigitalEventStorage<decltype(view)> lazy{view, data.size()};

    SECTION("Basic properties") {
        CHECK(lazy.size() == 3);
        CHECK_FALSE(lazy.empty());
        CHECK(lazy.getStorageType() == DigitalEventStorageType::Lazy);
        CHECK_FALSE(lazy.isView());
        CHECK(lazy.isLazy());
    }

    SECTION("Element access computes on demand") {
        CHECK(lazy.getEvent(0) == TimeFrameIndex{20});// 10 * 2
        CHECK(lazy.getEvent(1) == TimeFrameIndex{40});// 20 * 2
        CHECK(lazy.getEvent(2) == TimeFrameIndex{60});// 30 * 2

        CHECK(lazy.getEntityId(0) == EntityId{1});
        CHECK(lazy.getEntityId(1) == EntityId{2});
        CHECK(lazy.getEntityId(2) == EntityId{3});
    }

    SECTION("Cache is invalid for lazy storage") {
        auto cache = lazy.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }

    SECTION("Find by EntityId works") {
        auto found = lazy.findByEntityId(EntityId{2});
        REQUIRE(found.has_value());
        CHECK(lazy.getEvent(*found) == TimeFrameIndex{40});
    }
}

// =============================================================================
// RelativeOwningDigitalEventStorage Tests
// =============================================================================

TEST_CASE("RelativeOwningDigitalEventStorage basic operations", "[DigitalEventStorage][relative]") {
    RelativeOwningDigitalEventStorage storage{std::vector<ClockTicks>{
            ClockTicks{30}, ClockTicks{10}, ClockTicks{20}}};

    SECTION("Empty construction via moved empty vector") {
        RelativeOwningDigitalEventStorage empty_storage{std::vector<ClockTicks>{}};
        CHECK(empty_storage.size() == 0);
        CHECK(empty_storage.empty());
        CHECK(empty_storage.getStorageType() == DigitalEventStorageType::RelativeOwning);
        CHECK(storage.getTimeDomain() == DigitalEventTimeDomain::RelativeClockTicks);
        CHECK(storage.isRelative());
    }

    SECTION("Events are sorted and deduplicated") {
        CHECK(storage.size() == 3);
        CHECK(storage.getRelativeEvent(0) == ClockTicks{10});
        CHECK(storage.getRelativeEvent(1) == ClockTicks{20});
        CHECK(storage.getRelativeEvent(2) == ClockTicks{30});
    }

    SECTION("Absolute-time accessors throw") {
        CHECK_THROWS_AS(storage.getEvent(0), std::runtime_error);
        CHECK_THROWS_AS(storage.findByTime(TimeFrameIndex{10}), std::runtime_error);
        CHECK_THROWS_AS(storage.getTimeRange(TimeFrameIndex{0}, TimeFrameIndex{10}), std::runtime_error);
    }

    SECTION("Find by relative time") {
        auto found = storage.findByRelativeTime(ClockTicks{20});
        REQUIRE(found.has_value());
        CHECK(*found == 1);
        CHECK_FALSE(storage.findByRelativeTime(ClockTicks{99}).has_value());
    }

    SECTION("Relative time range") {
        auto [start, end] = storage.getRelativeTimeRange(ClockTicks{15}, ClockTicks{25});
        CHECK(start == 1);
        CHECK(end == 2);
    }

    SECTION("Cache is valid and uses relative domain") {
        auto cache = storage.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.time_domain == DigitalEventTimeDomain::RelativeClockTicks);
        CHECK(cache.getRelativeEvent(0) == ClockTicks{10});
        CHECK(cache.cache_size == 3);
    }

    SECTION("Optional entity IDs are preserved through sorting") {
        RelativeOwningDigitalEventStorage with_ids{
                std::vector<ClockTicks>{ClockTicks{30}, ClockTicks{10}},
                std::vector<EntityId>{EntityId{30}, EntityId{10}}};
        CHECK(with_ids.getEntityId(0) == EntityId{10});
        CHECK(with_ids.getEntityId(1) == EntityId{30});
        CHECK(with_ids.findByEntityId(EntityId{30}) == std::optional<size_t>{1});
    }
}

TEST_CASE("DigitalEventStorageWrapper with relative owning storage", "[DigitalEventStorage][wrapper][relative]") {
    DigitalEventStorageWrapper wrapper{
            RelativeOwningDigitalEventStorage{std::vector<ClockTicks>{ClockTicks{-10}, ClockTicks{0}, ClockTicks{10}}}};

    SECTION("Relative storage properties") {
        CHECK(wrapper.getStorageType() == DigitalEventStorageType::RelativeOwning);
        CHECK(wrapper.isRelative());
        CHECK(wrapper.getTimeDomain() == DigitalEventTimeDomain::RelativeClockTicks);
        CHECK(wrapper.size() == 3);
        CHECK(wrapper.getRelativeEvent(1) == ClockTicks{0});
    }

    SECTION("Mutation operations throw") {
        CHECK_THROWS_AS(wrapper.addEvent(TimeFrameIndex{1}, EntityId{1}), std::runtime_error);
        CHECK_THROWS_AS(wrapper.clear(), std::runtime_error);
    }

    SECTION("getSharedOwningStorage returns nullptr") {
        CHECK(wrapper.getSharedOwningStorage() == nullptr);
    }
}

TEST_CASE("DigitalEventSeries relative factory and view", "[DigitalEventSeries][relative]") {
    auto series = DigitalEventSeries::createFromRelativeClockTicks(
            std::vector<ClockTicks>{ClockTicks{50}, ClockTicks{10}, ClockTicks{30}},
            std::vector<EntityId>{EntityId{5}, EntityId{1}, EntityId{3}});

    SECTION("Factory properties") {
        REQUIRE(series != nullptr);
        CHECK(series->storesRelativeTimes());
        CHECK(series->getStorageType() == DigitalEventStorageType::RelativeOwning);
        CHECK(series->getTimeFrame() == nullptr);
        CHECK(series->size() == 3);
    }

    SECTION("view() works without TimeFrame") {
        std::vector<ClockTicks> times;
        std::vector<EntityId> ids;
        for (auto const & event: series->view()) {
            times.push_back(event.time());
            ids.push_back(event.id());
        }
        REQUIRE(times.size() == 3);
        CHECK(times[0] == ClockTicks{10});
        CHECK(times[1] == ClockTicks{30});
        CHECK(times[2] == ClockTicks{50});
        CHECK(ids[0] == EntityId{1});
        CHECK(ids[2] == EntityId{5});
    }

    SECTION("viewInRelativeRange filters events") {
        auto range = series->viewInRelativeRange(ClockTicks{20}, ClockTicks{60});
        std::vector<ClockTicks> times;
        for (auto const & event: range) {
            times.push_back(event.time());
        }
        REQUIRE(times.size() == 2);
        CHECK(times[0] == ClockTicks{30});
        CHECK(times[1] == ClockTicks{50});
    }

    SECTION("getStoredEvent throws and getStoredRelativeEvent works") {
        CHECK_THROWS_AS(series->getStoredEvent(0), std::runtime_error);
        CHECK(series->getStoredRelativeEvent(0) == ClockTicks{10});
    }

    SECTION("materialize preserves relative storage") {
        auto materialized = series->materialize();
        REQUIRE(materialized != nullptr);
        CHECK(materialized->storesRelativeTimes());
        CHECK(materialized->size() == 3);
        CHECK(materialized->getStoredRelativeEvent(1) == ClockTicks{30});
    }
}

// =============================================================================
// DigitalEventStorageWrapper Tests
// =============================================================================

TEST_CASE("DigitalEventStorageWrapper with owning storage", "[DigitalEventStorage][wrapper]") {
    DigitalEventStorageWrapper wrapper;

    SECTION("Default constructor creates owning storage") {
        CHECK(wrapper.getStorageType() == DigitalEventStorageType::Owning);
        CHECK(wrapper.empty());
    }

    SECTION("Mutation operations work") {
        wrapper.addEvent(TimeFrameIndex{10}, EntityId{1});
        wrapper.addEvent(TimeFrameIndex{20}, EntityId{2});

        CHECK(wrapper.size() == 2);
        CHECK(wrapper.getEvent(0) == TimeFrameIndex{10});

        wrapper.removeEvent(TimeFrameIndex{10});
        CHECK(wrapper.size() == 1);

        wrapper.clear();
        CHECK(wrapper.empty());
    }

    SECTION("Cache optimization works") {
        wrapper.addEvent(TimeFrameIndex{10}, EntityId{1});
        wrapper.addEvent(TimeFrameIndex{20}, EntityId{2});

        auto cache = wrapper.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 2);
    }

    SECTION("Type access via tryGet") {
        wrapper.addEvent(TimeFrameIndex{10}, EntityId{1});

        auto * owning = wrapper.tryGetMutableOwning();
        REQUIRE(owning != nullptr);
        CHECK(owning->size() == 1);

        auto const * const_owning = wrapper.tryGetOwning();
        REQUIRE(const_owning != nullptr);
    }
}

TEST_CASE("DigitalEventStorageWrapper with view storage", "[DigitalEventStorage][wrapper]") {
    // Create source
    auto source = std::make_shared<OwningDigitalEventStorage>();
    source->addEvent(TimeFrameIndex{10}, EntityId{1});
    source->addEvent(TimeFrameIndex{20}, EntityId{2});
    source->addEvent(TimeFrameIndex{30}, EntityId{3});

    // Create view
    ViewDigitalEventStorage view{source};
    view.filterByTimeRange(TimeFrameIndex{15}, TimeFrameIndex{25});

    DigitalEventStorageWrapper wrapper{std::move(view)};

    SECTION("View storage properties") {
        CHECK(wrapper.getStorageType() == DigitalEventStorageType::View);
        CHECK(wrapper.isView());
        CHECK(wrapper.size() == 1);
        CHECK(wrapper.getEvent(0) == TimeFrameIndex{20});
    }

    SECTION("Mutation operations throw for view") {
        CHECK_THROWS(wrapper.addEvent(TimeFrameIndex{100}, EntityId{100}));
        CHECK_THROWS(wrapper.removeEvent(TimeFrameIndex{20}));
        CHECK_THROWS(wrapper.clear());
    }

    SECTION("tryGetMutableOwning returns nullptr for view") {
        CHECK(wrapper.tryGetMutableOwning() == nullptr);
    }
}

// =============================================================================
// DigitalEventSeries Integration Tests
// =============================================================================

TEST_CASE("DigitalEventSeries with new storage", "[DigitalEventSeries]") {

    SECTION("Default construction") {
        DigitalEventSeries series;
        CHECK(series.size() == 0);
        CHECK_FALSE(series.isView());
        CHECK_FALSE(series.isLazy());
    }

    SECTION("Construction from vector") {
        std::vector<TimeFrameIndex> events = {
                TimeFrameIndex{30}, TimeFrameIndex{10}, TimeFrameIndex{20}};
        DigitalEventSeries series{events};
        uniform_interval_test::assignUniformIntervalTestTimeFrame(series);

        CHECK(series.size() == 3);

        // Events should be sorted
        auto const & sorted = series.view();
        CHECK(sorted[0].time() == ClockTicks{10});
        CHECK(sorted[1].time() == ClockTicks{20});
        CHECK(sorted[2].time() == ClockTicks{30});
    }

    SECTION("Add and remove events") {
        DigitalEventSeries series;

        series.addEvent(TimeFrameIndex{20});
        series.addEvent(TimeFrameIndex{10});
        series.addEvent(TimeFrameIndex{30});

        CHECK(series.size() == 3);

        bool removed = series.removeEvent(TimeFrameIndex{20});
        CHECK(removed);
        CHECK(series.size() == 2);
    }

    SECTION("Clear") {
        std::vector<TimeFrameIndex> events = {TimeFrameIndex{10}, TimeFrameIndex{20}};
        DigitalEventSeries series{events};

        series.clear();
        CHECK(series.size() == 0);
    }

    SECTION("Iterator access") {
        std::vector<TimeFrameIndex> events = {TimeFrameIndex{10}, TimeFrameIndex{20}};
        DigitalEventSeries series{events};
        uniform_interval_test::assignUniformIntervalTestTimeFrame(series);

        auto view = series.view();
        CHECK(view.size() == 2);

        auto it = view.begin();
        CHECK((*it).event_time == ClockTicks{10});
        ++it;
        CHECK((*it).event_time == ClockTicks{20});
    }
}

TEST_CASE("DigitalEventSeries view creation", "[DigitalEventSeries][view]") {
    std::vector<TimeFrameIndex> events = {
            TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30},
            TimeFrameIndex{40}, TimeFrameIndex{50}};
    auto source = std::make_shared<DigitalEventSeries>(events);
    uniform_interval_test::assignUniformIntervalTestTimeFrame(source);

    SECTION("Create view by time range") {
        auto view_series = DigitalEventSeries::createView(source, TimeFrameIndex{15}, TimeFrameIndex{35});

        REQUIRE(view_series->size() == 2);
        CHECK(view_series->isView());

        auto const & event_vec = view_series->view();
        REQUIRE(event_vec[0].time() == ClockTicks{20});
        REQUIRE(event_vec[1].time() == ClockTicks{30});
    }
}

TEST_CASE("DigitalEventSeries view creation with DataManager", "[DigitalEventSeries][view][entity]") {
    // Use DataManager to get proper EntityId registration
    auto data_manager = std::make_unique<DataManager>();
    auto time_frame = uniform_interval_test::uniformIntervalTestTimeFrame();
    data_manager->setTime(TimeKey("test_time"), time_frame);

    data_manager->setData<DigitalEventSeries>("source_events", TimeKey("test_time"));
    auto source = data_manager->getData<DigitalEventSeries>("source_events");

    // Add events - they will get unique EntityIds from the registry
    source->addEvent(TimeFrameIndex{10});
    source->addEvent(TimeFrameIndex{20});
    source->addEvent(TimeFrameIndex{30});
    source->addEvent(TimeFrameIndex{40});
    source->addEvent(TimeFrameIndex{50});

    REQUIRE(source->size() == 5);

    SECTION("Create view by EntityIds") {

        // Verify all IDs are unique
        std::unordered_set<EntityId> all_ids;
        for (auto const & event: source->view()) {
            all_ids.insert(event.id());
        }
        REQUIRE(all_ids.size() == 5);

        // Filter to keep only events at indices 0, 2, 4
        std::unordered_set<EntityId> filter_ids{source->view()[0].id(),
                                                source->view()[2].id(),
                                                source->view()[4].id()};
        auto view_series = DigitalEventSeries::createView(source, filter_ids);

        REQUIRE(view_series->size() == 3);
        REQUIRE(view_series->isView());

        // Verify the events are the right ones
        auto const & event_vec = view_series->view();
        REQUIRE(event_vec[0].time() == ClockTicks{10});
        REQUIRE(event_vec[1].time() == ClockTicks{30});
        REQUIRE(event_vec[2].time() == ClockTicks{50});
    }
}

TEST_CASE("DigitalEventSeries materialization", "[DigitalEventSeries][materialize]") {
    std::vector<TimeFrameIndex> events = {
            TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}};
    auto source = std::make_shared<DigitalEventSeries>(events);
    uniform_interval_test::assignUniformIntervalTestTimeFrame(source);

    // Create view
    auto view_series = DigitalEventSeries::createView(source, TimeFrameIndex{15}, TimeFrameIndex{35});
    CHECK(view_series->isView());

    // Materialize
    auto materialized = view_series->materialize();
    CHECK_FALSE(materialized->isView());
    CHECK_FALSE(materialized->isLazy());
    CHECK(materialized->getStorageType() == DigitalEventStorageType::Owning);

    // Content should be the same
    REQUIRE(materialized->size() == 2);
    auto const & events_mat = materialized->view();
    REQUIRE(events_mat[0].time() == ClockTicks{20});
    REQUIRE(events_mat[1].time() == ClockTicks{30});

    // Should now be mutable
    materialized->addEvent(TimeFrameIndex{25});
    CHECK(materialized->size() == 3);
}

TEST_CASE("DigitalEventSeries lazy creation", "[DigitalEventSeries][lazy]") {
    // Create a transform view
    std::vector<EventWithId> data = {
            EventWithId{TimeFrameIndex{10}, EntityId{1}},
            EventWithId{TimeFrameIndex{20}, EntityId{2}},
            EventWithId{TimeFrameIndex{30}, EntityId{3}}};

    auto view = data | std::views::transform([](EventWithId const & e) {
                    return EventWithId{TimeFrameIndex{e.event_time.getValue() * 2}, e.entity_id};
                });

    auto lazy_series = DigitalEventSeries::createFromView(
            view,
            data.size(),
            uniform_interval_test::uniformIntervalTestTimeFrame());

    CHECK(lazy_series->size() == 3);
    CHECK(lazy_series->isLazy());

    // Access computes on demand
    auto const & events = lazy_series->view();
    CHECK(events[0].time() == ClockTicks{20});// 10 * 2
    CHECK(events[1].time() == ClockTicks{40});// 20 * 2
    CHECK(events[2].time() == ClockTicks{60});// 30 * 2

    // Materialize lazy series
    auto materialized = lazy_series->materialize();
    CHECK_FALSE(materialized->isLazy());
    CHECK(materialized->size() == 3);
}

// =============================================================================
// Public Interface Tests Across All Storage Backends
// =============================================================================

namespace {

/**
 * @brief Helper struct to create test series with owning storage
 */
struct OwningBackend {
    static std::shared_ptr<DigitalEventSeries> create() {
        std::vector<TimeFrameIndex> events = {
                TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30},
                TimeFrameIndex{40}, TimeFrameIndex{50}};
        auto series = std::make_shared<DigitalEventSeries>(events);
        uniform_interval_test::assignUniformIntervalTestTimeFrame(series);
        return series;
    }

    static std::shared_ptr<DigitalEventSeries> createEmpty() {
        auto series = std::make_shared<DigitalEventSeries>();
        uniform_interval_test::assignUniformIntervalTestTimeFrame(series);
        return series;
    }

    static constexpr bool is_mutable = true;
    static constexpr DigitalEventStorageType storage_type = DigitalEventStorageType::Owning;
};

/**
 * @brief Helper struct to create test series with view storage
 */
struct ViewBackend {
    static std::shared_ptr<DigitalEventSeries> create() {
        auto source = OwningBackend::create();
        // Create view of all events
        return DigitalEventSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});
    }

    static std::shared_ptr<DigitalEventSeries> createEmpty() {
        auto source = std::make_shared<DigitalEventSeries>();
        uniform_interval_test::assignUniformIntervalTestTimeFrame(source);
        return DigitalEventSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});
    }

    static constexpr bool is_mutable = false;
    static constexpr DigitalEventStorageType storage_type = DigitalEventStorageType::View;
};

/**
 * @brief Helper struct to create test series with lazy storage
 */
struct LazyBackend {
    static std::shared_ptr<DigitalEventSeries> create() {
        // Create source data
        static std::vector<EventWithId> data = {
                EventWithId{TimeFrameIndex{10}, EntityId{1}},
                EventWithId{TimeFrameIndex{20}, EntityId{2}},
                EventWithId{TimeFrameIndex{30}, EntityId{3}},
                EventWithId{TimeFrameIndex{40}, EntityId{4}},
                EventWithId{TimeFrameIndex{50}, EntityId{5}}};

        // Identity transform to test lazy evaluation
        auto view = data | std::views::transform([](EventWithId const & e) {
                        return e;
                    });

        return DigitalEventSeries::createFromView(
                view,
                data.size(),
                uniform_interval_test::uniformIntervalTestTimeFrame());
    }

    static std::shared_ptr<DigitalEventSeries> createEmpty() {
        static std::vector<EventWithId> empty_data;
        auto view = empty_data | std::views::transform([](EventWithId const & e) {
                        return e;
                    });
        return DigitalEventSeries::createFromView(
                view,
                0,
                uniform_interval_test::uniformIntervalTestTimeFrame());
    }

    static constexpr bool is_mutable = false;
    static constexpr DigitalEventStorageType storage_type = DigitalEventStorageType::Lazy;
};

/**
 * @brief Helper struct to create test series with relative owning storage
 */
struct RelativeBackend {
    static std::shared_ptr<DigitalEventSeries> create() {
        return DigitalEventSeries::createFromRelativeClockTicks(
                std::vector<ClockTicks>{
                        ClockTicks{10}, ClockTicks{20}, ClockTicks{30},
                        ClockTicks{40}, ClockTicks{50}},
                std::vector<EntityId>{
                        EntityId{1}, EntityId{2}, EntityId{3},
                        EntityId{4}, EntityId{5}});
    }

    static std::shared_ptr<DigitalEventSeries> createEmpty() {
        return DigitalEventSeries::createFromRelativeClockTicks(std::vector<ClockTicks>{});
    }

    static constexpr bool is_mutable = false;
    static constexpr DigitalEventStorageType storage_type = DigitalEventStorageType::RelativeOwning;
};

}// anonymous namespace

// =============================================================================
// view() Tests for All Backends
// =============================================================================

TEST_CASE("DigitalEventSeries::view() - Owning backend", "[DigitalEventSeries][interface][owning]") {
    auto series = OwningBackend::create();

    SECTION("view() returns correct EventWithId objects") {
        auto v = series->view();

        std::vector<ClockTicks> times;
        std::vector<EntityId> ids;

        for (auto event: v) {
            times.push_back(event.time());
            ids.push_back(event.id());
            // value() should equal time() for events
            CHECK(event.value() == event.time());
        }

        REQUIRE(times.size() == 5);
        CHECK(times[0] == ClockTicks{10});
        CHECK(times[1] == ClockTicks{20});
        CHECK(times[2] == ClockTicks{30});
        CHECK(times[3] == ClockTicks{40});
        CHECK(times[4] == ClockTicks{50});
    }

    SECTION("view() supports range algorithms") {
        auto v = series->view();

        // Count
        CHECK(std::ranges::distance(v) == 5);

        // Find
        auto found = std::ranges::find_if(v, [](auto const & e) {
            return e.time() == ClockTicks{30};
        });
        REQUIRE(found != v.end());
        CHECK((*found).time() == ClockTicks{30});
    }

    SECTION("view() is lazy (no allocation on creation)") {
        // This should not allocate or iterate
        auto v = series->view();
        // Only iterating should access storage
        auto first = *v.begin();
        CHECK(first.time() == ClockTicks{10});
    }
}

TEST_CASE("DigitalEventSeries::view() - View backend", "[DigitalEventSeries][interface][view]") {
    auto series = ViewBackend::create();

    SECTION("view() returns correct EventWithId objects") {
        auto v = series->view();

        std::vector<ClockTicks> times;
        for (auto event: v) {
            times.push_back(event.time());
        }

        REQUIRE(times.size() == 5);
        CHECK(times[0] == ClockTicks{10});
        CHECK(times[4] == ClockTicks{50});
    }

    SECTION("view() supports range algorithms") {
        auto v = series->view();
        CHECK(std::ranges::distance(v) == 5);
    }
}

TEST_CASE("DigitalEventSeries::view() - Lazy backend", "[DigitalEventSeries][interface][lazy]") {
    auto series = LazyBackend::create();

    SECTION("view() returns correct EventWithId objects") {
        auto v = series->view();

        std::vector<ClockTicks> times;
        for (auto event: v) {
            times.push_back(event.time());
        }

        REQUIRE(times.size() == 5);
        CHECK(times[0] == ClockTicks{10});
        CHECK(times[4] == ClockTicks{50});
    }

    SECTION("view() computes elements on demand") {
        auto v = series->view();

        // Access specific element without iterating all
        auto it = v.begin();
        std::advance(it, 2);
        CHECK((*it).time() == ClockTicks{30});
    }
}

TEST_CASE("DigitalEventSeries::view() - Relative backend", "[DigitalEventSeries][interface][relative]") {
    auto series = RelativeBackend::create();

    SECTION("view() returns relative ClockTicks without TimeFrame") {
        auto v = series->view();

        std::vector<ClockTicks> times;
        for (auto event: v) {
            times.push_back(event.time());
        }

        REQUIRE(times.size() == 5);
        CHECK(times[0] == ClockTicks{10});
        CHECK(times[4] == ClockTicks{50});
        CHECK(series->getTimeFrame() == nullptr);
    }

    SECTION("view() supports range algorithms") {
        auto v = series->view();
        CHECK(std::ranges::distance(v) == 5);
    }
}

TEST_CASE("DigitalEventSeries::view() - Empty series all backends", "[DigitalEventSeries][interface][empty]") {
    SECTION("Owning empty") {
        auto series = OwningBackend::createEmpty();
        auto v = series->view();
        CHECK(std::ranges::distance(v) == 0);
        CHECK(v.begin() == v.end());
    }

    SECTION("View empty") {
        auto series = ViewBackend::createEmpty();
        auto v = series->view();
        CHECK(std::ranges::distance(v) == 0);
    }

    SECTION("Lazy empty") {
        auto series = LazyBackend::createEmpty();
        auto v = series->view();
        CHECK(std::ranges::distance(v) == 0);
    }

    SECTION("Relative empty") {
        auto series = RelativeBackend::createEmpty();
        auto v = series->view();
        CHECK(std::ranges::distance(v) == 0);
    }
}

// =============================================================================
// size() Tests for All Backends
// =============================================================================

TEST_CASE("DigitalEventSeries::size() - All backends", "[DigitalEventSeries][interface][size]") {
    SECTION("Owning backend") {
        auto series = OwningBackend::create();
        CHECK(series->size() == 5);

        auto empty = OwningBackend::createEmpty();
        CHECK(empty->size() == 0);
    }

    SECTION("View backend") {
        auto series = ViewBackend::create();
        CHECK(series->size() == 5);
    }

    SECTION("Lazy backend") {
        auto series = LazyBackend::create();
        CHECK(series->size() == 5);
    }
}

// =============================================================================
// Storage Type Query Tests
// =============================================================================

TEST_CASE("DigitalEventSeries storage type queries", "[DigitalEventSeries][interface][storage]") {
    SECTION("Owning backend") {
        auto series = OwningBackend::create();
        CHECK(series->getStorageType() == DigitalEventStorageType::Owning);
        CHECK_FALSE(series->isView());
        CHECK_FALSE(series->isLazy());
    }

    SECTION("View backend") {
        auto series = ViewBackend::create();
        CHECK(series->getStorageType() == DigitalEventStorageType::View);
        CHECK(series->isView());
        CHECK_FALSE(series->isLazy());
    }

    SECTION("Lazy backend") {
        auto series = LazyBackend::create();
        CHECK(series->getStorageType() == DigitalEventStorageType::Lazy);
        CHECK_FALSE(series->isView());
        CHECK(series->isLazy());
    }
}

// =============================================================================
// Mutation Tests (should work for Owning, throw for View/Lazy)
// =============================================================================

TEST_CASE("DigitalEventSeries mutation - Owning backend", "[DigitalEventSeries][interface][mutation][owning]") {
    auto series = OwningBackend::createEmpty();

    SECTION("addEvent works") {
        series->addEvent(TimeFrameIndex{100});
        CHECK(series->size() == 1);

        series->addEvent(TimeFrameIndex{50});
        CHECK(series->size() == 2);

        // Should be sorted
        auto v = series->view();
        auto it = v.begin();
        CHECK((*it).time() == ClockTicks{50});
        ++it;
        CHECK((*it).time() == ClockTicks{100});
    }

    SECTION("removeEvent works") {
        series->addEvent(TimeFrameIndex{10});
        series->addEvent(TimeFrameIndex{20});
        series->addEvent(TimeFrameIndex{30});

        bool removed = series->removeEvent(TimeFrameIndex{20});
        CHECK(removed);
        CHECK(series->size() == 2);

        // Non-existent event
        bool not_removed = series->removeEvent(TimeFrameIndex{999});
        CHECK_FALSE(not_removed);
    }

    SECTION("clear works") {
        series->addEvent(TimeFrameIndex{10});
        series->addEvent(TimeFrameIndex{20});

        series->clear();
        CHECK(series->size() == 0);
    }
}

TEST_CASE("DigitalEventSeries mutation - View backend throws", "[DigitalEventSeries][interface][mutation][view]") {
    auto series = ViewBackend::create();

    SECTION("addEvent throws") {
        CHECK_THROWS_AS(series->addEvent(TimeFrameIndex{100}), std::runtime_error);
    }

    SECTION("removeEvent throws") {
        CHECK_THROWS_AS(series->removeEvent(TimeFrameIndex{10}), std::runtime_error);
    }

    SECTION("clear throws") {
        CHECK_THROWS_AS(series->clear(), std::runtime_error);
    }
}

TEST_CASE("DigitalEventSeries mutation - Lazy backend throws", "[DigitalEventSeries][interface][mutation][lazy]") {
    auto series = LazyBackend::create();

    SECTION("addEvent throws") {
        CHECK_THROWS_AS(series->addEvent(TimeFrameIndex{100}), std::runtime_error);
    }

    SECTION("removeEvent throws") {
        CHECK_THROWS_AS(series->removeEvent(TimeFrameIndex{10}), std::runtime_error);
    }

    SECTION("clear throws") {
        CHECK_THROWS_AS(series->clear(), std::runtime_error);
    }
}

// =============================================================================
// materialize() Tests
// =============================================================================

TEST_CASE("DigitalEventSeries::materialize() - All backends", "[DigitalEventSeries][interface][materialize]") {
    SECTION("Owning to Owning") {
        auto series = OwningBackend::create();
        auto materialized = series->materialize();

        CHECK(materialized->getStorageType() == DigitalEventStorageType::Owning);
        CHECK(materialized->size() == 5);

        // Should be independent copy
        series->clear();
        CHECK(materialized->size() == 5);
    }

    SECTION("View to Owning") {
        auto series = ViewBackend::create();
        auto materialized = series->materialize();

        CHECK(materialized->getStorageType() == DigitalEventStorageType::Owning);
        CHECK(materialized->size() == 5);
        CHECK_FALSE(materialized->isView());

        // Should now be mutable
        materialized->addEvent(TimeFrameIndex{25});
        CHECK(materialized->size() == 6);
    }

    SECTION("Lazy to Owning") {
        auto series = LazyBackend::create();
        auto materialized = series->materialize();

        CHECK(materialized->getStorageType() == DigitalEventStorageType::Owning);
        CHECK(materialized->size() == 5);
        CHECK_FALSE(materialized->isLazy());

        // Should now be mutable
        materialized->addEvent(TimeFrameIndex{25});
        CHECK(materialized->size() == 6);
    }

    SECTION("Materialized content matches original") {
        auto owning = OwningBackend::create();
        auto view_series = ViewBackend::create();
        auto lazy = LazyBackend::create();

        auto mat_owning = owning->materialize();
        auto mat_view = view_series->materialize();
        auto mat_lazy = lazy->materialize();

        // All should have same events
        auto check_events = [](std::shared_ptr<DigitalEventSeries> s) {
            auto v = s->view();
            std::vector<ClockTicks> times;
            for (auto e: v) { times.push_back(e.time()); }
            return times;
        };

        auto times_owning = check_events(mat_owning);
        auto times_view = check_events(mat_view);
        auto times_lazy = check_events(mat_lazy);

        CHECK(times_owning == times_view);
        CHECK(times_owning == times_lazy);
    }
}

// =============================================================================
// TimeFrame Integration Tests
// =============================================================================

TEST_CASE("DigitalEventSeries TimeFrame integration", "[DigitalEventSeries][interface][timeframe]") {
    auto time_frame = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100});

    SECTION("setTimeFrame and getTimeFrame") {
        auto series = std::make_shared<DigitalEventSeries>();
        CHECK(series->getTimeFrame() == nullptr);

        series->setTimeFrame(time_frame);
        CHECK(series->getTimeFrame() == time_frame);
    }

    SECTION("viewTimesInRange returns clock ticks with same TimeFrame") {
        std::vector<int> uniform_times;
        uniform_times.reserve(101);
        for (int i = 0; i <= 100; ++i) {
            uniform_times.push_back(i);
        }
        auto uniform_time_frame = std::make_shared<TimeFrame>(uniform_times);

        auto series = OwningBackend::create();
        series->setTimeFrame(uniform_time_frame);

        auto range = series->viewTimesInRange(TimeFrameIndex{15}, TimeFrameIndex{35}, *uniform_time_frame);

        std::vector<ClockTicks> events;
        for (auto e: range) {
            events.push_back(e);
        }

        // Should get events at clock ticks 20 and 30
        CHECK(events.size() == 2);
        CHECK(events[0] == ClockTicks{20});
        CHECK(events[1] == ClockTicks{30});
    }
}

// =============================================================================
// viewInRange Tests
// =============================================================================

TEST_CASE("DigitalEventSeries::viewInRange - All backends", "[DigitalEventSeries][interface][range]") {
    std::vector<int> uniform_times;
    uniform_times.reserve(101);
    for (int i = 0; i <= 100; ++i) {
        uniform_times.push_back(i);
    }
    auto time_frame = std::make_shared<TimeFrame>(uniform_times);

    SECTION("Owning backend range query") {
        auto series = OwningBackend::create();
        series->setTimeFrame(time_frame);

        auto range = series->viewInRange(TimeFrameIndex{15}, TimeFrameIndex{45}, *time_frame);

        std::vector<ClockTicks> events;
        for (auto e: range) {
            events.push_back(e.value());
        }

        CHECK(events.size() == 3);
        CHECK(events[0] == ClockTicks{20});
        CHECK(events[1] == ClockTicks{30});
        CHECK(events[2] == ClockTicks{40});
    }

    SECTION("View backend range query") {
        auto series = ViewBackend::create();
        series->setTimeFrame(time_frame);

        auto range = series->viewInRange(TimeFrameIndex{25}, TimeFrameIndex{55}, *time_frame);

        std::vector<ClockTicks> events;
        for (auto e: range) {
            events.push_back(e.value());
        }

        CHECK(events.size() == 3);
        CHECK(events[0] == ClockTicks{30});
        CHECK(events[1] == ClockTicks{40});
        CHECK(events[2] == ClockTicks{50});
    }

    SECTION("Lazy backend range query") {
        auto series = LazyBackend::create();
        series->setTimeFrame(time_frame);

        auto range = series->viewInRange(TimeFrameIndex{10}, TimeFrameIndex{30}, *time_frame);

        std::vector<ClockTicks> events;
        for (auto e: range) {
            events.push_back(e.value());
        }

        CHECK(events.size() == 3);
        CHECK(events[0] == ClockTicks{10});
        CHECK(events[1] == ClockTicks{20});
        CHECK(events[2] == ClockTicks{30});
    }

    SECTION("Empty range returns empty") {
        auto series = OwningBackend::create();
        series->setTimeFrame(time_frame);
        auto range = series->viewInRange(TimeFrameIndex{100}, TimeFrameIndex{200}, *time_frame);
        CHECK(std::ranges::distance(range) == 0);
    }

    SECTION("Range boundary conditions") {
        auto series = OwningBackend::create();
        series->setTimeFrame(time_frame);

        // Exact match on boundaries
        auto range = series->viewInRange(TimeFrameIndex{20}, TimeFrameIndex{40}, *time_frame);
        std::vector<ClockTicks> events;
        for (auto e: range) {
            events.push_back(e.value());
        }

        CHECK(events.size() == 3);
        CHECK(events[0] == ClockTicks{20});
        CHECK(events[1] == ClockTicks{30});
        CHECK(events[2] == ClockTicks{40});
    }
}

// =============================================================================
// createView Factory Method Tests
// =============================================================================

TEST_CASE("DigitalEventSeries::createView by time range", "[DigitalEventSeries][interface][factory]") {
    auto source = OwningBackend::create();

    SECTION("Creates valid view") {
        auto view_series = DigitalEventSeries::createView(source, TimeFrameIndex{15}, TimeFrameIndex{35});

        CHECK(view_series->isView());
        CHECK(view_series->size() == 2);
    }

    SECTION("View reflects source data") {
        auto view_series = DigitalEventSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});

        std::vector<ClockTicks> view_times;
        for (auto e: view_series->view()) {
            view_times.push_back(e.time());
        }

        std::vector<ClockTicks> source_times;
        for (auto e: source->view()) {
            source_times.push_back(e.time());
        }

        CHECK(view_times == source_times);
    }

    SECTION("Empty range creates empty view") {
        auto view_series = DigitalEventSeries::createView(source, TimeFrameIndex{100}, TimeFrameIndex{200});
        CHECK(view_series->size() == 0);
    }
}

TEST_CASE("DigitalEventSeries::createView by EntityIds", "[DigitalEventSeries][interface][factory][entity]") {
    // Need to use DataManager for proper entity IDs
    auto data_manager = std::make_unique<DataManager>();
    auto time_frame = uniform_interval_test::uniformIntervalTestTimeFrame();
    data_manager->setTime(TimeKey("test"), time_frame);

    data_manager->setData<DigitalEventSeries>("events", TimeKey("test"));
    auto source = data_manager->getData<DigitalEventSeries>("events");

    source->addEvent(TimeFrameIndex{10});
    source->addEvent(TimeFrameIndex{20});
    source->addEvent(TimeFrameIndex{30});
    source->addEvent(TimeFrameIndex{40});
    source->addEvent(TimeFrameIndex{50});

    REQUIRE(source->size() == 5);

    SECTION("Filter by subset of EntityIds") {
        std::unordered_set<EntityId> filter{source->view()[1].id(), source->view()[3].id()};
        auto view_series = DigitalEventSeries::createView(source, filter);

        CHECK(view_series->isView());
        CHECK(view_series->size() == 2);

        std::vector<ClockTicks> times;
        for (auto e: view_series->view()) {
            times.push_back(e.time());
        }

        CHECK(times[0] == ClockTicks{20});
        CHECK(times[1] == ClockTicks{40});
    }
}

// =============================================================================
// Legacy Interface Compatibility Tests
// =============================================================================

TEST_CASE("DigitalEventSeries legacy interface", "[DigitalEventSeries][interface][legacy]") {
    SECTION("getEventSeries returns sorted vector - Owning") {
        auto series = OwningBackend::create();
        auto const & vec = series->view();

        REQUIRE(series->size() == 5);
        CHECK(vec[0].time() == ClockTicks{10});
        CHECK(vec[4].time() == ClockTicks{50});
    }

    SECTION("getEventSeries returns sorted vector - View") {
        auto series = ViewBackend::create();
        auto const & vec = series->view();

        REQUIRE(series->size() == 5);
        CHECK(vec[0].time() == ClockTicks{10});
    }

    SECTION("getEventSeries returns sorted vector - Lazy") {
        auto series = LazyBackend::create();
        auto const & vec = series->view();

        REQUIRE(series->size() == 5);
        REQUIRE(vec[0].time() == ClockTicks{10});
    }
}

TEST_CASE("DigitalEventSeries::createView view-of-a-view strictly intersects parent view",
          "[DigitalEventSeries][interface][factory][view]") {
    auto data_manager = std::make_unique<DataManager>();
    std::vector<int> tf_times(100);
    std::iota(tf_times.begin(), tf_times.end(), 0);
    data_manager->setTime(TimeKey("test"), std::make_shared<TimeFrame>(tf_times));

    data_manager->setData<DigitalEventSeries>("events", TimeKey("test"));
    auto source = data_manager->getData<DigitalEventSeries>("events");
    for (int t = 10; t <= 90; t += 10) {
        source->addEvent(TimeFrameIndex{t});
    }
    REQUIRE(source->size() == 9);

    SECTION("Time-range view of time-range view cannot widen beyond parent") {
        auto view1 = DigitalEventSeries::createView(source, TimeFrameIndex{30}, TimeFrameIndex{70});
        REQUIRE(view1->size() == 5);// 30, 40, 50, 60, 70

        // Query wider on the left [10, 50] -> must intersect with [30, 70] -> {30, 40, 50}
        auto view2 = DigitalEventSeries::createView(view1, TimeFrameIndex{10}, TimeFrameIndex{50});
        REQUIRE(view2->isView());
        REQUIRE(view2->size() == 3);
        CHECK(view2->view()[0].time() == ClockTicks{30});
        CHECK(view2->view()[1].time() == ClockTicks{40});
        CHECK(view2->view()[2].time() == ClockTicks{50});
    }

    SECTION("ViewDigitalEventStorage contiguous range findByEntityId and cache work without sparse indices") {
        auto owning = std::make_shared<OwningDigitalEventStorage>();
        for (int i = 0; i < 9; ++i) {
            owning->addEvent(TimeFrameIndex{(i + 1) * 10}, EntityId{static_cast<uint64_t>(100 + i)});
        }
        ViewDigitalEventStorage view{owning};
        view.filterByTimeRange(TimeFrameIndex{30}, TimeFrameIndex{50});
        CHECK(view.isContiguousRange());
        CHECK(view.size() == 3);
        CHECK(view.tryGetCache().isValid());
        CHECK(view.tryGetCache().cache_size == 3);
        CHECK(view.findByEntityId(EntityId{102}) == std::optional<size_t>{0});
        CHECK(view.findByEntityId(EntityId{104}) == std::optional<size_t>{2});
        CHECK_FALSE(view.findByEntityId(EntityId{100}).has_value());
        CHECK_FALSE(view.findByEntityId(EntityId{105}).has_value());
    }

    SECTION("Time-range view of EntityId view preserves EntityId filter") {
        std::unordered_set<EntityId> filter{source->view()[1].id(), source->view()[3].id(), source->view()[6].id()};// 20, 40, 70
        auto view1 = DigitalEventSeries::createView(source, filter);
        REQUIRE(view1->size() == 3);

        auto view2 = DigitalEventSeries::createView(view1, TimeFrameIndex{10}, TimeFrameIndex{50});
        REQUIRE(view2->size() == 2);
        CHECK(view2->view()[0].time() == ClockTicks{20});
        CHECK(view2->view()[1].time() == ClockTicks{40});
    }

    SECTION("EntityId view of time-range view preserves time-range filter") {
        auto view1 = DigitalEventSeries::createView(source, TimeFrameIndex{30}, TimeFrameIndex{60});                // 30, 40, 50, 60
        std::unordered_set<EntityId> filter{source->view()[0].id(), source->view()[3].id(), source->view()[7].id()};// 10, 40, 80
        auto view2 = DigitalEventSeries::createView(view1, filter);
        REQUIRE(view2->size() == 1);
        CHECK(view2->view()[0].time() == ClockTicks{40});
    }
}

TEST_CASE("DigitalEventSeries Step 3.1b LazyEntityIdIndex tiers, batch erase, and entity lookups",
          "[DigitalEventStorage][DigitalEventSeries][LazyEntityIdIndex]") {
    SECTION("Unbound Owning and RelativeOwning storage stay in Tier 0 with zero hash buckets") {
        OwningDigitalEventStorage unbound_owning({TimeFrameIndex{30}, TimeFrameIndex{10}, TimeFrameIndex{20}});
        CHECK(unbound_owning.entityIndex().tier() == EntityIdIndexTier::UnboundOrEmpty);
        CHECK(unbound_owning.entityIndex().flatBucketCapacity() == 0U);
        CHECK_FALSE(unbound_owning.findByEntityId(EntityId{0}).has_value());
        CHECK_FALSE(unbound_owning.findByEntityId(EntityId{1}).has_value());

        RelativeOwningDigitalEventStorage unbound_rel({ClockTicks{-10}, ClockTicks{0}, ClockTicks{15}});
        CHECK(unbound_rel.entityIndex().tier() == EntityIdIndexTier::UnboundOrEmpty);
        CHECK(unbound_rel.entityIndex().flatBucketCapacity() == 0U);
        CHECK_FALSE(unbound_rel.findByEntityId(EntityId{0}).has_value());
    }

    SECTION("Contiguous setEntityIds and RelativeOwning stay in Tier 1; non-contiguous builds lazily") {
        OwningDigitalEventStorage owning({TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}, TimeFrameIndex{40}});
        owning.setEntityIds({EntityId{500}, EntityId{501}, EntityId{502}, EntityId{503}});
        CHECK(owning.entityIndex().tier() == EntityIdIndexTier::ContiguousBase);
        CHECK(owning.entityIndex().flatBucketCapacity() == 0U);
        CHECK(owning.findByEntityId(EntityId{502}) == std::optional<size_t>{2});
        CHECK(owning.entityIndex().flatBucketCapacity() == 0U);

        // RelativeOwning with non-contiguous IDs allocates zero buckets until findByEntityId is called
        RelativeOwningDigitalEventStorage rel(
                {ClockTicks{10}, ClockTicks{-5}, ClockTicks{25}},
                {EntityId{101}, EntityId{100}, EntityId{109}});
        CHECK(rel.entityIndex().tier() == EntityIdIndexTier::LazyFlatHash);
        CHECK_FALSE(rel.entityIndex().isFlatTableReady());
        CHECK(rel.entityIndex().flatBucketCapacity() == 0U);
        CHECK(rel.findByEntityId(EntityId{109}) == std::optional<size_t>{2});
        CHECK(rel.entityIndex().isFlatTableReady());
    }

    SECTION("Batch removeByEntityIds compacts in one pass and respects CoW zero-match no-detach") {
        DigitalEventStorageWrapper wrapper(OwningDigitalEventStorage(
                {TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}, TimeFrameIndex{40}, TimeFrameIndex{50}},
                {EntityId{11}, EntityId{12}, EntityId{13}, EntityId{14}, EntityId{15}}));
        auto const shared_before = wrapper.getSharedOwningStorage();
        REQUIRE(wrapper.isStorageShared());

        // Zero matches (including sentinel 0) must not detach shared owning storage
        CHECK(wrapper.removeByEntityIds({EntityId{0}, EntityId{999}}) == 0U);
        CHECK(wrapper.getSharedOwningStorage().get() == shared_before.get());

        // Matching batch detaches once, preserves shared snapshot, and updates survivor indices
        CHECK(wrapper.removeByEntityIds({EntityId{12}, EntityId{14}}) == 2U);
        CHECK(shared_before->size() == 5U);
        CHECK(wrapper.size() == 3U);
        CHECK(wrapper.findByEntityId(EntityId{11}) == std::optional<size_t>{0});
        CHECK(wrapper.findByEntityId(EntityId{13}) == std::optional<size_t>{1});
        CHECK(wrapper.findByEntityId(EntityId{15}) == std::optional<size_t>{2});
        CHECK_FALSE(wrapper.findByEntityId(EntityId{12}).has_value());
    }

    SECTION("findTimeByEntityId and getEventByEntityId work across Owning, View, and RelativeOwning") {
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400, 500});
        auto reg = std::make_shared<EntityRegistry>();
        EntityId const clock_id = reg->registerTimeFrame("ev_clock");
        tf->bindContainerIdentity(reg, clock_id);

        auto series = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{5}});
        series->setTimeFrame(tf);
        (void) series->bindAndRebuildEntityIds("spikes", reg, clock_id);

        EntityId const e0 = series->getStoredEntityId(0);
        EntityId const e1 = series->getStoredEntityId(1);
        EntityId const e2 = series->getStoredEntityId(2);

        CHECK_FALSE(series->findTimeByEntityId(EntityId{0}).has_value());
        CHECK(series->findTimeByEntityId(e1) == TimeFrameIndex{3});
        CHECK(series->getEventByEntityId(e1) == ClockTicks{300});

        auto subview = DigitalEventSeries::createView(series, TimeFrameIndex{2}, TimeFrameIndex{5});
        CHECK_FALSE(subview->findTimeByEntityId(e0).has_value());
        CHECK(subview->findTimeByEntityId(e2) == TimeFrameIndex{5});
        CHECK(subview->getEventByEntityId(e2) == ClockTicks{500});

        auto rel = DigitalEventSeries::createFromRelativeClockTicks(
                {ClockTicks{-25}, ClockTicks{50}},
                {EntityId{701}, EntityId{702}});
        CHECK_FALSE(rel->findTimeByEntityId(EntityId{702}).has_value());
        CHECK(rel->getEventByEntityId(EntityId{702}) == ClockTicks{50});
    }
}

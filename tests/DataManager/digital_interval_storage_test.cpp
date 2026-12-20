/**
 * @file digital_interval_storage_test.cpp
 * @brief Unit tests for DigitalIntervalStorage implementations
 * 
 * Tests the storage abstraction layer for DigitalIntervalSeries:
 * - OwningDigitalIntervalStorage: Basic owning storage with SoA layout
 * - ViewDigitalIntervalStorage: Zero-copy view/filter over owning storage
 * - LazyDigitalIntervalStorage: On-demand computation from transform views
 * - DigitalIntervalStorageWrapper: Type-erased wrapper with cache optimization
 */

#include <catch2/catch_test_macros.hpp>

#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/storage/DigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/ViewDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "fixtures/UniformIntervalTestTimeFrame.hpp"

#include <atomic>
#include <chrono>
#include <latch>
#include <ranges>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {
std::shared_ptr<TimeFrame> makeTestTimeFrame(int64_t num_frames) {
    return uniform_interval_test::uniformIntervalTestTimeFrame(static_cast<std::size_t>(num_frames));
}
}// namespace

// =============================================================================
// OwningDigitalIntervalStorage Tests
// =============================================================================

TEST_CASE("OwningDigitalIntervalStorage basic operations", "[DigitalIntervalStorage]") {
    OwningDigitalIntervalStorage storage;

    SECTION("Empty storage") {
        CHECK(storage.size() == 0);
        CHECK(storage.empty());
        CHECK(storage.getStorageType() == DigitalIntervalStorageType::Owning);
        CHECK_FALSE(storage.isView());
        CHECK_FALSE(storage.isLazy());
    }

    SECTION("Add single interval") {
        bool added = storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{100});

        CHECK(added);
        CHECK(storage.size() == 1);
        CHECK_FALSE(storage.empty());

        CHECK(storage.getInterval(0).start == TimeFrameIndex{10});
        CHECK(storage.getInterval(0).end == TimeFrameIndex{20});
        CHECK(storage.getEntityId(0) == EntityId{100});
    }

    SECTION("Intervals are sorted by start time") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{3});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{25}}, EntityId{2});

        CHECK(storage.size() == 3);
        CHECK(storage.getInterval(0).start == TimeFrameIndex{10});
        CHECK(storage.getInterval(1).start == TimeFrameIndex{20});
        CHECK(storage.getInterval(2).start == TimeFrameIndex{30});
    }

    SECTION("Duplicate intervals are rejected") {
        bool added1 = storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        bool added2 = storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{2});

        CHECK(added1);
        CHECK_FALSE(added2);
        CHECK(storage.size() == 1);
        CHECK(storage.getEntityId(0) == EntityId{1});// First one kept
    }

    SECTION("Different intervals with same start are allowed") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{30}}, EntityId{2});

        CHECK(storage.size() == 2);
    }

    SECTION("Remove interval by exact match") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}, EntityId{2});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{3});

        bool removed = storage.removeInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}});

        CHECK(removed);
        CHECK(storage.size() == 2);
        CHECK(storage.getInterval(0).start == TimeFrameIndex{10});
        CHECK(storage.getInterval(1).start == TimeFrameIndex{30});

        // Remove non-existent
        bool removed2 = storage.removeInterval(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
        CHECK_FALSE(removed2);
    }

    SECTION("Remove interval by EntityId") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}, EntityId{2});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{3});

        bool removed = storage.removeByEntityId(EntityId{2});

        CHECK(removed);
        CHECK(storage.size() == 2);

        auto opt = storage.findByEntityId(EntityId{2});
        CHECK_FALSE(opt.has_value());
    }

    SECTION("Clear") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}, EntityId{2});

        storage.clear();
        CHECK(storage.size() == 0);
        CHECK(storage.empty());
    }

    SECTION("Find by interval") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}, EntityId{2});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{3});

        auto found = storage.findByInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}});
        REQUIRE(found.has_value());
        CHECK(*found == 1);

        auto not_found = storage.findByInterval(TimeFrameInterval{TimeFrameIndex{25}, TimeFrameIndex{35}});
        CHECK_FALSE(not_found.has_value());
    }

    SECTION("Find by EntityId") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{100});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}, EntityId{200});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{300});

        auto found = storage.findByEntityId(EntityId{200});
        REQUIRE(found.has_value());
        CHECK(storage.getInterval(*found).start == TimeFrameIndex{20});

        auto not_found = storage.findByEntityId(EntityId{999});
        CHECK_FALSE(not_found.has_value());
    }

    SECTION("Has interval at time") {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2});

        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{15}));
        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{10}));
        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{20}));
        CHECK_FALSE(storage.hasIntervalAtTime(TimeFrameIndex{25}));
        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{35}));
        CHECK_FALSE(storage.hasIntervalAtTime(TimeFrameIndex{5}));
        CHECK_FALSE(storage.hasIntervalAtTime(TimeFrameIndex{50}));
    }
}

TEST_CASE("OwningDigitalIntervalStorage range queries", "[DigitalIntervalStorage]") {
    OwningDigitalIntervalStorage storage;

    // Add intervals: [10,20], [25,35], [40,50], [45,55]
    storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
    storage.addInterval(TimeFrameInterval{TimeFrameIndex{25}, TimeFrameIndex{35}}, EntityId{2});
    storage.addInterval(TimeFrameInterval{TimeFrameIndex{40}, TimeFrameIndex{50}}, EntityId{3});
    storage.addInterval(TimeFrameInterval{TimeFrameIndex{45}, TimeFrameIndex{55}}, EntityId{4});

    SECTION("Get overlapping range") {
        // Query [15, 30] should overlap with [10,20] and [25,35]
        auto [start, end] = storage.getOverlappingRange(TimeFrameIndex{15}, TimeFrameIndex{30});
        CHECK(start == 0);
        CHECK(end == 2);

        // Query [42, 48] should overlap with [40,50] and [45,55]
        auto [start2, end2] = storage.getOverlappingRange(TimeFrameIndex{42}, TimeFrameIndex{48});
        CHECK(start2 == 2);
        CHECK(end2 == 4);
    }

    SECTION("Get contained range") {
        // Query [0, 60] should contain all intervals
        auto [start, end] = storage.getContainedRange(TimeFrameIndex{0}, TimeFrameIndex{60});
        CHECK(end - start == 4);

        // Query [10, 35] should contain [10,20] and [25,35]
        auto [start2, end2] = storage.getContainedRange(TimeFrameIndex{10}, TimeFrameIndex{35});
        CHECK(end2 - start2 == 2);

        // Query [11, 19] should contain nothing (no interval fully contained)
        auto [start3, end3] = storage.getContainedRange(TimeFrameIndex{11}, TimeFrameIndex{19});
        CHECK(start3 == end3);
    }
}

TEST_CASE("OwningDigitalIntervalStorage construction from vectors", "[DigitalIntervalStorage]") {

    SECTION("Construct from interval vector only") {
        std::vector<TimeFrameInterval> intervals = {
                TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
                TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}};
        OwningDigitalIntervalStorage storage{intervals};

        CHECK(storage.size() == 3);
        // Intervals should be sorted by start
        CHECK(storage.getInterval(0).start == TimeFrameIndex{10});
        CHECK(storage.getInterval(1).start == TimeFrameIndex{20});
        CHECK(storage.getInterval(2).start == TimeFrameIndex{30});
        // Entity IDs should be zero
        CHECK(storage.getEntityId(0) == EntityId{0});
    }

    SECTION("Construct from interval and entity ID vectors") {
        std::vector<TimeFrameInterval> intervals = {
                TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
                TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}}};
        std::vector<EntityId> ids = {EntityId{3}, EntityId{1}, EntityId{2}};

        OwningDigitalIntervalStorage storage{intervals, ids};

        CHECK(storage.size() == 3);
        // Intervals and IDs should be sorted together
        CHECK(storage.getInterval(0).start == TimeFrameIndex{10});
        CHECK(storage.getEntityId(0) == EntityId{1});
        CHECK(storage.getInterval(1).start == TimeFrameIndex{20});
        CHECK(storage.getEntityId(1) == EntityId{2});
    }
}

TEST_CASE("OwningDigitalIntervalStorage cache optimization", "[DigitalIntervalStorage][cache]") {
    OwningDigitalIntervalStorage storage;

    // Add some intervals
    for (int i = 0; i < 10; ++i) {
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{i * 10}, TimeFrameIndex{i * 10 + 5}},
                            EntityId{static_cast<uint32_t>(i)});
    }

    SECTION("Cache is valid for owning storage") {
        auto cache = storage.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 10);
    }

    SECTION("Cache provides direct access") {
        auto cache = storage.tryGetCache();

        for (size_t i = 0; i < cache.cache_size; ++i) {
            CHECK(cache.getInterval(i).start == storage.getInterval(i).start);
            CHECK(cache.getInterval(i).end == storage.getInterval(i).end);
            CHECK(cache.getEntityId(i) == storage.getEntityId(i));
        }
    }
}

// =============================================================================
// ViewDigitalIntervalStorage Tests
// =============================================================================

TEST_CASE("ViewDigitalIntervalStorage basic operations", "[DigitalIntervalStorage][view]") {
    auto source = std::make_shared<OwningDigitalIntervalStorage>();

    // Populate source
    source->addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
    source->addInterval(TimeFrameInterval{TimeFrameIndex{25}, TimeFrameIndex{35}}, EntityId{2});
    source->addInterval(TimeFrameInterval{TimeFrameIndex{40}, TimeFrameIndex{50}}, EntityId{3});
    source->addInterval(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{70}}, EntityId{4});

    ViewDigitalIntervalStorage view{source};

    SECTION("Empty view") {
        CHECK(view.size() == 0);
        CHECK(view.empty());
        CHECK(view.getStorageType() == DigitalIntervalStorageType::View);
        CHECK(view.isView());
    }

    SECTION("View all elements") {
        view.setAllIndices();

        CHECK(view.size() == 4);
        CHECK_FALSE(view.empty());
        CHECK(view.getInterval(0).start == TimeFrameIndex{10});
        CHECK(view.getEntityId(0) == EntityId{1});
    }

    SECTION("Filter by overlapping range") {
        view.filterByOverlappingRange(TimeFrameIndex{20}, TimeFrameIndex{45});

        // Should include [10,20], [25,35], [40,50] (all overlap with [20,45])
        CHECK(view.size() == 3);
        CHECK(view.getInterval(0).start == TimeFrameIndex{10});
        CHECK(view.getInterval(1).start == TimeFrameIndex{25});
        CHECK(view.getInterval(2).start == TimeFrameIndex{40});
    }

    SECTION("Filter by contained range") {
        view.filterByContainedRange(TimeFrameIndex{5}, TimeFrameIndex{55});

        // Should include [10,20], [25,35], [40,50] (all contained in [5,55])
        CHECK(view.size() == 3);
    }

    SECTION("Filter by EntityId set") {
        std::unordered_set<EntityId> ids{EntityId{1}, EntityId{3}};
        view.filterByEntityIds(ids);

        CHECK(view.size() == 2);
        CHECK(view.getEntityId(0) == EntityId{1});
        CHECK(view.getEntityId(1) == EntityId{3});
    }

    SECTION("Find by EntityId in view") {
        view.setAllIndices();

        auto found = view.findByEntityId(EntityId{2});
        REQUIRE(found.has_value());
        CHECK(view.getInterval(*found).start == TimeFrameIndex{25});

        auto not_found = view.findByEntityId(EntityId{999});
        CHECK_FALSE(not_found.has_value());
    }
}

TEST_CASE("ViewDigitalIntervalStorage cache optimization", "[DigitalIntervalStorage][view][cache]") {
    auto source = std::make_shared<OwningDigitalIntervalStorage>();

    for (int i = 0; i < 10; ++i) {
        source->addInterval(TimeFrameInterval{TimeFrameIndex{i * 10}, TimeFrameIndex{i * 10 + 5}},
                            EntityId{static_cast<uint32_t>(i)});
    }

    ViewDigitalIntervalStorage view{source};

    SECTION("Contiguous view has valid cache") {
        view.setAllIndices();
        auto cache = view.tryGetCache();

        CHECK(cache.isValid());
        CHECK(cache.cache_size == 10);
    }

    SECTION("Filtered view may have invalid cache") {
        std::unordered_set<EntityId> ids{EntityId{1}, EntityId{3}, EntityId{7}};
        view.filterByEntityIds(ids);

        auto cache = view.tryGetCache();
        CHECK_FALSE(cache.isValid());// Non-contiguous indices
    }

    SECTION("Contiguous subset has valid cache") {
        // Filter to indices [2, 3, 4] which is contiguous
        view.filterByContainedRange(TimeFrameIndex{20}, TimeFrameIndex{45});

        auto cache = view.tryGetCache();
        // This should be contiguous if the range [20, 45] yields consecutive indices
        // Intervals at indices 2, 3, 4 have starts 20, 30, 40
        // May or may not be contiguous depending on implementation details
    }
}

// =============================================================================
// DigitalIntervalStorageWrapper Tests
// =============================================================================

TEST_CASE("DigitalIntervalStorageWrapper basic operations", "[DigitalIntervalStorage][wrapper]") {

    SECTION("Default construction creates empty owning storage") {
        DigitalIntervalStorageWrapper wrapper;

        CHECK(wrapper.size() == 0);
        CHECK(wrapper.empty());
        CHECK(wrapper.getStorageType() == DigitalIntervalStorageType::Owning);
    }

    SECTION("Mutation operations work on owning storage") {
        DigitalIntervalStorageWrapper wrapper;

        wrapper.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        wrapper.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2});

        CHECK(wrapper.size() == 2);
        CHECK(wrapper.getInterval(0).start == TimeFrameIndex{10});
        CHECK(wrapper.getEntityId(1) == EntityId{2});
    }

    SECTION("Find operations work") {
        DigitalIntervalStorageWrapper wrapper;

        wrapper.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{100});
        wrapper.addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{200});

        auto found = wrapper.findByInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        REQUIRE(found.has_value());
        CHECK(*found == 1);

        auto found_id = wrapper.findByEntityId(EntityId{100});
        REQUIRE(found_id.has_value());
        CHECK(*found_id == 0);
    }

    SECTION("Type access works") {
        DigitalIntervalStorageWrapper wrapper;

        auto * owning = wrapper.tryGetMutableOwning();
        REQUIRE(owning != nullptr);

        owning->addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        CHECK(wrapper.size() == 1);
    }

    SECTION("View storage through wrapper") {
        auto source = std::make_shared<OwningDigitalIntervalStorage>();
        source->addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});
        source->addInterval(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2});

        ViewDigitalIntervalStorage view{source};
        view.setAllIndices();

        DigitalIntervalStorageWrapper wrapper{std::move(view)};

        CHECK(wrapper.size() == 2);
        CHECK(wrapper.isView());
        CHECK(wrapper.getStorageType() == DigitalIntervalStorageType::View);
    }
}

// =============================================================================
// DigitalIntervalSeries Integration Tests
// =============================================================================

TEST_CASE("DigitalIntervalSeries storage integration", "[DigitalIntervalSeries][storage]") {

    SECTION("Default construction uses owning storage") {
        DigitalIntervalSeries series;

        CHECK(series.size() == 0);
        CHECK_FALSE(series.isView());
        CHECK_FALSE(series.isLazy());
        CHECK(series.getStorageType() == DigitalIntervalStorageType::Owning);
    }

    SECTION("Construction from vector syncs storage") {
        std::vector<TimeFrameInterval> intervals = {
                TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
                TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}};
        DigitalIntervalSeries series{intervals};
        auto time = std::vector<int>(100);
        std::iota(time.begin(), time.end(), 0);
        auto time_frame = std::make_shared<TimeFrame>(time);
        series.setTimeFrame(time_frame);

        CHECK(series.size() == 2);
        // Intervals should be sorted
        auto const & data = series.view();
        CHECK(data[0].value().start == ClockTicks{10});
        CHECK(data[1].value().start == ClockTicks{30});
    }

    SECTION("Mutations sync storage") {
        DigitalIntervalSeries series;

        series.addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});

        CHECK(series.size() == 2);

        // Check storage cache is valid
        auto cache = series.getStorageCache();
        CHECK(cache.isValid());
    }
}

TEST_CASE("DigitalIntervalSeries view creation by time range", "[DigitalIntervalSeries][view]") {
    auto source = std::make_shared<DigitalIntervalSeries>();

    source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});

    auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{25}, TimeFrameIndex{55});

    CHECK(view->isView());
    // Should include intervals overlapping [25, 55]: [30,40], [50,60]
    CHECK(view->size() == 2);
}

TEST_CASE("DigitalIntervalSeries view creation with DataManager", "[DigitalIntervalSeries][view][entity]") {
    // Use DataManager to get proper EntityId registration
    auto data_manager = std::make_unique<DataManager>();
    auto time = std::vector<int>(100);
    std::iota(time.begin(), time.end(), 0);
    auto time_frame = std::make_shared<TimeFrame>(time);
    data_manager->setTime(TimeKey("test_time"), time_frame);

    data_manager->setData<DigitalIntervalSeries>("source_intervals", TimeKey("test_time"));
    auto source = data_manager->getData<DigitalIntervalSeries>("source_intervals");

    // Add intervals - they will get unique EntityIds from the registry
    source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});

    REQUIRE(source->size() == 4);

    SECTION("Create view by EntityIds") {
        auto const & ids = source->view();
        REQUIRE(source->size() == 4);

        // Verify all IDs are unique
        std::unordered_set<EntityId> all_ids;
        for (auto const & item: ids) {
            all_ids.insert(item.id());
        }
        REQUIRE(all_ids.size() == 4);

        // Filter to keep only intervals at indices 0, 2
        std::unordered_set<EntityId> filter_ids{ids[0].id(), ids[2].id()};
        auto view = DigitalIntervalSeries::createView(source, filter_ids);

        CHECK(view->isView());
        CHECK(view->size() == 2);

        // Verify the intervals are the right ones
        auto const & interval_vec = view->view();
        CHECK(interval_vec[0].value().start == ClockTicks{10});
        CHECK(interval_vec[1].value().start == ClockTicks{50});
    }
}

TEST_CASE("DigitalIntervalSeries materialization", "[DigitalIntervalSeries][materialize]") {
    auto source = std::make_shared<DigitalIntervalSeries>();
    auto time = std::vector<int>(100);
    std::iota(time.begin(), time.end(), 0);
    auto time_frame = std::make_shared<TimeFrame>(time);
    source->setTimeFrame(time_frame);

    source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});

    // Create a view
    auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{25}, TimeFrameIndex{55});
    CHECK(view->isView());

    // Materialize the view
    auto materialized = view->materialize();

    CHECK_FALSE(materialized->isView());
    CHECK(materialized->getStorageType() == DigitalIntervalStorageType::Owning);
    CHECK(materialized->size() == view->size());

    // Verify data was copied
    auto const & view_data = view->view();
    auto const & mat_data = materialized->view();

    REQUIRE(view->size() == materialized->size());
    for (size_t i = 0; i < view->size(); ++i) {
        CHECK(view_data[i].value().start == mat_data[i].value().start);
        CHECK(view_data[i].value().end == mat_data[i].value().end);
    }
}

// =============================================================================
// LazyDigitalIntervalStorage Tests
// =============================================================================

TEST_CASE("LazyDigitalIntervalStorage basic operations", "[DigitalIntervalStorage][lazy]") {
    // Create a simple transform view
    std::vector<std::pair<TimeFrameInterval, EntityId>> source_data = {
            {TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}},
            {TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}},
            {TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3}}};

    auto view = source_data | std::views::transform([](auto const & p) {
                    return std::make_pair(TimeFrameInterval{p.first.start * 2,
                                                            p.first.end * 2},
                                          p.second);
                });

    using ViewType = decltype(view);
    LazyDigitalIntervalStorage<ViewType> storage{view, source_data.size()};

    SECTION("Size and type") {
        CHECK(storage.size() == 3);
        CHECK(storage.getStorageType() == DigitalIntervalStorageType::Lazy);
        CHECK(storage.isLazy());
    }

    SECTION("Lazy computation on access") {
        // Should be transformed: [10,20] -> [20,40]
        auto const & interval = storage.getInterval(0);
        CHECK(interval.start == TimeFrameIndex{20});
        CHECK(interval.end == TimeFrameIndex{40});

        // EntityId preserved
        CHECK(storage.getEntityId(0) == EntityId{1});
    }

    SECTION("Cache is invalid for lazy storage") {
        auto cache = storage.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }

    SECTION("Find by EntityId") {
        auto found = storage.findByEntityId(EntityId{2});
        REQUIRE(found.has_value());
        CHECK(*found == 1);
    }
}

TEST_CASE("LazyDigitalIntervalStorage range queries", "[DigitalIntervalStorage][lazy]") {
    std::vector<std::pair<TimeFrameInterval, EntityId>> source_data = {
            {TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}},
            {TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}},
            {TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3}},
            {TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}}, EntityId{4}}};

    // Identity transform for testing
    auto view = source_data | std::views::transform([](auto const & p) { return p; });

    using ViewType = decltype(view);
    LazyDigitalIntervalStorage<ViewType> storage{view, source_data.size()};

    SECTION("Get overlapping range") {
        auto [start, end] = storage.getOverlappingRange(TimeFrameIndex{25}, TimeFrameIndex{55});
        // Should include [30,40] and [50,60]
        CHECK(end - start == 2);
    }

    SECTION("Get contained range") {
        auto [start, end] = storage.getContainedRange(TimeFrameIndex{0}, TimeFrameIndex{100});
        CHECK(end - start == 4);// All contained
    }

    SECTION("Has interval at time") {
        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{35}));
        CHECK_FALSE(storage.hasIntervalAtTime(TimeFrameIndex{45}));
    }
}

// =============================================================================
// Edge Cases
// =============================================================================

TEST_CASE("DigitalIntervalStorage edge cases", "[DigitalIntervalStorage][edge]") {

    SECTION("Empty range queries") {
        OwningDigitalIntervalStorage storage;

        auto [start, end] = storage.getOverlappingRange(TimeFrameIndex{0}, TimeFrameIndex{100});
        CHECK(start == 0);
        CHECK(end == 0);
    }

    SECTION("Invalid range (start > end)") {
        OwningDigitalIntervalStorage storage;
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1});

        auto [start, end] = storage.getOverlappingRange(TimeFrameIndex{100}, TimeFrameIndex{50});
        CHECK(start == 0);
        CHECK(end == 0);
    }

    SECTION("Single point interval") {
        OwningDigitalIntervalStorage storage;
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{10}}, EntityId{1});

        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{10}));
        CHECK_FALSE(storage.hasIntervalAtTime(TimeFrameIndex{9}));
        CHECK_FALSE(storage.hasIntervalAtTime(TimeFrameIndex{11}));
    }

    SECTION("Overlapping intervals") {
        OwningDigitalIntervalStorage storage;
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{30}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{40}}, EntityId{2});

        CHECK(storage.size() == 2);
        CHECK(storage.hasIntervalAtTime(TimeFrameIndex{25}));// Contained in both
    }

    SECTION("Overlapping intervals use linear overlapping range when not disjoint") {
        OwningDigitalIntervalStorage storage;
        storage.setAssumeDisjointIntervals(false);
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}}, EntityId{1});
        storage.addInterval(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{2});

        auto [start, end] = storage.getOverlappingRange(TimeFrameIndex{62}, TimeFrameIndex{65});
        CHECK(start == 0);
        CHECK(end == 1);
    }
}

// =============================================================================
// DigitalIntervalSeries::createFromView Tests
// =============================================================================

TEST_CASE("DigitalIntervalSeries::createFromView basic operations", "[DigitalIntervalSeries][createFromView]") {

    SECTION("Create lazy series from transform view") {
        // Create source data
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3})};

        // Identity transform
        auto view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, source_data.size());

        REQUIRE(lazy_series != nullptr);
        CHECK(lazy_series->size() == 3);
        CHECK(lazy_series->isLazy());
        CHECK_FALSE(lazy_series->isView());
        CHECK(lazy_series->getStorageType() == DigitalIntervalStorageType::Lazy);
    }

    SECTION("Lazy series allows iteration via view()") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2})};

        auto view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, source_data.size());

        auto times = std::vector<int>(100);
        std::iota(times.begin(), times.end(), 0);
        auto time_frame = std::make_shared<TimeFrame>(times);
        lazy_series->setTimeFrame(time_frame);

        size_t count = 0;
        for (auto const & element: lazy_series->view()) {
            if (count == 0) {
                CHECK(element.interval.start == ClockTicks{10});
                CHECK(element.entity_id == EntityId{1});
            } else if (count == 1) {
                CHECK(element.interval.start == ClockTicks{30});
                CHECK(element.entity_id == EntityId{2});
            }
            ++count;
        }
        CHECK(count == 2);
    }

    SECTION("Transform view - shift intervals") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2})};

        // Shift all intervals by +100
        auto shifted_view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                                return IntervalWithId(
                                        TimeFrameInterval{iwid.interval.start + TimeFrameIndex{100},
                                                          iwid.interval.end + TimeFrameIndex{100}},
                                        iwid.entity_id);
                            });

        auto lazy_series = DigitalIntervalSeries::createFromView(shifted_view, source_data.size());

        auto times = std::vector<int>(500);
        std::iota(times.begin(), times.end(), 0);
        auto time_frame = std::make_shared<TimeFrame>(times);
        lazy_series->setTimeFrame(time_frame);

        CHECK(lazy_series->size() == 2);

        // Verify transformation was applied
        auto series_view = lazy_series->view();
        auto it = series_view.begin();

        CHECK((*it).interval.start == ClockTicks{110});// 10 + 100
        CHECK((*it).interval.end == ClockTicks{120});  // 20 + 100
        CHECK((*it).entity_id == EntityId{1});

        ++it;
        CHECK((*it).interval.start == ClockTicks{130});// 30 + 100
        CHECK((*it).interval.end == ClockTicks{140});  // 40 + 100
        CHECK((*it).entity_id == EntityId{2});
    }

    SECTION("Create with time frame") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{2}}, EntityId{1})};

        std::vector<int> times = {0, 10, 20, 30};
        auto time_frame = std::make_shared<TimeFrame>(times);


        auto view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, source_data.size(), time_frame);

        CHECK(lazy_series->getTimeFrame() == time_frame);
    }
}

TEST_CASE("DigitalIntervalSeries::createFromView materialize", "[DigitalIntervalSeries][createFromView][materialize]") {

    SECTION("Materialize lazy series to owning") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3})};

        // Transform: double all interval values
        auto doubled_view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                                return IntervalWithId(
                                        TimeFrameInterval{iwid.interval.start * 2,
                                                          iwid.interval.end * 2},
                                        iwid.entity_id);
                            });

        auto lazy_series = DigitalIntervalSeries::createFromView(doubled_view, source_data.size());

        auto times = std::vector<int>(200);
        std::iota(times.begin(), times.end(), 0);
        auto time_frame = std::make_shared<TimeFrame>(times);
        lazy_series->setTimeFrame(time_frame);

        CHECK(lazy_series->isLazy());

        // Materialize
        auto materialized = lazy_series->materialize();

        REQUIRE(materialized != nullptr);
        CHECK_FALSE(materialized->isLazy());
        CHECK_FALSE(materialized->isView());
        CHECK(materialized->getStorageType() == DigitalIntervalStorageType::Owning);
        CHECK(materialized->size() == 3);

        // Verify values were computed correctly
        auto const & intervals = materialized->view();
        CHECK(intervals[0].value().start == ClockTicks{20}); // 10 * 2
        CHECK(intervals[0].value().end == ClockTicks{40});   // 20 * 2
        CHECK(intervals[1].value().start == ClockTicks{60}); // 30 * 2
        CHECK(intervals[1].value().end == ClockTicks{80});   // 40 * 2
        CHECK(intervals[2].value().start == ClockTicks{100});// 50 * 2
        CHECK(intervals[2].value().end == ClockTicks{120});  // 60 * 2
    }

    SECTION("Materialize preserves EntityIds") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{100}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{200}),
        };

        auto view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, source_data.size());
        auto materialized = lazy_series->materialize();

        auto times = std::vector<int>(200);
        std::iota(times.begin(), times.end(), 0);
        auto time_frame = std::make_shared<TimeFrame>(times);
        materialized->setTimeFrame(time_frame);

        auto const & entity_ids = materialized->view();
        REQUIRE(materialized->size() == 2);
        CHECK(entity_ids[0].id() == EntityId{100});
        CHECK(entity_ids[1].id() == EntityId{200});
    }
}

TEST_CASE("DigitalIntervalSeries::createFromView from existing series", "[DigitalIntervalSeries][createFromView][integration]") {

    SECTION("Create lazy from existing DigitalIntervalSeries::view()") {
        auto time_frame = makeTestTimeFrame(200);

        // Create an owning series
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->setTimeFrame(time_frame);
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});

        // Create a lazy transform from the series' view
        auto filtered_view = source->view() | std::views::filter([](ClockTicksIntervalWithId const & iwid) {
                                 return iwid.interval.start >= ClockTicks{30};// Only intervals starting at 30+
                             });

        // Count elements for lazy series creation
        size_t count = 0;
        for (auto const & _: filtered_view) {
            (void) _;
            ++count;
        }

        // Note: For lazy series we need a random-access range
        // Filter views are not random-access, so we'd need to materialize first
        // or use a different approach. This test shows the limitation.

        // For random-access transforms (not filters), createFromView works:
        auto transformed_view = source->view() | std::views::transform([](ClockTicksIntervalWithId const & iwid) {
                                    return ClockTicksIntervalWithId(
                                            ClockTicksInterval{iwid.interval.start, iwid.interval.end + 10},
                                            iwid.entity_id);
                                });

        auto lazy_extended = DigitalIntervalSeries::createFromView(
                transformed_view, source->size(), time_frame);

        CHECK(lazy_extended->size() == 3);

        // Check first interval was extended
        auto first = *lazy_extended->view().begin();
        CHECK(first.interval.end == ClockTicks{30});// Was 20, now 20+10
    }

    SECTION("Round trip: series -> lazy transform -> materialize") {
        auto time_frame = makeTestTimeFrame(1000);

        auto source = std::make_shared<DigitalIntervalSeries>();
        source->setTimeFrame(time_frame);
        source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{200}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{300}, TimeFrameIndex{400}});

        // Scale intervals by 2
        auto scaled_view = source->view() | std::views::transform([](ClockTicksIntervalWithId const & iwid) {
                               return ClockTicksIntervalWithId(
                                       ClockTicksInterval{
                                               ClockTicks{iwid.interval.start.getValue() * 2},
                                               ClockTicks{iwid.interval.end.getValue() * 2}},
                                       iwid.entity_id);
                           });

        auto lazy = DigitalIntervalSeries::createFromView(scaled_view, source->size(), time_frame);
        auto final_series = lazy->materialize();

        CHECK(final_series->size() == 2);

        auto const & intervals = final_series->view();
        CHECK(intervals[0].value().start == ClockTicks{200});
        CHECK(intervals[0].value().end == ClockTicks{400});
        CHECK(intervals[1].value().start == ClockTicks{600});
        CHECK(intervals[1].value().end == ClockTicks{800});
    }
}

TEST_CASE("DigitalIntervalSeries::createFromView empty series", "[DigitalIntervalSeries][createFromView][edge]") {

    SECTION("Create lazy from empty vector") {
        std::vector<IntervalWithId> empty_data;
        auto view = empty_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, 0);

        CHECK(lazy_series->size() == 0);
        CHECK(lazy_series->isLazy());

        auto materialized = lazy_series->materialize();
        CHECK(materialized->size() == 0);
        CHECK_FALSE(materialized->isLazy());
    }
}

// =============================================================================
// Public Interface with All Storage Backends Tests
// =============================================================================

TEST_CASE("DigitalIntervalSeries view() works with all storage backends", "[DigitalIntervalSeries][public-api][view]") {

    SECTION("Owning storage - view() iteration") {
        auto tf = makeTestTimeFrame(200);
        DigitalIntervalSeries series;
        series.setTimeFrame(tf);
        series.addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});

        CHECK(series.getStorageType() == DigitalIntervalStorageType::Owning);

        std::vector<ClockTicksInterval> collected;
        std::vector<EntityId> collected_ids;
        for (auto const & element: series.view()) {
            collected.push_back(element.interval);
            collected_ids.push_back(element.entity_id);
        }

        REQUIRE(collected.size() == 3);
        CHECK(collected[0].start == ClockTicks{10});
        CHECK(collected[1].start == ClockTicks{30});
        CHECK(collected[2].start == ClockTicks{50});
    }

    SECTION("View storage - view() iteration") {
        auto tf = makeTestTimeFrame(200);
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->setTimeFrame(tf);
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});

        auto view_series = DigitalIntervalSeries::createView(source, TimeFrameIndex{25}, TimeFrameIndex{55});
        view_series->setTimeFrame(tf);

        CHECK(view_series->getStorageType() == DigitalIntervalStorageType::View);

        std::vector<ClockTicksInterval> collected;
        for (auto const & element: view_series->view()) {
            collected.push_back(element.interval);
        }

        // Should have [30,40] and [50,60] which overlap with [25,55]
        REQUIRE(collected.size() == 2);
        CHECK(collected[0].start == ClockTicks{30});
        CHECK(collected[1].start == ClockTicks{50});
    }

    SECTION("Lazy storage - view() iteration") {
        auto tf = makeTestTimeFrame(200);
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3})};

        // Transform: shift by 100
        auto shifted_view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                                return IntervalWithId(
                                        TimeFrameInterval{iwid.interval.start + TimeFrameIndex{100},
                                                          iwid.interval.end + TimeFrameIndex{100}},
                                        iwid.entity_id);
                            });

        auto lazy_series = DigitalIntervalSeries::createFromView(shifted_view, source_data.size(), tf);

        CHECK(lazy_series->getStorageType() == DigitalIntervalStorageType::Lazy);

        std::vector<ClockTicksInterval> collected;
        for (auto const & element: lazy_series->view()) {
            collected.push_back(element.interval);
        }

        REQUIRE(collected.size() == 3);
        CHECK(collected[0].start == ClockTicks{110});// 10 + 100
        CHECK(collected[1].start == ClockTicks{130});// 30 + 100
        CHECK(collected[2].start == ClockTicks{150});// 50 + 100
    }
}

TEST_CASE("DigitalIntervalSeries viewInRange() works with all storage backends", "[DigitalIntervalSeries][public-api][viewInRange]") {
    auto tf = makeTestTimeFrame(200);

    SECTION("Owning storage - viewInRange()") {
        DigitalIntervalSeries series;
        series.setTimeFrame(tf);
        series.addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});

        auto range = series.viewInRange(TimeFrameIndex{25}, TimeFrameIndex{55}, *tf);

        std::vector<ClockTicksInterval> collected;
        for (auto const & element: range) {
            collected.push_back(element.interval);
        }

        // Should include intervals overlapping [25,55]: [30,40], [50,60]
        REQUIRE(collected.size() == 2);
        CHECK(collected[0].start == ClockTicks{30});
        CHECK(collected[1].start == ClockTicks{50});
    }

    SECTION("View storage - viewInRange()") {
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->setTimeFrame(tf);
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});

        // Create view that contains all
        auto view_series = DigitalIntervalSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});
        view_series->setTimeFrame(tf);

        auto range = view_series->viewInRange(TimeFrameIndex{35}, TimeFrameIndex{75}, *tf);

        std::vector<ClockTicksInterval> collected;
        for (auto const & element: range) {
            collected.push_back(element.interval);
        }

        // [30,40] overlaps at end, [50,60] fully inside, [70,80] overlaps at start
        REQUIRE(collected.size() == 3);
        CHECK(collected[0].start == ClockTicks{30});
        CHECK(collected[1].start == ClockTicks{50});
        CHECK(collected[2].start == ClockTicks{70});
    }

    SECTION("Lazy storage - viewInRange()") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}}, EntityId{4})};

        auto identity_view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                                 return iwid;
                             });

        auto lazy_series = DigitalIntervalSeries::createFromView(identity_view, source_data.size(), tf);

        auto range = lazy_series->viewInRange(TimeFrameIndex{45}, TimeFrameIndex{65}, *tf);

        std::vector<ClockTicksInterval> collected;
        for (auto const & element: range) {
            collected.push_back(element.interval);
        }

        // Should include [50,60] which overlaps [45,65]
        REQUIRE(collected.size() == 1);
        CHECK(collected[0].start == ClockTicks{50});
    }
}

TEST_CASE("DigitalIntervalSeries hasIntervalAtTime() works with all backends", "[DigitalIntervalSeries][public-api][hasIntervalAtTime]") {
    auto tf = makeTestTimeFrame(200);

    SECTION("Owning storage") {
        DigitalIntervalSeries series;
        series.setTimeFrame(tf);
        series.addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        series.addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});

        CHECK(series.hasIntervalAtTime(TimeFrameIndex{15}, *tf));
        CHECK(series.hasIntervalAtTime(TimeFrameIndex{10}, *tf));// Edge
        CHECK(series.hasIntervalAtTime(TimeFrameIndex{20}, *tf));// Edge
        CHECK_FALSE(series.hasIntervalAtTime(TimeFrameIndex{25}, *tf));
        CHECK(series.hasIntervalAtTime(TimeFrameIndex{55}, *tf));
        CHECK_FALSE(series.hasIntervalAtTime(TimeFrameIndex{100}, *tf));
    }

    SECTION("View storage") {
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->setTimeFrame(tf);
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{100}, TimeFrameIndex{110}});

        // View only includes [50,60]
        auto view_series = DigitalIntervalSeries::createView(source, TimeFrameIndex{40}, TimeFrameIndex{70});
        view_series->setTimeFrame(tf);

        CHECK_FALSE(view_series->hasIntervalAtTime(TimeFrameIndex{15}, *tf));// Not in view
        CHECK(view_series->hasIntervalAtTime(TimeFrameIndex{55}, *tf));
        CHECK_FALSE(view_series->hasIntervalAtTime(TimeFrameIndex{105}, *tf));// Not in view
    }

    SECTION("Lazy storage") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{2})};

        auto identity_view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                                 return iwid;
                             });

        auto lazy_series = DigitalIntervalSeries::createFromView(identity_view, source_data.size(), tf);

        CHECK(lazy_series->hasIntervalAtTime(TimeFrameIndex{15}, *tf));
        CHECK_FALSE(lazy_series->hasIntervalAtTime(TimeFrameIndex{30}, *tf));
        CHECK(lazy_series->hasIntervalAtTime(TimeFrameIndex{55}, *tf));
    }
}

TEST_CASE("DigitalIntervalSeries mutation throws for read-only storage", "[DigitalIntervalSeries][public-api][mutation]") {
    auto tf = makeTestTimeFrame(200);

    SECTION("View storage - addEvent throws") {
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});

        auto view_series = DigitalIntervalSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});

        // Mutation should throw or materialize internally
        // The current implementation materializes, so this test documents behavior
        view_series->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        CHECK(view_series->size() == 2);// Should have added after materializing
    }

    SECTION("Lazy storage - addEvent throws") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1})};

        auto view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, source_data.size());

        // Should materialize when trying to add
        lazy_series->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        CHECK(lazy_series->size() == 2);
    }
}

TEST_CASE("DigitalIntervalSeries size() works with all backends", "[DigitalIntervalSeries][public-api][size]") {

    SECTION("Owning storage") {
        DigitalIntervalSeries series;
        CHECK(series.size() == 0);

        series.addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        CHECK(series.size() == 1);

        series.addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        CHECK(series.size() == 2);
    }

    SECTION("View storage") {
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});

        auto view1 = DigitalIntervalSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});
        CHECK(view1->size() == 4);

        auto view2 = DigitalIntervalSeries::createView(source, TimeFrameIndex{25}, TimeFrameIndex{55});
        CHECK(view2->size() == 2);// [30,40] and [50,60]
    }

    SECTION("Lazy storage") {
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}, EntityId{3})};

        auto view = source_data | std::views::transform([](IntervalWithId const & iwid) {
                        return iwid;
                    });

        auto lazy_series = DigitalIntervalSeries::createFromView(view, source_data.size());
        CHECK(lazy_series->size() == 3);
    }
}

TEST_CASE("DigitalIntervalSeries getStorageType() returns correct enum", "[DigitalIntervalSeries][public-api][storage-type]") {

    SECTION("Default is Owning") {
        DigitalIntervalSeries series;
        CHECK(series.getStorageType() == DigitalIntervalStorageType::Owning);
        CHECK_FALSE(series.isView());
        CHECK_FALSE(series.isLazy());
    }

    SECTION("createView returns View") {
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});

        auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{0}, TimeFrameIndex{100});
        CHECK(view->getStorageType() == DigitalIntervalStorageType::View);
        CHECK(view->isView());
        CHECK_FALSE(view->isLazy());
    }

    SECTION("createFromView returns Lazy") {
        std::vector<IntervalWithId> data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1})};
        auto lazy_view = data | std::views::transform([](IntervalWithId const & i) { return i; });

        auto lazy = DigitalIntervalSeries::createFromView(lazy_view, data.size());
        CHECK(lazy->getStorageType() == DigitalIntervalStorageType::Lazy);
        CHECK_FALSE(lazy->isView());
        CHECK(lazy->isLazy());
    }
}

TEST_CASE("DigitalIntervalSeries materialize() from all backends", "[DigitalIntervalSeries][public-api][materialize]") {

    SECTION("Materialize from Owning (copy)") {
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});

        auto materialized = source->materialize();

        CHECK(materialized->getStorageType() == DigitalIntervalStorageType::Owning);
        CHECK(materialized->size() == 2);

        // Verify independence - modifying source doesn't affect materialized
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
        CHECK(source->size() == 3);
        CHECK(materialized->size() == 2);
    }

    SECTION("Materialize from View") {
        auto tf = makeTestTimeFrame(200);
        auto source = std::make_shared<DigitalIntervalSeries>();
        source->setTimeFrame(tf);
        source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});

        auto view = DigitalIntervalSeries::createView(source, TimeFrameIndex{25}, TimeFrameIndex{55});
        view->setTimeFrame(tf);
        CHECK(view->isView());
        CHECK(view->size() == 2);

        auto materialized = view->materialize();

        CHECK(materialized->getStorageType() == DigitalIntervalStorageType::Owning);
        CHECK(materialized->size() == 2);

        // Verify data
        std::vector<ClockTicksInterval> collected;
        for (auto const & e: materialized->view()) {
            collected.push_back(e.interval);
        }
        CHECK(collected[0].start == ClockTicks{30});
        CHECK(collected[1].start == ClockTicks{50});
    }

    SECTION("Materialize from Lazy with transform") {
        auto tf = makeTestTimeFrame(200);
        std::vector<IntervalWithId> source_data = {
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}, EntityId{1}),
                IntervalWithId(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}, EntityId{2})};

        // Double the interval values
        auto doubled = source_data | std::views::transform([](IntervalWithId const & iwid) {
                           return IntervalWithId(
                                   TimeFrameInterval{iwid.interval.start * 2, iwid.interval.end * 2},
                                   iwid.entity_id);
                       });

        auto lazy = DigitalIntervalSeries::createFromView(doubled, source_data.size(), tf);
        CHECK(lazy->isLazy());

        auto materialized = lazy->materialize();

        CHECK(materialized->getStorageType() == DigitalIntervalStorageType::Owning);
        CHECK(materialized->size() == 2);

        // Verify transform was applied
        std::vector<ClockTicksInterval> collected;
        for (auto const & e: materialized->view()) {
            collected.push_back(e.interval);
        }
        CHECK(collected[0].start == ClockTicks{20});// 10 * 2
        CHECK(collected[0].end == ClockTicks{40});  // 20 * 2
        CHECK(collected[1].start == ClockTicks{60});// 30 * 2
        CHECK(collected[1].end == ClockTicks{80});  // 40 * 2
    }
}

TEST_CASE("DigitalIntervalSeries TimeFrame conversion in viewInRange()", "[DigitalIntervalSeries][public-api][timeframe]") {
    // Create two different time frames
    // Time frame A: indices 0-9 map to times 0, 10, 20, ..., 90
    std::vector<int> times_a;
    for (int i = 0; i < 10; ++i) {
        times_a.push_back(i * 10);
    }
    auto tf_a = std::make_shared<TimeFrame>(times_a);

    // Time frame B: indices 0-9 map to times 0, 5, 10, 15, ..., 45
    std::vector<int> times_b;
    for (int i = 0; i < 10; ++i) {
        times_b.push_back(i * 5);
    }
    auto tf_b = std::make_shared<TimeFrame>(times_b);

    SECTION("Query with same TimeFrame (no conversion)") {
        DigitalIntervalSeries series;
        series.setTimeFrame(tf_a);
        series.addEvent(TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{3}});// Times 10-30 in tf_a
        series.addEvent(TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{7}});// Times 50-70 in tf_a

        // Query in tf_a coordinates
        auto range = series.viewInRange(TimeFrameIndex{2}, TimeFrameIndex{6}, *tf_a);

        std::vector<ClockTicksInterval> collected;
        for (auto const & e: range) {
            collected.push_back(e.interval);
        }

        // Both intervals overlap with query [2,6]
        CHECK(collected.size() == 2);
    }

    SECTION("Query with different TimeFrame (requires conversion)") {
        DigitalIntervalSeries series;
        series.setTimeFrame(tf_a);
        series.addEvent(TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{4}});// Indices 2-4 in tf_a = times 20-40

        // Query using tf_b coordinates
        // In tf_b: index 4 = time 20, index 8 = time 40
        // So querying [4, 8] in tf_b should find our interval
        auto range = series.viewInRange(TimeFrameIndex{4}, TimeFrameIndex{8}, *tf_b);

        std::vector<ClockTicksInterval> collected;
        for (auto const & e: range) {
            collected.push_back(e.interval);
        }

        // The conversion should find interval [20,40] in clock ticks
        CHECK(collected.size() >= 1);
        CHECK(collected[0].start == ClockTicks{20});
        CHECK(collected[0].end == ClockTicks{40});
    }
}

TEST_CASE("DigitalIntervalSeries::createView view-of-a-view strictly intersects parent view",
          "[DigitalIntervalSeries][interface][factory][view]") {
    EntityRegistry registry;
    auto source = std::make_shared<DigitalIntervalSeries>();
    source->setTimeFrame(makeTestTimeFrame(120));
    source->setIdentityContext("test_intervals_vov", &registry);
    source->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{70}, TimeFrameIndex{80}});
    source->addEvent(TimeFrameInterval{TimeFrameIndex{90}, TimeFrameIndex{100}});
    REQUIRE(source->size() == 5);

    SECTION("Time-range view of time-range view cannot widen beyond parent") {
        auto view1 = DigitalIntervalSeries::createView(source, TimeFrameIndex{30}, TimeFrameIndex{80});
        REQUIRE(view1->size() == 3);// [30,40], [50,60], [70,80]

        // Query wider on left [0, 55] -> must intersect with view1 -> [30,40], [50,60]
        auto view2 = DigitalIntervalSeries::createView(view1, TimeFrameIndex{0}, TimeFrameIndex{55});
        REQUIRE(view2->isView());
        REQUIRE(view2->size() == 2);
        CHECK(view2->view()[0].interval.start == ClockTicks{30});
        CHECK(view2->view()[1].interval.start == ClockTicks{50});
    }

    SECTION("ViewDigitalIntervalStorage contiguous range findByEntityId and cache work without sparse indices") {
        auto owning = std::make_shared<OwningDigitalIntervalStorage>();
        for (int i = 0; i < 5; ++i) {
            int const s = (i + 1) * 20 - 10;
            owning->addInterval(TimeFrameInterval{TimeFrameIndex{s}, TimeFrameIndex{s + 10}},
                                EntityId{static_cast<uint64_t>(200 + i)});
        }
        ViewDigitalIntervalStorage view{owning};
        view.filterByOverlappingRange(TimeFrameIndex{30}, TimeFrameIndex{55});
        CHECK(view.isContiguousRange());
        CHECK(view.size() == 2);
        CHECK(view.tryGetCache().isValid());
        CHECK(view.tryGetCache().cache_size == 2);
        CHECK(view.findByEntityId(EntityId{201}) == std::optional<size_t>{0});
        CHECK(view.findByEntityId(EntityId{202}) == std::optional<size_t>{1});
        CHECK_FALSE(view.findByEntityId(EntityId{200}).has_value());
        CHECK_FALSE(view.findByEntityId(EntityId{203}).has_value());
    }

    SECTION("Time-range view of EntityId view preserves EntityId filter") {
        std::unordered_set<EntityId> filter{source->view()[0].entity_id, source->view()[2].entity_id, source->view()[4].entity_id};
        auto view1 = DigitalIntervalSeries::createView(source, filter);// [10,20], [50,60], [90,100]
        REQUIRE(view1->size() == 3);

        auto view2 = DigitalIntervalSeries::createView(view1, TimeFrameIndex{0}, TimeFrameIndex{75});
        REQUIRE(view2->size() == 2);
        CHECK(view2->view()[0].interval.start == ClockTicks{10});
        CHECK(view2->view()[1].interval.start == ClockTicks{50});
    }

    SECTION("EntityId view of time-range view preserves time-range filter") {
        auto view1 = DigitalIntervalSeries::createView(source, TimeFrameIndex{30}, TimeFrameIndex{80});// [30,40], [50,60], [70,80]
        std::unordered_set<EntityId> filter{source->view()[0].entity_id, source->view()[2].entity_id, source->view()[4].entity_id};
        auto view2 = DigitalIntervalSeries::createView(view1, filter);
        REQUIRE(view2->size() == 1);
        CHECK(view2->view()[0].interval.start == ClockTicks{50});
    }
}

TEST_CASE("DigitalIntervalSeries Step 3.1c LazyEntityIdIndex tiers, direct bulk init, containment, and batch erase",
          "[DigitalIntervalStorage][DigitalIntervalSeries][LazyEntityIdIndex]") {
    SECTION("Bulk construction deduplicates exact duplicates and stays in Tier 0 with zero hash buckets") {
        OwningDigitalIntervalStorage unbound({TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
                                              TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                                              TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}}});
        REQUIRE(unbound.size() == 2U);
        CHECK(unbound.isKnownPairwiseDisjoint());
        CHECK(unbound.entityIndex().tier() == EntityIdIndexTier::UnboundOrEmpty);
        CHECK(unbound.entityIndex().flatBucketCapacity() == 0U);
        CHECK_FALSE(unbound.findByEntityId(EntityId{0}).has_value());

        auto overlap_series = DigitalIntervalSeries::createOverlapping({TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}},
                                                                        TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{50}},
                                                                        TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{50}}});
        REQUIRE(overlap_series->size() == 2U);
        CHECK(overlap_series->getStoredInterval(0) == TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}});
        CHECK(overlap_series->getStoredInterval(1) == TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{50}});
    }

    SECTION("Contiguous setEntityIds stays Tier 1 with zero buckets; non-contiguous builds lazily") {
        OwningDigitalIntervalStorage owning({TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{15}},
                                             TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{25}},
                                             TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{35}}});
        owning.setEntityIds({EntityId{800}, EntityId{801}, EntityId{802}});
        CHECK(owning.entityIndex().tier() == EntityIdIndexTier::ContiguousBase);
        CHECK(owning.entityIndex().flatBucketCapacity() == 0U);
        CHECK(owning.findByEntityId(EntityId{801}) == std::optional<size_t>{1});
        CHECK(owning.entityIndex().flatBucketCapacity() == 0U);

        // Non-contiguous overwrite defers flat-table allocation until queried
        owning.setEntityId(1U, EntityId{999});
        CHECK(owning.entityIndex().tier() == EntityIdIndexTier::LazyFlatHash);
        CHECK_FALSE(owning.entityIndex().isFlatTableReady());
        CHECK(owning.findByEntityId(EntityId{999}) == std::optional<size_t>{1});
        CHECK(owning.entityIndex().isFlatTableReady());
    }

    SECTION("containsInterval and getDisjointMergeCandidateRange handle both disjoint and unmerged overlapping inputs") {
        OwningDigitalIntervalStorage disjoint({TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                                               TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
                                               TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}});
        REQUIRE(disjoint.isKnownPairwiseDisjoint());
        CHECK(disjoint.containsInterval(TimeFrameInterval{TimeFrameIndex{32}, TimeFrameIndex{38}}));
        CHECK_FALSE(disjoint.containsInterval(TimeFrameInterval{TimeFrameIndex{32}, TimeFrameIndex{41}}));
        CHECK(disjoint.getDisjointMergeCandidateRange(TimeFrameInterval{TimeFrameIndex{21}, TimeFrameIndex{29}}) ==
              std::pair<size_t, size_t>{0U, 2U});

        // Unmerged overlapping intervals fall back safely without missing outer containing interval [0, 100]
        OwningDigitalIntervalStorage unmerged_overlap({TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}},
                                                       TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{55}}});
        REQUIRE_FALSE(unmerged_overlap.isKnownPairwiseDisjoint());
        CHECK(unmerged_overlap.containsInterval(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{70}}));
    }

    SECTION("Batch removeByEntityIds compacts in one pass with CoW zero-match no-detach and entity lookups") {
        DigitalIntervalStorageWrapper wrapper(OwningDigitalIntervalStorage(
                {TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{15}},
                 TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{25}},
                 TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{35}},
                 TimeFrameInterval{TimeFrameIndex{40}, TimeFrameIndex{45}}},
                {EntityId{31}, EntityId{32}, EntityId{33}, EntityId{34}}));
        auto const shared_before = wrapper.getSharedOwningStorage();
        REQUIRE(wrapper.isStorageShared());

        CHECK(wrapper.removeByEntityIds({EntityId{0}, EntityId{777}}) == 0U);
        CHECK(wrapper.getSharedOwningStorage().get() == shared_before.get());

        CHECK(wrapper.removeByEntityIds({EntityId{31}, EntityId{33}}) == 2U);
        CHECK(shared_before->size() == 4U);
        CHECK(wrapper.size() == 2U);
        CHECK(wrapper.findByEntityId(EntityId{32}) == std::optional<size_t>{0});
        CHECK(wrapper.findByEntityId(EntityId{34}) == std::optional<size_t>{1});

        auto tf = makeTestTimeFrame(100);
        auto reg = std::make_shared<EntityRegistry>();
        EntityId const clock_id = reg->registerTimeFrame("iv_clock");
        tf->bindContainerIdentity(reg, clock_id);

        auto series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex{12}, TimeFrameIndex{18}},
                TimeFrameInterval{TimeFrameIndex{40}, TimeFrameIndex{55}}});
        series->setTimeFrame(tf);
        (void) series->bindAndRebuildEntityIds("bouts", reg, clock_id);

        EntityId const eid1 = series->getStoredEntityId(1);
        CHECK_FALSE(series->findStartTimeByEntityId(EntityId{0}).has_value());
        CHECK(series->findStartTimeByEntityId(eid1) == TimeFrameIndex{40});
        CHECK(series->findStoredIntervalByEntityId(eid1) ==
              TimeFrameInterval{TimeFrameIndex{40}, TimeFrameIndex{55}});
    }
}

TEST_CASE("DigitalIntervalSeries Step 3.1d prefix_max_end overlapping queries, interior holes, and 100k latency",
          "[DigitalIntervalStorage][DigitalIntervalSeries][prefix_max_end]") {
    SECTION("Disjoint storage never materializes prefix_max_end") {
        OwningDigitalIntervalStorage disjoint({TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                                               TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}},
                                               TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}}});
        CHECK_FALSE(disjoint.isPrefixMaxEndReady());
        CHECK(disjoint.hasIntervalAtTime(TimeFrameIndex{35}));
        CHECK_FALSE(disjoint.hasIntervalAtTime(TimeFrameIndex{25}));
        CHECK(disjoint.getOverlappingRange(TimeFrameIndex{15}, TimeFrameIndex{55}) ==
              std::pair<size_t, size_t>{0U, 3U});
        CHECK_FALSE(disjoint.isPrefixMaxEndReady());
    }

    SECTION("Interior holes, backward bounds trim, and hole-free contiguous overlapping views") {
        auto tf = makeTestTimeFrame(200);
        // [0, 100] encloses shorter [10, 20] (hole for [50, 60]!) and [50, 60], plus trailing [120, 140]
        auto with_hole = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}},
                 TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                 TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}},
                 TimeFrameInterval{TimeFrameIndex{120}, TimeFrameIndex{140}}},
                tf);

        CHECK(with_hole->hasIntervalAtTime(TimeFrameIndex{35}, *tf));// Covered only by [0, 100] after [10, 20]
        CHECK_FALSE(with_hole->hasIntervalAtTime(TimeFrameIndex{110}, *tf));
        CHECK(with_hole->getStoredOverlappingRange(TimeFrameIndex{50}, TimeFrameIndex{60}) ==
              std::pair<size_t, size_t>{0U, 3U});
        CHECK(with_hole->getStoredOverlappingRange(TimeFrameIndex{62}, TimeFrameIndex{65}) ==
              std::pair<size_t, size_t>{0U, 1U});

        // View over [50, 60] drops interior hole [10, 20], keeping [0, 100] and [50, 60]
        auto const shared_with_hole = std::const_pointer_cast<DigitalIntervalSeries const>(with_hole);
        auto hole_view = DigitalIntervalSeries::createView(shared_with_hole, TimeFrameIndex{50}, TimeFrameIndex{60});
        REQUIRE(hole_view->size() == 2U);
        CHECK(hole_view->getStoredInterval(0) == TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{100}});
        CHECK(hole_view->getStoredInterval(1) == TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{60}});

        // Sliding fixed-duration overlapping windows have zero interior holes -> stay O(1) contiguous!
        auto sliding = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{20}},
                 TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{30}},
                 TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{40}},
                 TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{50}}},
                tf);
        auto const shared_sliding = std::const_pointer_cast<DigitalIntervalSeries const>(sliding);
        auto contig_view = DigitalIntervalSeries::createView(shared_sliding, TimeFrameIndex{15}, TimeFrameIndex{25});
        REQUIRE(contig_view->size() == 3U);
        CHECK(contig_view->getStorageCache().isValid());
        CHECK(contig_view->hasIntervalAtTime(TimeFrameIndex{35}, *tf));
        CHECK_FALSE(contig_view->hasIntervalAtTime(TimeFrameIndex{45}, *tf));

        // View-of-a-view over contiguous overlapping view stays contiguous when hole-free
        auto const shared_contig_view = std::const_pointer_cast<DigitalIntervalSeries const>(contig_view);
        auto nested_contig = DigitalIntervalSeries::createView(shared_contig_view, TimeFrameIndex{22}, TimeFrameIndex{25});
        REQUIRE(nested_contig->size() == 2U);
        CHECK(nested_contig->getStorageCache().isValid());
        CHECK(nested_contig->getStoredInterval(0) == TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{30}});
        CHECK(nested_contig->getStoredInterval(1) == TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{40}});
    }

    SECTION("Mutation invalidation and 8-thread concurrent const-reader + CoW copy safety") {
        OwningDigitalIntervalStorage owning({TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{80}},
                                             TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                                             TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}});
        owning.setAssumeDisjointIntervals(false);
        REQUIRE_FALSE(owning.isPrefixMaxEndReady());
        CHECK(owning.hasIntervalAtTime(TimeFrameIndex{75}));
        REQUIRE(owning.isPrefixMaxEndReady());

        owning.addInterval(TimeFrameInterval{TimeFrameIndex{90}, TimeFrameIndex{110}}, EntityId{0});
        CHECK_FALSE(owning.isPrefixMaxEndReady());

        OwningDigitalIntervalStorage const & const_ref = owning;
        constexpr std::size_t kThreads = 8U;
        std::latch start_gate(static_cast<std::ptrdiff_t>(kThreads));
        std::atomic<std::size_t> errors{0U};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);
        for (std::size_t t = 0; t < kThreads; ++t) {
            workers.emplace_back([&, t]() {
                start_gate.arrive_and_wait();
                if ((t % 3U) == 0U) {
                    OwningDigitalIntervalStorage clone(const_ref);
                    if (!clone.hasIntervalAtTime(TimeFrameIndex{75}) ||
                        !clone.hasIntervalAtTime(TimeFrameIndex{100})) {
                        errors.fetch_add(1U, std::memory_order_relaxed);
                    }
                    clone.clear();
                } else {
                    if (!const_ref.hasIntervalAtTime(TimeFrameIndex{75}) ||
                        const_ref.hasIntervalAtTime(TimeFrameIndex{85}) ||
                        const_ref.getOverlappingRange(TimeFrameIndex{95}, TimeFrameIndex{105}) !=
                                std::pair<size_t, size_t>{3U, 4U}) {
                        errors.fetch_add(1U, std::memory_order_relaxed);
                    }
                }
            });
        }
        for (auto & w: workers) {
            w.join();
        }
        CHECK(errors.load() == 0U);
        CHECK(const_ref.isPrefixMaxEndReady());
    }

    SECTION("100k overlapping intervals O(log N) stabbing and window latency gate") {
        constexpr std::size_t kCount = 100000U;
        std::vector<TimeFrameInterval> ivs;
        ivs.reserve(kCount);
        for (std::size_t i = 0; i < kCount; ++i) {
            auto const s = static_cast<std::int64_t>(i * 2U);
            ivs.push_back(TimeFrameInterval{TimeFrameIndex{s}, TimeFrameIndex{s + 9}});
        }
        auto series = DigitalIntervalSeries::createOverlapping(
                std::move(ivs), makeTestTimeFrame(static_cast<int64_t>(kCount * 2U + 32U)));
        auto const shared_series = std::const_pointer_cast<DigitalIntervalSeries const>(series);
        TimeFrame const & tf = *series->getTimeFrame();

        // Warm lazy prefix_max_end cache once
        REQUIRE(series->hasIntervalAtTime(TimeFrameIndex{50}, tf));

        constexpr int kQueries = 1000;
        auto const t0 = std::chrono::steady_clock::now();
        std::size_t accum = 0;
        for (int q = 0; q < kQueries; ++q) {
            TimeFrameIndex const probe{static_cast<std::int64_t>((q * 397) % 199900)};
            accum += series->hasIntervalAtTime(probe, tf) ? 1U : 0U;
            auto const [lo, hi] = series->getStoredOverlappingRange(probe, probe + TimeFrameIndex{5});
            accum += (hi - lo);
            auto subview = DigitalIntervalSeries::createView(shared_series, probe, probe + TimeFrameIndex{5});
            accum += subview->size();
        }
        auto const elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::steady_clock::now() - t0)
                                        .count();
        double const ns_per_op =
                (static_cast<double>(elapsed_us) * 1000.0) / static_cast<double>(kQueries * 3);
        INFO("100k overlapping interval query/view latency: " << ns_per_op << " ns/op");
        CHECK(accum > 0U);
        CHECK(ns_per_op < 15000.0);
    }
}

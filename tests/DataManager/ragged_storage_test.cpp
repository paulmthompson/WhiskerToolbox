/**
 * @file ragged_storage_test.cpp
 * @brief Unit tests for RaggedStorage CRTP backends and Copy-on-Write RaggedStorageWrapper
 */

#include <catch2/catch_test_macros.hpp>

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/RaggedTimeSeries.hpp"
#include "RaggedTimeSeries/storage/LazyRaggedStorage.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <ranges>
#include <thread>
#include <unordered_set>
#include <vector>

TEST_CASE("OwningRaggedStorage basic operations", "[RaggedStorage]") {
    OwningRaggedStorage<Point2D<float>> storage;

    SECTION("Empty storage") {
        CHECK(storage.empty());
        CHECK(storage.empty());
        CHECK(storage.getTimeCount() == 0);
        CHECK(storage.getStorageType() == RaggedStorageType::Owning);
        CHECK_FALSE(storage.isView());
    }

    SECTION("Append single entry") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});

        CHECK(storage.size() == 1);
        CHECK_FALSE(storage.empty());
        CHECK(storage.getTimeCount() == 1);

        CHECK(storage.getTime(0) == TimeFrameIndex{10});
        CHECK(storage.getData(0).x == 1.0f);
        CHECK(storage.getData(0).y == 2.0f);
        CHECK(storage.getEntityId(0) == EntityId{100});
    }

    SECTION("Append multiple entries at same time") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{10}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
        storage.append(TimeFrameIndex{10}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

        CHECK(storage.size() == 3);
        CHECK(storage.getTimeCount() == 1);

        auto [start, end] = storage.getTimeRange(TimeFrameIndex{10});
        CHECK(start == 0);
        CHECK(end == 3);
    }

    SECTION("Append entries at different times") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
        storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

        CHECK(storage.size() == 3);
        CHECK(storage.getTimeCount() == 3);

        auto [start1, end1] = storage.getTimeRange(TimeFrameIndex{10});
        CHECK(start1 == 0);
        CHECK(end1 == 1);

        auto [start2, end2] = storage.getTimeRange(TimeFrameIndex{20});
        CHECK(start2 == 1);
        CHECK(end2 == 2);
    }

    SECTION("EntityId lookup") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
        storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

        auto idx = storage.findByEntityId(EntityId{101});
        REQUIRE(idx.has_value());
        if (idx.has_value()) {
            CHECK(*idx == 1);
            CHECK(storage.getData(*idx).x == 3.0f);
        }

        CHECK_FALSE(storage.findByEntityId(EntityId{999}).has_value());
    }

    SECTION("Remove by EntityId") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
        storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

        CHECK(storage.removeByEntityId(EntityId{101}));
        CHECK(storage.size() == 2);
        CHECK_FALSE(storage.findByEntityId(EntityId{101}).has_value());

        // Remaining entries should still be findable
        auto idx0 = storage.findByEntityId(EntityId{100});
        auto idx2 = storage.findByEntityId(EntityId{102});
        REQUIRE(idx0.has_value());
        REQUIRE(idx2.has_value());
        if (idx0.has_value() && idx2.has_value()) {
            CHECK(storage.getData(*idx0).x == 1.0f);
            CHECK(storage.getData(*idx2).x == 5.0f);
        }
    }

    SECTION("Remove last and sole entries without out-of-bounds range checks") {
        storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});

        // Removing the highest TimeFrameIndex entry or tail entry exercises stale range bounds
        CHECK(storage.removeByEntityId(EntityId{101}));
        CHECK(storage.size() == 2);
        CHECK(storage.removeAtTime(TimeFrameIndex{30}) == 1);
        CHECK(storage.size() == 1);
        CHECK(storage.removeByEntityId(EntityId{100}));
        CHECK(storage.empty());
        CHECK(storage.getTimeCount() == 0);
    }

    SECTION("Clear") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});

        storage.clear();
        CHECK(storage.empty());
        CHECK(storage.empty());
        CHECK(storage.getTimeCount() == 0);
    }
}

TEST_CASE("ViewRaggedStorage basic operations", "[RaggedStorage]") {
    auto source = std::make_shared<OwningRaggedStorage<Point2D<float>>>();

    // Populate source
    source->append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
    source->append(TimeFrameIndex{10}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
    source->append(TimeFrameIndex{20}, Point2D<float>{5.0f, 6.0f}, EntityId{102});
    source->append(TimeFrameIndex{30}, Point2D<float>{7.0f, 8.0f}, EntityId{103});
    source->append(TimeFrameIndex{30}, Point2D<float>{9.0f, 10.0f}, EntityId{104});

    ViewRaggedStorage<Point2D<float>> view(source);

    SECTION("Empty view") {
        CHECK(view.empty());
        CHECK(view.empty());
        CHECK(view.isView());
        CHECK(view.getStorageType() == RaggedStorageType::View);
    }

    SECTION("View all entries") {
        view.setAllIndices();

        CHECK(view.size() == 5);
        CHECK(view.getTimeCount() == 3);

        // Check data is accessible
        CHECK(view.getData(0).x == 1.0f);
        CHECK(view.getData(4).x == 9.0f);
        CHECK(view.getEntityId(2) == EntityId{102});
    }

    SECTION("Filter by EntityIds") {
        std::unordered_set<EntityId> const entity_set{EntityId{100}, EntityId{103}};
        view.filterByEntityIds(entity_set);

        CHECK(view.size() == 2);

        // Indices are sorted, so order depends on source order
        auto idx0 = view.findByEntityId(EntityId{100});
        auto idx3 = view.findByEntityId(EntityId{103});
        REQUIRE(idx0.has_value());
        REQUIRE(idx3.has_value());
        if (idx0.has_value() && idx3.has_value()) {
            CHECK(view.getData(*idx0).x == 1.0f);
            CHECK(view.getData(*idx3).x == 7.0f);
        }
    }

    SECTION("Filter by time range") {
        view.filterByTimeRange(TimeFrameIndex{10}, TimeFrameIndex{20});

        CHECK(view.size() == 3);// 2 at time 10, 1 at time 20
        CHECK(view.getTimeCount() == 2);

        // Should not include time 30 entries
        CHECK_FALSE(view.findByEntityId(EntityId{103}).has_value());
        CHECK_FALSE(view.findByEntityId(EntityId{104}).has_value());
    }

    SECTION("View references source data") {
        view.setAllIndices();

        // Data should reference same memory
        CHECK(&view.getData(0) == &source->getData(0));
    }
}

TEST_CASE("RaggedStorage with Mask2D", "[RaggedStorage]") {
    OwningRaggedStorage<Mask2D> storage;

    SECTION("Append and retrieve Mask2D") {
        Mask2D mask;
        mask.push_back({10, 20});
        mask.push_back({30, 40});

        storage.append(TimeFrameIndex{100}, std::move(mask), EntityId{1});

        CHECK(storage.size() == 1);
        CHECK(storage.getData(0).size() == 2);
        CHECK(storage.getData(0).points()[0].x == 10);
    }

    SECTION("View of Mask2D data") {
        for (int i = 0; i < 5; ++i) {
            Mask2D mask;
            mask.push_back({static_cast<uint32_t>(i), static_cast<uint32_t>(i * 2)});
            storage.append(TimeFrameIndex{static_cast<int64_t>(i * 10)}, std::move(mask), EntityId{static_cast<uint64_t>(i)});
        }

        auto source = std::make_shared<OwningRaggedStorage<Mask2D>>(std::move(storage));
        ViewRaggedStorage<Mask2D> view(source);

        std::unordered_set<EntityId> const ids{EntityId{1}, EntityId{3}};
        view.filterByEntityIds(ids);

        CHECK(view.size() == 2);

        // Verify data integrity
        auto idx1 = view.findByEntityId(EntityId{1});
        auto idx3 = view.findByEntityId(EntityId{3});
        REQUIRE(idx1.has_value());
        REQUIRE(idx3.has_value());
        if (idx1.has_value() && idx3.has_value()) {
            CHECK(view.getData(*idx1).points()[0].x == 1);
            CHECK(view.getData(*idx3).points()[0].x == 3);
        }
    }
}

// =============================================================================
// Cache Optimization Tests
// =============================================================================

TEST_CASE("RaggedStorageCache - Owning storage", "[RaggedStorage][cache]") {
    OwningRaggedStorage<Point2D<float>> storage;

    SECTION("Empty storage has valid but zero-size cache") {
        auto cache = storage.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 0);
    }

    SECTION("Populated storage provides valid cache with pointers") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
        storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

        auto cache = storage.tryGetCache();

        CHECK(cache.isValid());
        CHECK(cache.cache_size == 3);

        // Verify cache data matches storage data
        for (size_t i = 0; i < cache.cache_size; ++i) {
            CHECK(cache.getTime(i) == storage.getTime(i));
            CHECK(cache.getData(i).x == storage.getData(i).x);
            CHECK(cache.getData(i).y == storage.getData(i).y);
            CHECK(cache.getEntityId(i) == storage.getEntityId(i));
        }
    }

    SECTION("Cache pointers are contiguous with storage") {
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});

        auto cache = storage.tryGetCache();

        // Pointers should match internal vector data
        CHECK(cache.times_ptr == storage.times().data());
        CHECK(cache.data_ptr == storage.data().data());
        CHECK(cache.entity_ids_ptr == storage.entityIds().data());
    }
}

TEST_CASE("RaggedStorageCache - View storage", "[RaggedStorage][cache]") {
    auto source = std::make_shared<OwningRaggedStorage<Point2D<float>>>();
    source->append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
    source->append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
    source->append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

    ViewRaggedStorage<Point2D<float>> view(source);
    view.setAllIndices();

    SECTION("Contiguous view returns valid cache") {
        // View with setAllIndices() creates contiguous indices [0,1,2]
        // so it can provide a valid cache pointing to source data
        auto cache = view.tryGetCache();

        CHECK(cache.isValid());
        CHECK(cache.cache_size == 3);
        CHECK(cache.times_ptr != nullptr);
        CHECK(cache.data_ptr != nullptr);
        CHECK(cache.entity_ids_ptr != nullptr);

        // Verify cache data matches view data
        CHECK(cache.getTime(0) == view.getTime(0));
        CHECK(cache.getData(1).x == view.getData(1).x);
        CHECK(cache.getEntityId(2) == view.getEntityId(2));
    }

    SECTION("Non-contiguous filtered view returns invalid cache") {
        // Filtering to non-adjacent indices [0, 2] breaks contiguity
        std::unordered_set<EntityId> const ids{EntityId{100}, EntityId{102}};
        view.filterByEntityIds(ids);

        auto cache = view.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }

    SECTION("Contiguous subset view returns valid cache") {
        // A view containing only indices [0, 1] is still contiguous
        std::unordered_set<EntityId> const ids{EntityId{100}, EntityId{101}};
        view.filterByEntityIds(ids);

        auto cache = view.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 2);

        // Verify the cache points to the correct data
        CHECK(cache.getTime(0) == TimeFrameIndex{10});
        CHECK(cache.getTime(1) == TimeFrameIndex{20});
    }
}

// =============================================================================
// RaggedStorageWrapper Tests (Type Erasure)
// =============================================================================

TEST_CASE("RaggedStorageWrapper - Basic operations with owning storage", "[RaggedStorage][wrapper]") {
    OwningRaggedStorage<Point2D<float>> storage;
    storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
    storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
    storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

    RaggedStorageWrapper<Point2D<float>> const wrapper(std::move(storage));

    SECTION("Size and bounds") {
        CHECK(wrapper.size() == 3);
        CHECK_FALSE(wrapper.empty());
        CHECK(wrapper.getTimeCount() == 3);
    }

    SECTION("Element access") {
        CHECK(wrapper.getTime(0) == TimeFrameIndex{10});
        CHECK(wrapper.getData(0).x == 1.0f);
        CHECK(wrapper.getData(0).y == 2.0f);
        CHECK(wrapper.getEntityId(1) == EntityId{101});
    }

    SECTION("EntityId lookup") {
        auto idx = wrapper.findByEntityId(EntityId{101});
        REQUIRE(idx.has_value());
        if (idx.has_value()) {
            CHECK(*idx == 1);
        }

        CHECK_FALSE(wrapper.findByEntityId(EntityId{999}).has_value());
    }

    SECTION("Time range lookup") {
        auto [start, end] = wrapper.getTimeRange(TimeFrameIndex{10});
        CHECK(start == 0);
        CHECK(end == 1);
    }

    SECTION("Storage type identification") {
        CHECK(wrapper.getStorageType() == RaggedStorageType::Owning);
        CHECK_FALSE(wrapper.isView());
    }
}

TEST_CASE("RaggedStorageWrapper - Cache optimization", "[RaggedStorage][wrapper][cache]") {
    SECTION("Owning storage provides valid cache through wrapper") {
        OwningRaggedStorage<Point2D<float>> storage;
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});

        RaggedStorageWrapper<Point2D<float>> const wrapper(std::move(storage));

        auto cache = wrapper.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 2);

        // Verify cache data matches wrapper data
        CHECK(cache.getTime(0) == wrapper.getTime(0));
        CHECK(cache.getData(0).x == wrapper.getData(0).x);
        CHECK(cache.getEntityId(1) == wrapper.getEntityId(1));
    }

    SECTION("Contiguous view provides valid cache through wrapper") {
        auto source = std::make_shared<OwningRaggedStorage<Point2D<float>>>();
        source->append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        source->append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});

        ViewRaggedStorage<Point2D<float>> view(source);
        view.setAllIndices();// Creates contiguous indices [0, 1]

        RaggedStorageWrapper<Point2D<float>> const wrapper(std::move(view));

        auto cache = wrapper.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 2);
        CHECK(wrapper.getStorageType() == RaggedStorageType::View);
    }

    SECTION("Non-contiguous view provides invalid cache through wrapper") {
        auto source = std::make_shared<OwningRaggedStorage<Point2D<float>>>();
        source->append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});
        source->append(TimeFrameIndex{20}, Point2D<float>{3.0f, 4.0f}, EntityId{101});
        source->append(TimeFrameIndex{30}, Point2D<float>{5.0f, 6.0f}, EntityId{102});

        ViewRaggedStorage<Point2D<float>> view(source);
        view.setAllIndices();
        // Filter to non-contiguous indices [0, 2]
        std::unordered_set<EntityId> const ids{EntityId{100}, EntityId{102}};
        view.filterByEntityIds(ids);

        RaggedStorageWrapper<Point2D<float>> const wrapper(std::move(view));

        auto cache = wrapper.tryGetCache();
        CHECK_FALSE(cache.isValid());
        CHECK(wrapper.getStorageType() == RaggedStorageType::View);
    }
}

TEST_CASE("RaggedStorageWrapper - Default construction", "[RaggedStorage][wrapper]") {
    RaggedStorageWrapper<Point2D<float>> const wrapper;

    CHECK(wrapper.empty());
    CHECK(wrapper.empty());
    CHECK(wrapper.getStorageType() == RaggedStorageType::Owning);

    // Even empty owning storage should have valid cache
    auto cache = wrapper.tryGetCache();
    CHECK(cache.isValid());
    CHECK(cache.cache_size == 0);
}

TEST_CASE("RaggedStorageWrapper - Type access", "[RaggedStorage][wrapper]") {
    SECTION("tryGet returns correct type for owning storage") {
        OwningRaggedStorage<Point2D<float>> storage;
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});

        RaggedStorageWrapper<Point2D<float>> wrapper(std::move(storage));

        auto * owning = wrapper.tryGet<OwningRaggedStorage<Point2D<float>>>();
        REQUIRE(owning != nullptr);
        CHECK(owning->size() == 1);

        auto * view = wrapper.tryGet<ViewRaggedStorage<Point2D<float>>>();
        CHECK(view == nullptr);
    }

    SECTION("tryGet returns correct type for view storage") {
        auto source = std::make_shared<OwningRaggedStorage<Point2D<float>>>();
        source->append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});

        ViewRaggedStorage<Point2D<float>> view(source);
        view.setAllIndices();

        RaggedStorageWrapper<Point2D<float>> wrapper(std::move(view));

        auto * viewPtr = wrapper.tryGet<ViewRaggedStorage<Point2D<float>>>();
        REQUIRE(viewPtr != nullptr);
        CHECK(viewPtr->size() == 1);

        auto * owning = wrapper.tryGet<OwningRaggedStorage<Point2D<float>>>();
        CHECK(owning == nullptr);
    }
}

TEST_CASE("RaggedStorageWrapper - Move semantics", "[RaggedStorage][wrapper]") {
    OwningRaggedStorage<Point2D<float>> storage;
    storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 2.0f}, EntityId{100});

    RaggedStorageWrapper<Point2D<float>> wrapper1(std::move(storage));
    CHECK(wrapper1.size() == 1);

    // Move construction
    RaggedStorageWrapper<Point2D<float>> wrapper2(std::move(wrapper1));
    CHECK(wrapper2.size() == 1);
    CHECK(wrapper2.getData(0).x == 1.0f);

    // Move assignment
    RaggedStorageWrapper<Point2D<float>> wrapper3;
    wrapper3 = std::move(wrapper2);
    CHECK(wrapper3.size() == 1);
    CHECK(wrapper3.getEntityId(0) == EntityId{100});
}

// =============================================================================
// LazyRaggedStorage Tests
// =============================================================================

TEST_CASE("LazyRaggedStorage basic operations", "[RaggedStorage][lazy]") {
    // Create source data as a vector of tuples
    std::vector<std::tuple<TimeFrameIndex, EntityId, Point2D<float>>> source_data{
            {TimeFrameIndex{10}, EntityId{100}, Point2D<float>{1.0f, 2.0f}},
            {TimeFrameIndex{10}, EntityId{101}, Point2D<float>{3.0f, 4.0f}},
            {TimeFrameIndex{20}, EntityId{102}, Point2D<float>{5.0f, 6.0f}},
            {TimeFrameIndex{30}, EntityId{103}, Point2D<float>{7.0f, 8.0f}},
            {TimeFrameIndex{30}, EntityId{104}, Point2D<float>{9.0f, 10.0f}}};

    // Create a view that applies a transform
    auto transform_view = source_data | std::views::transform([](auto const & tuple) {
                              auto [time, eid, pt] = tuple;
                              return std::make_tuple(time, eid, Point2D<float>{pt.x * 2.0f, pt.y * 2.0f});
                          });

    using ViewType = decltype(transform_view);
    LazyRaggedStorage<Point2D<float>, ViewType> const lazy_storage(transform_view, source_data.size());

    SECTION("Size and storage type") {
        CHECK(lazy_storage.size() == 5);
        CHECK_FALSE(lazy_storage.empty());
        CHECK(lazy_storage.getStorageType() == RaggedStorageType::Lazy);
    }

    SECTION("Element access computes transform on-demand") {
        // Values should be doubled by the transform
        CHECK(lazy_storage.getTime(0) == TimeFrameIndex{10});
        CHECK(lazy_storage.getData(0).x == 2.0f);// 1.0 * 2
        CHECK(lazy_storage.getData(0).y == 4.0f);// 2.0 * 2
        CHECK(lazy_storage.getEntityId(0) == EntityId{100});

        CHECK(lazy_storage.getData(2).x == 10.0f);// 5.0 * 2
        CHECK(lazy_storage.getData(2).y == 12.0f);// 6.0 * 2
        CHECK(lazy_storage.getEntityId(2) == EntityId{102});
    }

    SECTION("EntityId lookup") {
        auto idx = lazy_storage.findByEntityId(EntityId{102});
        REQUIRE(idx.has_value());
        if (idx.has_value()) {
            CHECK(*idx == 2);
            CHECK(lazy_storage.getData(*idx).x == 10.0f);
        }

        CHECK_FALSE(lazy_storage.findByEntityId(EntityId{999}).has_value());
    }

    SECTION("Time range lookup") {
        CHECK(lazy_storage.getTimeCount() == 3);

        auto [start1, end1] = lazy_storage.getTimeRange(TimeFrameIndex{10});
        CHECK(start1 == 0);
        CHECK(end1 == 2);

        auto [start2, end2] = lazy_storage.getTimeRange(TimeFrameIndex{20});
        CHECK(start2 == 2);
        CHECK(end2 == 3);

        auto [start3, end3] = lazy_storage.getTimeRange(TimeFrameIndex{30});
        CHECK(start3 == 3);
        CHECK(end3 == 5);
    }

    SECTION("Cache is always invalid for lazy storage") {
        auto cache = lazy_storage.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }
}

TEST_CASE("LazyRaggedStorage through wrapper", "[RaggedStorage][lazy][wrapper]") {
    // Create source data
    std::vector<std::tuple<TimeFrameIndex, EntityId, Point2D<float>>> source_data{
            {TimeFrameIndex{10}, EntityId{100}, Point2D<float>{1.0f, 2.0f}},
            {TimeFrameIndex{20}, EntityId{101}, Point2D<float>{3.0f, 4.0f}},
            {TimeFrameIndex{30}, EntityId{102}, Point2D<float>{5.0f, 6.0f}}};

    // Create identity transform view (just to test the wrapper integration)
    auto identity_view = source_data | std::views::all;

    using ViewType = decltype(identity_view);
    LazyRaggedStorage<Point2D<float>, ViewType> lazy_storage(identity_view, source_data.size());

    RaggedStorageWrapper<Point2D<float>> wrapper(std::move(lazy_storage));

    SECTION("Wrapper reports correct storage type") {
        CHECK(wrapper.getStorageType() == RaggedStorageType::Lazy);
    }

    SECTION("Wrapper provides access through unified interface") {
        CHECK(wrapper.size() == 3);
        CHECK(wrapper.getTime(0) == TimeFrameIndex{10});
        CHECK(wrapper.getData(0).x == 1.0f);
        CHECK(wrapper.getEntityId(1) == EntityId{101});

        auto idx = wrapper.findByEntityId(EntityId{102});
        REQUIRE(idx.has_value());
        if (idx.has_value()) {
            CHECK(*idx == 2);
        }
    }

    SECTION("Cache through wrapper is invalid") {
        auto cache = wrapper.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }

    SECTION("Mutation operations throw for lazy storage") {
        CHECK_THROWS(wrapper.append(TimeFrameIndex{40}, Point2D<float>{0.0f, 0.0f}, EntityId{999}));
        CHECK_THROWS(wrapper.clear());
        CHECK_THROWS(wrapper.removeByEntityId(EntityId{100}));
        CHECK_THROWS(wrapper.removeAtTime(TimeFrameIndex{10}));
        CHECK_THROWS(wrapper.getMutableData(0));
    }
}

TEST_CASE("LazyRaggedStorage with complex transform", "[RaggedStorage][lazy]") {
    // Create mask data
    std::vector<std::tuple<TimeFrameIndex, EntityId, Mask2D>> source_masks;

    for (int i = 0; i < 3; ++i) {
        Mask2D mask;
        mask.push_back({static_cast<uint32_t>(i * 10), static_cast<uint32_t>(i * 20)});
        mask.push_back({static_cast<uint32_t>(i * 10 + 1), static_cast<uint32_t>(i * 20 + 1)});
        source_masks.emplace_back(TimeFrameIndex{static_cast<int64_t>(i * 100)}, EntityId{static_cast<uint64_t>(i)}, std::move(mask));
    }

    // Transform that doubles all mask coordinates
    auto transform_view = source_masks | std::views::transform([](auto const & tuple) {
                              auto [time, eid, mask] = tuple;
                              Mask2D new_mask;
                              for (auto const & pt: mask.points()) {
                                  new_mask.push_back({pt.x * 2, pt.y * 2});
                              }
                              return std::make_tuple(time, eid, new_mask);
                          });

    using ViewType = decltype(transform_view);
    LazyRaggedStorage<Mask2D, ViewType> const lazy_storage(transform_view, source_masks.size());

    SECTION("Complex data transform works correctly") {
        CHECK(lazy_storage.size() == 3);

        // First mask's first point: (0, 0) -> (0, 0)
        CHECK(lazy_storage.getData(0).points()[0].x == 0);
        CHECK(lazy_storage.getData(0).points()[0].y == 0);

        // Second mask's first point: (10, 20) -> (20, 40)
        CHECK(lazy_storage.getData(1).points()[0].x == 20);
        CHECK(lazy_storage.getData(1).points()[0].y == 40);

        // Third mask's second point: (21, 41) -> (42, 82)
        CHECK(lazy_storage.getData(2).points()[1].x == 42);
        CHECK(lazy_storage.getData(2).points()[1].y == 82);
    }
}
// =============================================================================
// RaggedTimeSeries createFromView and materialize Tests
// =============================================================================

TEST_CASE("RaggedTimeSeries::createFromView basic usage", "[RaggedTimeSeries][lazy]") {
    // Create source data as tuples (indices 1, 2, 3 match times = {0, 10, 20, 30})
    std::vector<std::tuple<TimeFrameIndex, EntityId, Point2D<float>>> source_data{
            {TimeFrameIndex{1}, EntityId{100}, Point2D<float>{1.0f, 2.0f}},
            {TimeFrameIndex{1}, EntityId{101}, Point2D<float>{3.0f, 4.0f}},
            {TimeFrameIndex{2}, EntityId{102}, Point2D<float>{5.0f, 6.0f}},
            {TimeFrameIndex{3}, EntityId{103}, Point2D<float>{7.0f, 8.0f}}};

    // Create a transform view that doubles coordinates
    auto transform_view = source_data | std::views::transform([](auto const & tuple) {
                              auto [time, eid, pt] = tuple;
                              return std::make_tuple(time, eid, Point2D<float>{pt.x * 2.0f, pt.y * 2.0f});
                          });

    std::vector<int> const times = {0, 10, 20, 30};
    auto time_frame = std::make_shared<TimeFrame>(times);

    SECTION("createFromView creates lazy series") {
        auto lazy_series = SpatialRaggedTimeSeries<Point2D<float>>::createFromView(
                transform_view, time_frame, ImageSize{.width = 100, .height = 100});

        REQUIRE(lazy_series != nullptr);
        CHECK(lazy_series->getTotalEntryCount() == 4);
        CHECK(lazy_series->getStorageType() == RaggedStorageType::Lazy);
        CHECK(lazy_series->isLazy());
        CHECK(lazy_series->getImageSize().width == 100);
        CHECK(lazy_series->getTimeFrame() == time_frame);
    }

    SECTION("Lazy series computes values on-demand") {
        auto lazy_series = RaggedTimeSeries<Point2D<float>>::createFromView(
                transform_view, time_frame);

        // Access should compute the transform
        auto data_at_10 = lazy_series->getAtTime(ClockTicks{10});
        std::vector<Point2D<float>> points;
        for (auto const & pt: data_at_10) {
            points.push_back(pt);
        }

        REQUIRE(points.size() == 2);
        CHECK(points[0].x == 2.0f);// 1.0 * 2
        CHECK(points[0].y == 4.0f);// 2.0 * 2
        CHECK(points[1].x == 6.0f);// 3.0 * 2
        CHECK(points[1].y == 8.0f);// 4.0 * 2
    }

    SECTION("EntityId lookup works on lazy series") {
        auto lazy_series = RaggedTimeSeries<Point2D<float>>::createFromView(
                transform_view, time_frame);

        auto data = lazy_series->getDataByEntityId(EntityId{102});
        REQUIRE(data.has_value());
        if (data.has_value()) {
            CHECK(data->get().x == 10.0f);// 5.0 * 2
            CHECK(data->get().y == 12.0f);// 6.0 * 2
        }

        // Non-existent EntityId
        CHECK_FALSE(lazy_series->getDataByEntityId(EntityId{999}).has_value());
    }
}

TEST_CASE("RaggedTimeSeries::materialize converts to owning", "[RaggedTimeSeries][lazy]") {
    // Create source data
    std::vector<std::tuple<TimeFrameIndex, EntityId, Point2D<float>>> source_data{
            {TimeFrameIndex{10}, EntityId{100}, Point2D<float>{1.0f, 2.0f}},
            {TimeFrameIndex{20}, EntityId{101}, Point2D<float>{3.0f, 4.0f}},
            {TimeFrameIndex{30}, EntityId{102}, Point2D<float>{5.0f, 6.0f}}};

    auto identity_view = source_data | std::views::all;

    std::vector<int> const times = {0, 10, 20, 30, 40};
    auto time_frame = std::make_shared<TimeFrame>(times);
    ImageSize const img_size{.width = 640, .height = 480};

    auto lazy_series = SpatialRaggedTimeSeries<Point2D<float>>::createFromView(
            identity_view, time_frame, img_size);

    SECTION("materialize creates owning storage") {
        auto materialized = lazy_series->materialize();

        REQUIRE(materialized != nullptr);
        CHECK(materialized->getStorageType() == RaggedStorageType::Owning);
        CHECK_FALSE(materialized->isLazy());
        CHECK(materialized->isStorageContiguous());
    }

    SECTION("materialized series has same data") {
        auto materialized = lazy_series->materialize();

        CHECK(materialized->getTotalEntryCount() == lazy_series->getTotalEntryCount());
        CHECK(materialized->getTimeCount() == lazy_series->getTimeCount());

        // Check each element matches
        for (size_t i = 0; i < 3; ++i) {
            auto lazy_data = lazy_series->getDataByEntityId(EntityId{100 + i});
            auto mat_data = materialized->getDataByEntityId(EntityId{100 + i});

            REQUIRE(lazy_data.has_value());
            REQUIRE(mat_data.has_value());
            if (lazy_data.has_value() && mat_data.has_value()) {
                CHECK(lazy_data->get().x == mat_data->get().x);
                CHECK(lazy_data->get().y == mat_data->get().y);
            }
        }
    }

    SECTION("metadata is preserved after materialization") {
        auto materialized = lazy_series->materialize();

        CHECK(materialized->getTimeFrame() == time_frame);
        CHECK(materialized->getImageSize().width == 640);
        CHECK(materialized->getImageSize().height == 480);
    }

    SECTION("EntityIds are preserved after materialization") {
        auto materialized = lazy_series->materialize();

        CHECK(materialized->getDataByEntityId(EntityId{100}).has_value());
        CHECK(materialized->getDataByEntityId(EntityId{101}).has_value());
        CHECK(materialized->getDataByEntityId(EntityId{102}).has_value());
        CHECK_FALSE(materialized->getDataByEntityId(EntityId{999}).has_value());
    }

    SECTION("materialized series supports mutation") {
        auto materialized = lazy_series->materialize();

        // Should not throw
        materialized->addAtTime(ClockTicks{40}, Point2D<float>{9.0f, 10.0f}, NotifyObservers::No);
        CHECK(materialized->getTotalEntryCount() == 4);

        CHECK(materialized->clearByEntityId(EntityId{100}, NotifyObservers::No));
        CHECK(materialized->getTotalEntryCount() == 3);
    }
}

TEST_CASE("RaggedTimeSeries transform round-trip", "[RaggedTimeSeries][lazy]") {
    // Create initial owning data
    SpatialRaggedTimeSeries<Point2D<float>> original;
    std::vector<int> const times = {0, 10, 20, 30, 40};
    auto time_frame = std::make_shared<TimeFrame>(times);
    original.setTimeFrame(time_frame);
    original.setImageSize(ImageSize{.width = 100, .height = 100});

    // Add some data
    original.addAtTime(ClockTicks{10}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    original.addAtTime(ClockTicks{10}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
    original.addAtTime(ClockTicks{20}, Point2D<float>{5.0f, 6.0f}, NotifyObservers::No);
    original.addAtTime(ClockTicks{30}, Point2D<float>{7.0f, 8.0f}, NotifyObservers::No);

    SECTION("Full round-trip: owning -> lazy transform -> materialize") {
        // Create a vector with transformed data to use as source
        std::vector<std::tuple<TimeFrameIndex, EntityId, Point2D<float>>> transformed_source;
        for (size_t i = 0; i < original.getTotalEntryCount(); ++i) {
            auto data = original.getDataByEntityId(
                    original.getEntityIdsAtTime(
                                    time_frame->getTimeAtIndex(original.getTimesWithData().front()))
                            .begin()[i]);
            (void) data;
        }

        // Instead, directly iterate using zero-copy elements()
        auto view_elements = original.elements();
        for (auto const elem: view_elements) {
            auto const & pt = elem.data();
            transformed_source.emplace_back(elem.time(), elem.id(), Point2D<float>{pt.x * 3.0f, pt.y * 3.0f});
        }

        // Create lazy view over the transformed source
        auto scale_view = transformed_source | std::views::all;

        auto lazy_scaled = SpatialRaggedTimeSeries<Point2D<float>>::createFromView(
                scale_view, time_frame, original.getImageSize());

        CHECK(lazy_scaled->isLazy());

        // Materialize
        auto final_result = lazy_scaled->materialize();

        CHECK_FALSE(final_result->isLazy());
        CHECK(final_result->getTotalEntryCount() == 4);

        // Verify transformation was applied correctly
        auto data_at_10 = final_result->getAtTime(ClockTicks{10});
        std::vector<Point2D<float>> points;
        for (auto const & pt: data_at_10) {
            points.push_back(pt);
        }

        REQUIRE(points.size() == 2);
        CHECK(points[0].x == 3.0f); // 1.0 * 3
        CHECK(points[0].y == 6.0f); // 2.0 * 3
        CHECK(points[1].x == 9.0f); // 3.0 * 3
        CHECK(points[1].y == 12.0f);// 4.0 * 3
    }

    SECTION("Cache optimization works after materialization") {
        // Create a vector with transformed data using zero-copy elements()
        std::vector<std::tuple<TimeFrameIndex, EntityId, Point2D<float>>> transformed_source;
        for (auto const elem: original.elements()) {
            auto const & pt = elem.data();
            transformed_source.emplace_back(elem.time(), elem.id(), Point2D<float>{pt.x * 2.0f, pt.y * 2.0f});
        }

        auto scale_view = transformed_source | std::views::all;

        auto lazy = RaggedTimeSeries<Point2D<float>>::createFromView(
                scale_view, time_frame);

        // Lazy storage has invalid cache
        auto lazy_cache = lazy->getStorageCache();
        CHECK_FALSE(lazy_cache.isValid());

        // Materialized storage has valid cache
        auto materialized = lazy->materialize();
        auto mat_cache = materialized->getStorageCache();
        CHECK(mat_cache.isValid());
        CHECK(mat_cache.cache_size == 4);
    }
}

// =============================================================================
// Step 3.2a: LazyEntityIdIndex Tiers, Out-of-Order Incremental Removals, & findTimeByEntityId
// =============================================================================

TEST_CASE("OwningRaggedStorage LazyEntityIdIndex Tier 0/1/2 transitions and incremental removals",
          "[RaggedStorage][EntityId][LazyEntityIdIndex]") {
    OwningRaggedStorage<Point2D<float>> storage;

    SECTION("Tier 0 unbound sentinel appends and clearEntityIdsInPlace build zero flat buckets") {
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::UnboundOrEmpty);
        for (std::int64_t t = 0; t < 32; ++t) {
            storage.append(TimeFrameIndex{t}, Point2D<float>{static_cast<float>(t), 1.0f}, EntityId{0});
        }
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::UnboundOrEmpty);
        CHECK_FALSE(storage.isEntityIndexFlatTableReady());
        CHECK_FALSE(storage.findByEntityId(EntityId{0}).has_value());
        CHECK_FALSE(storage.findByEntityId(EntityId{1}).has_value());

        storage.rebuildEntityIdsInPlace([](std::size_t idx, TimeFrameIndex, int) {
            return EntityId{500U + idx};
        });
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::ContiguousBase);
        CHECK(storage.contiguousBaseEntityId() == EntityId{500U});
        CHECK_FALSE(storage.isEntityIndexFlatTableReady());
        CHECK(storage.findByEntityId(EntityId{517U}) == 17U);

        storage.clearEntityIdsInPlace();
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::UnboundOrEmpty);
        CHECK_FALSE(storage.findByEntityId(EntityId{517U}).has_value());
    }

    SECTION("Tier 1 preserved across sequential appends, head/tail removeByEntityId, and head/tail removeAtTime") {
        // Frame 10: IDs 100, 101; Frame 20: IDs 102, 103; Frame 30: IDs 104, 105
        storage.append(TimeFrameIndex{10}, Point2D<float>{0.0f, 0.0f}, EntityId{100});
        storage.append(TimeFrameIndex{10}, Point2D<float>{1.0f, 0.0f}, EntityId{101});
        storage.append(TimeFrameIndex{20}, Point2D<float>{2.0f, 0.0f}, EntityId{102});
        storage.append(TimeFrameIndex{20}, Point2D<float>{3.0f, 0.0f}, EntityId{103});
        storage.append(TimeFrameIndex{30}, Point2D<float>{4.0f, 0.0f}, EntityId{104});
        storage.append(TimeFrameIndex{30}, Point2D<float>{5.0f, 0.0f}, EntityId{105});

        REQUIRE(storage.entityIndexTier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(storage.contiguousBaseEntityId() == EntityId{100});
        CHECK_FALSE(storage.isEntityIndexFlatTableReady());

        // Erase head element (ID 100 at index 0) -> shifts contiguous base to 101
        REQUIRE(storage.removeByEntityId(EntityId{100}));
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::ContiguousBase);
        CHECK(storage.contiguousBaseEntityId() == EntityId{101});
        CHECK(storage.getTimeRange(TimeFrameIndex{10}) == std::pair<std::size_t, std::size_t>{0U, 1U});
        CHECK(storage.getTimeRange(TimeFrameIndex{20}) == std::pair<std::size_t, std::size_t>{1U, 3U});
        CHECK(storage.getTimeRange(TimeFrameIndex{30}) == std::pair<std::size_t, std::size_t>{3U, 5U});

        // Erase remaining head frame (TimeFrameIndex{10}, ID 101) via removeAtTime -> shifts base to 102
        REQUIRE(storage.removeAtTime(TimeFrameIndex{10}) == 1U);
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::ContiguousBase);
        CHECK(storage.contiguousBaseEntityId() == EntityId{102});
        CHECK(storage.getTimeRange(TimeFrameIndex{10}) == std::pair<std::size_t, std::size_t>{0U, 0U});
        CHECK(storage.getTimeRange(TimeFrameIndex{20}) == std::pair<std::size_t, std::size_t>{0U, 2U});
        CHECK(storage.getTimeRange(TimeFrameIndex{30}) == std::pair<std::size_t, std::size_t>{2U, 4U});

        // Erase tail frame (TimeFrameIndex{30}, IDs 104, 105) via removeAtTime -> stays Tier 1 with base 102
        REQUIRE(storage.removeAtTime(TimeFrameIndex{30}) == 2U);
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::ContiguousBase);
        CHECK(storage.contiguousBaseEntityId() == EntityId{102});
        CHECK_FALSE(storage.isEntityIndexFlatTableReady());
        CHECK(storage.findByEntityId(EntityId{102}) == 0U);
        CHECK(storage.findByEntityId(EntityId{103}) == 1U);
        CHECK_FALSE(storage.findByEntityId(EntityId{104}).has_value());
    }

    SECTION("Out-of-order block offsets remain coherent across middle insert, removeByEntityId, removeAtTime, and removeByEntityIds") {
        // Append t=50 first (offset 0), then t=10 (offset 1), then t=30 (offset 2), then revisit t=50 (inserted at offset 1!)
        storage.append(TimeFrameIndex{50}, Point2D<float>{50.0f, 1.0f}, EntityId{10});
        storage.append(TimeFrameIndex{10}, Point2D<float>{10.0f, 1.0f}, EntityId{20});
        storage.append(TimeFrameIndex{30}, Point2D<float>{30.0f, 1.0f}, EntityId{30});
        storage.append(TimeFrameIndex{50}, Point2D<float>{50.0f, 2.0f}, EntityId{40});
        storage.append(TimeFrameIndex{10}, Point2D<float>{10.0f, 2.0f}, EntityId{50});

        // Layout in _times is now: [50 (id=10), 50 (id=40), 10 (id=20), 10 (id=50), 30 (id=30)]
        // Notice t=50 sits at [0, 2) BEFORE t=10 at [2, 4) and t=30 at [4, 5), even though 50 > 30 > 10!
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::LazyFlatHash);
        CHECK_FALSE(storage.isEntityIndexFlatTableReady());

        CHECK(storage.getTimeRange(TimeFrameIndex{50}) == std::pair<std::size_t, std::size_t>{0U, 2U});
        CHECK(storage.getTimeRange(TimeFrameIndex{10}) == std::pair<std::size_t, std::size_t>{2U, 4U});
        CHECK(storage.getTimeRange(TimeFrameIndex{30}) == std::pair<std::size_t, std::size_t>{4U, 5U});

        // Remove one element of t=50 (id=10 at offset 0): blocks at higher offsets (t=10 and t=30) must shift left by 1!
        REQUIRE(storage.removeByEntityId(EntityId{10}));
        CHECK_FALSE(storage.findByEntityId(EntityId{10}).has_value());
        CHECK(storage.getTimeRange(TimeFrameIndex{50}) == std::pair<std::size_t, std::size_t>{0U, 1U});
        CHECK(storage.getTimeRange(TimeFrameIndex{10}) == std::pair<std::size_t, std::size_t>{1U, 3U});
        CHECK(storage.getTimeRange(TimeFrameIndex{30}) == std::pair<std::size_t, std::size_t>{3U, 4U});
        CHECK(storage.findByEntityId(EntityId{40}) == 0U);
        CHECK(storage.findByEntityId(EntityId{20}) == 1U);
        CHECK(storage.findByEntityId(EntityId{50}) == 2U);
        CHECK(storage.findByEntityId(EntityId{30}) == 3U);

        // Remove entire frame t=50 (which sits at offset [0, 1)) via removeAtTime: t=10 and t=30 must shift left by 1!
        REQUIRE(storage.removeAtTime(TimeFrameIndex{50}) == 1U);
        CHECK(storage.getTimeCount() == 2U);
        CHECK_FALSE(storage.findByEntityId(EntityId{40}).has_value());
        CHECK(storage.getTimeRange(TimeFrameIndex{10}) == std::pair<std::size_t, std::size_t>{0U, 2U});
        CHECK(storage.getTimeRange(TimeFrameIndex{30}) == std::pair<std::size_t, std::size_t>{2U, 3U});
        CHECK(storage.findByEntityId(EntityId{20}) == 0U);
        CHECK(storage.findByEntityId(EntityId{50}) == 1U);
        CHECK(storage.findByEntityId(EntityId{30}) == 2U);

        // Bulk remove id=20 and id=30 via removeByEntityIds -> leaves sole survivor id=50 (promotes back to Tier 1!)
        std::unordered_set<EntityId> const to_remove{EntityId{20}, EntityId{30}};
        REQUIRE(storage.removeByEntityIds(to_remove) == 2U);
        CHECK(storage.size() == 1U);
        CHECK(storage.entityIndexTier() == EntityIdIndexTier::ContiguousBase);
        CHECK(storage.findByEntityId(EntityId{50}) == 0U);
        CHECK(storage.getTime(0U) == TimeFrameIndex{10});
    }
}

TEST_CASE("OwningRaggedStorage concurrent const findByEntityId in Tier 2 is thread-safe",
          "[RaggedStorage][EntityId][concurrency]") {
    constexpr std::size_t kCount = 1024U;
    constexpr std::size_t kThreads = 8U;

    OwningRaggedStorage<Point2D<float>> storage;
    for (std::size_t i = 0; i < kCount; ++i) {
        // Non-contiguous IDs force Tier 2 lazy flat-hash construction on first const lookup
        storage.append(
                TimeFrameIndex{static_cast<std::int64_t>(i / 2U)},
                Point2D<float>{static_cast<float>(i), 0.0f},
                EntityId{1000U + i * 5U});
    }
    REQUIRE(storage.entityIndexTier() == EntityIdIndexTier::LazyFlatHash);
    REQUIRE_FALSE(storage.isEntityIndexFlatTableReady());

    OwningRaggedStorage<Point2D<float>> const & const_storage = storage;
    std::latch gate(static_cast<std::ptrdiff_t>(kThreads));
    std::atomic<std::size_t> failures{0U};

    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (std::size_t t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            gate.arrive_and_wait();
            for (std::size_t i = t; i < kCount; i += 3U) {
                if (const_storage.findByEntityId(EntityId{1000U + i * 5U}) != i) {
                    failures.fetch_add(1U, std::memory_order_relaxed);
                }
            }
            if (const_storage.findByEntityId(EntityId{0}).has_value() ||
                const_storage.findByEntityId(EntityId{9999999U}).has_value()) {
                failures.fetch_add(1U, std::memory_order_relaxed);
            }
        });
    }
    for (auto & th: threads) {
        th.join();
    }

    CHECK(failures.load() == 0U);
    CHECK(const_storage.isEntityIndexFlatTableReady());
}

TEST_CASE("RaggedTimeSeries::findTimeByEntityId resolves live elements across PointData, LineData, and MaskData",
          "[RaggedTimeSeries][EntityId]") {
    EntityRegistry registry;

    PointData pts;
    pts.setIdentityContext("pts", &registry);
    EntityId const p0 = pts.addAtTime(ClockTicks{12}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    EntityId const p1 = pts.addAtTime(ClockTicks{45}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
    CHECK(pts.findTimeByEntityId(p0) == TimeFrameIndex{12});
    CHECK(pts.findTimeByEntityId(p1) == TimeFrameIndex{45});
    CHECK_FALSE(pts.findTimeByEntityId(EntityId{0}).has_value());
    REQUIRE(pts.clearByEntityId(p0, NotifyObservers::No));
    CHECK_FALSE(pts.findTimeByEntityId(p0).has_value());
    CHECK(pts.findTimeByEntityId(p1) == TimeFrameIndex{45});

    LineData lines;
    lines.setIdentityContext("lines", &registry);
    EntityId const l0 = lines.addAtTime(
            ClockTicks{77},
            Line2D{std::vector<float>{0.0f, 1.0f}, std::vector<float>{0.0f, 1.0f}},
            NotifyObservers::No);
    CHECK(lines.findTimeByEntityId(l0) == TimeFrameIndex{77});

    MaskData masks;
    masks.setIdentityContext("masks", &registry);
    Mask2D m;
    m.push_back({4U, 5U});
    EntityId const m0 = masks.addAtTime(ClockTicks{99}, std::move(m), NotifyObservers::No);
    CHECK(masks.findTimeByEntityId(m0) == TimeFrameIndex{99});
}

TEST_CASE("OwningRaggedStorage non-entity policy compiles out entity columns and supports float SoA",
          "[RaggedStorage][NoEntityIds]") {
    using FloatStorage = OwningRaggedStorage<float, false>;
    using EntityFloatStorage = OwningRaggedStorage<float, true>;

    static_assert(!FloatStorage::has_entity_ids);
    static_assert(EntityFloatStorage::has_entity_ids);
    static_assert(sizeof(FloatStorage) < sizeof(EntityFloatStorage),
                  "Non-entity OwningRaggedStorage must omit entity vector and index via EBO");
    static_assert(sizeof(RaggedStorageCache<float, false>) < sizeof(RaggedStorageCache<float, true>),
                  "Non-entity RaggedStorageCache must omit entity_ids_ptr");

    auto const has_find_by_entity = []<typename S>() consteval {
        return requires(S const & s) { s.findByEntityId(EntityId{1}); };
    };
    auto const has_get_entity_id = []<typename S>() consteval {
        return requires(S const & s) { s.getEntityId(0); };
    };
    auto const has_remove_by_entity = []<typename S>() consteval {
        return requires(S & s) { s.removeByEntityId(EntityId{1}); };
    };
    static_assert(!has_find_by_entity.template operator()<FloatStorage>());
    static_assert(!has_get_entity_id.template operator()<FloatStorage>());
    static_assert(!has_remove_by_entity.template operator()<FloatStorage>());
    static_assert(has_find_by_entity.template operator()<EntityFloatStorage>());
    static_assert(has_get_entity_id.template operator()<EntityFloatStorage>());
    static_assert(has_remove_by_entity.template operator()<EntityFloatStorage>());

    FloatStorage storage;
    CHECK(storage.empty());
    CHECK(storage.getTimeCount() == 0);
    CHECK(storage.areTimeBlocksChronological());
    CHECK_FALSE(storage.hasDataAtTime(TimeFrameIndex{10}));
    CHECK(storage.getSpanAtTime(TimeFrameIndex{10}).empty());

    SECTION("Monotonic append, appendBatch, setAtTime, getSpanAtTime, and tryGetCache") {
        storage.append(TimeFrameIndex{10}, 1.0f);
        storage.append(TimeFrameIndex{10}, 2.0f);
        std::vector<float> const batch20{3.0f, 4.0f, 5.0f};
        storage.appendBatch(TimeFrameIndex{20}, batch20);

        CHECK(storage.size() == 5);
        CHECK(storage.getTimeCount() == 2);
        CHECK(storage.areTimeBlocksChronological());
        CHECK(storage.hasDataAtTime(TimeFrameIndex{10}));
        CHECK(storage.hasDataAtTime(TimeFrameIndex{20}));
        CHECK_FALSE(storage.hasDataAtTime(TimeFrameIndex{15}));

        auto const span10 = storage.getSpanAtTime(TimeFrameIndex{10});
        REQUIRE(span10.size() == 2);
        CHECK(span10[0] == 1.0f);
        CHECK(span10[1] == 2.0f);

        auto const span20 = storage.getSpanAtTime(TimeFrameIndex{20});
        REQUIRE(span20.size() == 3);
        CHECK(span20[0] == 3.0f);
        CHECK(span20[2] == 5.0f);

        auto const cache = storage.tryGetCache();
        REQUIRE(cache.isValid());
        CHECK(cache.cache_size == 5);
        CHECK(cache.getTime(0) == TimeFrameIndex{10});
        CHECK(cache.getData(4) == 5.0f);

        std::vector<float> const replacement{9.0f};
        storage.setAtTime(TimeFrameIndex{10}, replacement);
        CHECK(storage.size() == 4);
        auto const updated10 = storage.getSpanAtTime(TimeFrameIndex{10});
        REQUIRE(updated10.size() == 1);
        CHECK(updated10[0] == 9.0f);
    }

    SECTION("Out-of-order append, revisit earlier time, removeAtTime, and clear") {
        storage.append(TimeFrameIndex{50}, 50.0f);
        storage.append(TimeFrameIndex{10}, 10.0f);
        std::vector<float> const more10{11.0f, 12.0f};
        storage.appendBatch(TimeFrameIndex{10}, more10);
        storage.append(TimeFrameIndex{30}, 30.0f);
        storage.append(TimeFrameIndex{50}, 51.0f);

        CHECK_FALSE(storage.areTimeBlocksChronological());
        CHECK(storage.size() == 6);
        CHECK(storage.getTimeCount() == 3);

        auto const span10 = storage.getSpanAtTime(TimeFrameIndex{10});
        REQUIRE(span10.size() == 3);
        CHECK(span10[0] == 10.0f);
        CHECK(span10[1] == 11.0f);
        CHECK(span10[2] == 12.0f);

        auto const span50 = storage.getSpanAtTime(TimeFrameIndex{50});
        REQUIRE(span50.size() == 2);
        CHECK(span50[0] == 50.0f);
        CHECK(span50[1] == 51.0f);

        CHECK(storage.removeAtTime(TimeFrameIndex{10}) == 3);
        CHECK(storage.removeAtTime(TimeFrameIndex{99}) == 0);
        CHECK(storage.size() == 3);
        CHECK(storage.getSpanAtTime(TimeFrameIndex{30}).size() == 1);
        CHECK(storage.getSpanAtTime(TimeFrameIndex{50}).size() == 2);

        storage.clear();
        CHECK(storage.empty());
        CHECK(storage.areTimeBlocksChronological());
    }
}

TEST_CASE("ViewRaggedStorage, LazyRaggedStorage, and RaggedStorageWrapper non-entity policy",
          "[RaggedStorage][NoEntityIds][CoW]") {
    using FloatOwning = OwningRaggedStorage<float, false>;
    using FloatView = ViewRaggedStorage<float, false>;
    using FloatWrapper = RaggedStorageWrapper<float, false>;

    static_assert(sizeof(FloatView) < sizeof(ViewRaggedStorage<float, true>),
                  "Non-entity ViewRaggedStorage must omit local entity accelerators via EBO");

    auto const has_filter_by_entity = []<typename V>() consteval {
        return requires(V & v, std::unordered_set<EntityId> const & ids) {
            v.filterByEntityIds(ids);
        };
    };
    auto const has_wrapper_find = []<typename W>() consteval {
        return requires(W const & w) { w.findByEntityId(EntityId{1}); };
    };
    static_assert(!has_filter_by_entity.template operator()<FloatView>());
    static_assert(has_filter_by_entity.template operator()<ViewRaggedStorage<float, true>>());
    static_assert(!has_wrapper_find.template operator()<FloatWrapper>());
    static_assert(has_wrapper_find.template operator()<RaggedStorageWrapper<float, true>>());

    SECTION("ViewRaggedStorage<float, false> contiguous time slice, sparse subset, and getSpanAtTime") {
        auto src = std::make_shared<FloatOwning>();
        src->appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f});
        src->appendBatch(TimeFrameIndex{20}, std::vector<float>{3.0f, 4.0f, 5.0f});
        src->append(TimeFrameIndex{30}, 6.0f);

        FloatView slice(src);
        slice.filterByTimeRange(TimeFrameIndex{20}, TimeFrameIndex{30});
        CHECK(slice.isContiguousRange());
        CHECK(slice.size() == 4);
        CHECK(slice.getTimeCount() == 2);
        CHECK(slice.getSpanAtTime(TimeFrameIndex{10}).empty());
        auto const span20 = slice.getSpanAtTime(TimeFrameIndex{20});
        REQUIRE(span20.size() == 3);
        CHECK(span20[0] == 3.0f);
        CHECK(span20[2] == 5.0f);

        auto const cache = slice.tryGetCache();
        REQUIRE(cache.isValid());
        CHECK(cache.cache_size == 4);
        CHECK(cache.getData(0) == 3.0f);
        CHECK(cache.getData(3) == 6.0f);

        FloatView sparse(src);
        sparse.setIndices({0, 2, 4});
        CHECK_FALSE(sparse.isContiguousRange());
        CHECK(sparse.size() == 3);
        CHECK(sparse.getSpanAtTime(TimeFrameIndex{10}).size() == 1);
        // Indices {2, 4} at time 20 are non-contiguous in source -> empty span
        CHECK(sparse.getSpanAtTime(TimeFrameIndex{20}).empty());
        CHECK_FALSE(sparse.tryGetCache().isValid());
    }

    SECTION("LazyRaggedStorage<float, ..., false> pair view and flat timeRanges()") {
        std::vector<std::pair<TimeFrameIndex, float>> raw{
                {TimeFrameIndex{10}, 1.5f},
                {TimeFrameIndex{10}, 2.5f},
                {TimeFrameIndex{30}, 3.5f}};
        auto doubled = raw | std::views::transform([](auto const & p) {
                           return std::make_pair(p.first, p.second * 2.0f);
                       });

        LazyRaggedStorage<float, decltype(doubled), false> lazy(doubled, raw.size());
        CHECK(lazy.isLazy());
        CHECK(lazy.size() == 3);
        CHECK(lazy.getTimeCount() == 2);
        CHECK(lazy.timeRanges().size() == 2);
        CHECK(lazy.getTimeRange(TimeFrameIndex{10}) == std::pair<size_t, size_t>{0, 2});
        CHECK(lazy.getData(0) == 3.0f);
        CHECK(lazy.getData(2) == 7.0f);
        CHECK(lazy.getSpanAtTime(TimeFrameIndex{10}).empty());
        CHECK_FALSE(lazy.tryGetCache().isValid());
    }

    SECTION("RaggedStorageWrapper<float, false> CoW detach and no-op clone avoidance") {
        FloatWrapper owner;
        owner.appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f});
        owner.append(TimeFrameIndex{20}, 3.0f);

        auto shared_src = owner.getSharedOwningStorage();
        REQUIRE(shared_src != nullptr);
        FloatView view_storage(shared_src);
        view_storage.setAllIndices();
        FloatWrapper view_wrapper(std::move(view_storage));
        CHECK(owner.isStorageShared());

        // No-op mutations must NOT detach shared owning storage
        owner.appendBatch(TimeFrameIndex{10}, {});
        owner.setAtTime(TimeFrameIndex{99}, {});
        CHECK(owner.removeAtTime(TimeFrameIndex{99}) == 0);
        CHECK(owner.isStorageShared());

        // Real mutation detaches owner without mutating the live view
        owner.append(TimeFrameIndex{30}, 4.0f);
        CHECK_FALSE(owner.isStorageShared());
        CHECK(owner.size() == 4);
        CHECK(view_wrapper.size() == 3);
        CHECK(view_wrapper.getSpanAtTime(TimeFrameIndex{10}).size() == 2);
        CHECK(view_wrapper.getSpanAtTime(TimeFrameIndex{30}).empty());

        // Re-share and verify O(1) CoW clear detaches cleanly
        FloatWrapper owner_copy = owner;
        CHECK(owner.isStorageShared());
        owner.clear();
        CHECK_FALSE(owner.isStorageShared());
        CHECK(owner.empty());
        CHECK(owner_copy.size() == 4);
    }
}

TEST_CASE("RaggedTimeSeries<float, false> full non-entity container contract",
          "[RaggedTimeSeries][NoEntityIds][CoW]") {
    using FloatSeries = RaggedTimeSeries<float, false>;

    static_assert(!FloatSeries::has_entity_ids);
    static_assert(sizeof(FloatSeries::RaggedElement) < sizeof(RaggedTimeSeries<float, true>::RaggedElement),
                  "Non-entity RaggedElement must omit EntityId");

    auto const has_rebuild_ids = []<typename S>() consteval {
        return requires(S & s) { s.rebuildAllEntityIds(); };
    };
    auto const has_get_by_entity = []<typename S>() consteval {
        return requires(S const & s) { s.getDataByEntityId(EntityId{1}); };
    };
    static_assert(!has_rebuild_ids.template operator()<FloatSeries>());
    static_assert(!has_get_by_entity.template operator()<FloatSeries>());
    static_assert(has_rebuild_ids.template operator()<RaggedTimeSeries<float, true>>());
    static_assert(has_get_by_entity.template operator()<RaggedTimeSeries<float, true>>());

    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40});

    SECTION("Mutations, spans, elementsView(), view(), and clear operations") {
        FloatSeries series;
        series.setTimeFrame(tf);
        CHECK(series.version() == 1U);

        series.addAtTime(ClockTicks{10}, 1.0f, NotifyObservers::No);
        series.addAtTime(ClockTicks{10}, std::vector<float>{2.0f, 3.0f}, NotifyObservers::No);
        series.addAtTime(ClockTicks{20}, 4.5f, NotifyObservers::No);
        CHECK(series.getTotalEntryCount() == 4);
        CHECK(series.getTimeCount() == 2);
        CHECK(series.getMaxEntriesAtAnyTime() == 3);
        CHECK(series.version() == 4U);

        auto const span10 = series.getSpanAtTime(ClockTicks{10});
        REQUIRE(span10.size() == 3);
        CHECK(span10[0] == 1.0f);
        CHECK(span10[2] == 3.0f);

        std::vector<float> vals;
        for (auto const elem: series.view()) {
            vals.push_back(elem.value());
        }
        CHECK(vals == std::vector<float>{1.0f, 2.0f, 3.0f, 4.5f});

        CHECK(series.clearAtTime(ClockTicks{10}, NotifyObservers::No));
        series.addAtTime(ClockTicks{10}, 9.0f, NotifyObservers::No);
        CHECK(series.getTotalEntryCount() == 2);
        CHECK(series.getSpanAtTime(ClockTicks{10}).size() == 1);
        CHECK(series.getSpanAtTime(ClockTicks{10})[0] == 9.0f);

        CHECK(series.clearAtTime(ClockTicks{10}, NotifyObservers::No));
        CHECK_FALSE(series.clearAtTime(ClockTicks{10}, NotifyObservers::No));
        CHECK(series.getTotalEntryCount() == 1);

        series.clearAll(NotifyObservers::No);
        CHECK(series.getTotalEntryCount() == 0);
    }

    SECTION("Zero-copy CoW createView, nested createView, createFullView, and withTimeFrame") {
        auto src = std::make_shared<FloatSeries>();
        src->setTimeFrame(tf);
        src->addAtTime(ClockTicks{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
        src->addAtTime(ClockTicks{20}, std::vector<float>{3.0f, 4.0f}, NotifyObservers::No);
        src->addAtTime(ClockTicks{30}, 5.0f, NotifyObservers::No);

        auto full = FloatSeries::createFullView(src);
        auto slice = FloatSeries::createView(src, ClockTicks{10}, ClockTicks{20});
        auto nested = FloatSeries::createView(slice, ClockTicks{20}, ClockTicks{20});
        auto alt_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400});
        auto rebound = FloatSeries::withTimeFrame(src, alt_tf);

        REQUIRE(full != nullptr);
        REQUIRE(slice != nullptr);
        REQUIRE(nested != nullptr);
        REQUIRE(rebound != nullptr);
        CHECK(src->isStorageShared());
        CHECK(full->getTotalEntryCount() == 5);
        CHECK(slice->getTotalEntryCount() == 4);
        CHECK(nested->getTotalEntryCount() == 2);
        CHECK(rebound->getTimeFrame() == alt_tf);

        // Mutating src detaches via CoW without altering any live view
        src->addAtTime(ClockTicks{40}, 99.0f, NotifyObservers::No);
        CHECK_FALSE(src->isStorageShared());
        CHECK(src->getTotalEntryCount() == 6);
        CHECK(full->getTotalEntryCount() == 5);
        CHECK(slice->getTotalEntryCount() == 4);
        CHECK(nested->getSpanAtTime(ClockTicks{20}).size() == 2);
        CHECK(rebound->getTotalEntryCount() == 5);
    }

    SECTION("Range constructor, createFromView, materialize, createView, and mergeOverwriteTo") {
        // Storage indices 1, 2, 3 match tf = {0, 10, 20, 30, 40} ticks 10, 20, 30
        std::vector<std::pair<TimeFrameIndex, float>> pairs{
                {TimeFrameIndex{1}, 1.0f},
                {TimeFrameIndex{1}, 2.0f},
                {TimeFrameIndex{2}, 3.0f},
                {TimeFrameIndex{3}, 4.0f}};
        auto constructed = std::make_shared<FloatSeries>(pairs);
        constructed->setTimeFrame(tf);
        CHECK(constructed->getTotalEntryCount() == 4);

        auto range_copy = FloatSeries::createView(
                                  constructed,
                                  ClockTicks{10},
                                  ClockTicks{20})
                                  ->materialize();
        CHECK(range_copy->getTotalEntryCount() == 3);

        auto scaled_view = pairs | std::views::transform([](auto const & p) {
                               return std::make_pair(p.first, p.second * 10.0f);
                           });
        auto lazy = FloatSeries::createFromView(scaled_view, tf);
        REQUIRE(lazy != nullptr);
        CHECK(lazy->isLazy());
        CHECK(lazy->getTotalEntryCount() == 4);
        auto materialized = lazy->materialize();
        REQUIRE(materialized != nullptr);
        CHECK_FALSE(materialized->isLazy());
        CHECK(materialized->getSpanAtTime(ClockTicks{10})[0] == 10.0f);
        CHECK(materialized->getSpanAtTime(ClockTicks{30})[0] == 40.0f);

        FloatSeries patch;
        patch.setTimeFrame(tf);
        patch.addAtTime(ClockTicks{10}, std::vector<float>{77.0f}, NotifyObservers::No);
        patch.addAtTime(ClockTicks{40}, 88.0f, NotifyObservers::No);

        auto const merged = patch.mergeOverwriteTo(*constructed, NotifyObservers::No);
        REQUIRE(merged.has_value());
        CHECK(merged.value_or(0U) == 2U);
        CHECK(constructed->getTotalEntryCount() == 4);
        REQUIRE(constructed->getSpanAtTime(ClockTicks{10}).size() == 1);
        CHECK(constructed->getSpanAtTime(ClockTicks{10})[0] == 77.0f);
        CHECK(constructed->getSpanAtTime(ClockTicks{20})[0] == 3.0f);
        CHECK(constructed->getSpanAtTime(ClockTicks{40})[0] == 88.0f);
    }
}

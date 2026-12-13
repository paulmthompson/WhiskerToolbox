/**
 * @file CowViewContracts.test.cpp
 * @brief Deterministic Layer 1 allocation contracts for Copy-on-Write (CoW) views.
 *
 * Guarantees that CoW safety adds zero allocation overhead to unshared mutations,
 * post-view-destruction mutations, and no-op calls; keeps clear() O(1) while views
 * exist; and detaches at most once during a burst of mutations.
 */

#include "common/AllocationCounter.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/storage/DigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/ViewDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <unordered_set>
#include <vector>

using wt_benchmark::kAllocationCountingSupported;
using wt_benchmark::measureAllocations;

namespace {

std::shared_ptr<DigitalEventSeries> makeLargeEventSeries(std::size_t count, EntityRegistry & registry) {
    auto series = std::make_shared<DigitalEventSeries>();
    series->setIdentityContext("cow_contract_events", &registry);
    for (std::size_t i = 0; i < count; ++i) {
        series->addEvent(TimeFrameIndex{static_cast<std::int64_t>((i + 1) * 10)});
    }
    return series;
}

std::shared_ptr<DigitalIntervalSeries> makeLargeIntervalSeries(std::size_t count, EntityRegistry & registry) {
    std::vector<TimeFrameInterval> intervals;
    intervals.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto const start = static_cast<std::int64_t>((i + 1) * 20);
        intervals.push_back(TimeFrameInterval{TimeFrameIndex{start}, TimeFrameIndex{start + 10}});
    }
    auto series = std::make_shared<DigitalIntervalSeries>(std::move(intervals));
    series->setIdentityContext("cow_contract_intervals", &registry);
    series->rebuildAllEntityIds();
    return series;
}

}// namespace

TEST_CASE("CoW Phase 1 Contract: DigitalEventSeries clear() while view alive is O(1) without cloning",
          "[contracts][cow][phase1][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEvents = 50'000;// > 1 MB including entity map
    EntityRegistry registry;
    auto source = makeLargeEventSeries(kEvents, registry);
    auto view = DigitalEventSeries::createView(
            source, TimeFrameIndex{100'000}, TimeFrameIndex{400'000});
    REQUIRE(view->size() == 30'001);

    auto const stats = measureAllocations([&] {
        source->clear();
        return source->size();
    });

    REQUIRE(source->size() == 0);
    REQUIRE(view->size() == 30'001);
    INFO("clear() allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                           << " (> 1 MB if clear cloned before clearing)");
    CHECK(stats.bytes_allocated <= 4096);
}

TEST_CASE("CoW Phase 1 Contract: DigitalEventSeries no-op mutations while view alive perform zero CoW clones",
          "[contracts][cow][phase1][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEvents = 50'000;
    EntityRegistry registry;
    auto source = makeLargeEventSeries(kEvents, registry);
    auto target = std::make_shared<DigitalEventSeries>();
    auto view = DigitalEventSeries::createView(
            source, TimeFrameIndex{100'000}, TimeFrameIndex{400'000});
    REQUIRE(view->size() == 30'001);

    std::unordered_set<EntityId> const missing_ids{EntityId{999'999'999}};
    auto const stats = measureAllocations([&] {
        source->addEvent(TimeFrameIndex{10});// Duplicate
        bool const removed = source->removeEvent(TimeFrameIndex{9'999'999});
        auto const deleted = source->deleteByEntityIds(missing_ids, NotifyObservers::No);
        auto const moved = source->moveByEntityIds(*target, missing_ids, NotifyObservers::No);
        return static_cast<std::size_t>(removed) + deleted + moved;
    });

    INFO("no-op allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.bytes_allocated <= 1024);
}

TEST_CASE("CoW Phase 1 Contract: DigitalEventSeries burst of 50 deletes detaches only once",
          "[contracts][cow][phase1][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEvents = 20'000;
    EntityRegistry registry;
    auto source = makeLargeEventSeries(kEvents, registry);
    auto view = DigitalEventSeries::createView(
            source, TimeFrameIndex{50'000}, TimeFrameIndex{150'000});
    REQUIRE(view->size() == 10'001);

    // Measure 1st delete (triggers the single CoW detach) vs next 49 deletes (must be 0 bytes!)
    auto const first_delete = measureAllocations([&] {
        return source->removeEvent(TimeFrameIndex{10});
    });

    auto const next_49_deletes = measureAllocations([&] {
        std::size_t removed = 0;
        for (int i = 2; i <= 50; ++i) {
            if (source->removeEvent(TimeFrameIndex{i * 10})) {
                ++removed;
            }
        }
        return removed;
    });

    REQUIRE(source->size() == kEvents - 50);
    REQUIRE(view->size() == 10'001);
    INFO("first_delete bytes=" << first_delete.bytes_allocated
                               << ", next_49_deletes allocs=" << next_49_deletes.alloc_count
                               << ", bytes=" << next_49_deletes.bytes_allocated);
    // First delete clones once; the next 49 deletes run strictly in place with 0 heap allocations!
    CHECK(first_delete.bytes_allocated > 0);
    CHECK(next_49_deletes.alloc_count == 0);
    CHECK(next_49_deletes.bytes_allocated == 0);
}

TEST_CASE("CoW Phase 1 Contract: DigitalEventSeries mutation after view destruction performs zero CoW clones",
          "[contracts][cow][phase1][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEvents = 20'000;
    EntityRegistry registry;
    auto source = makeLargeEventSeries(kEvents, registry);

    {
        auto view = DigitalEventSeries::createView(
                source, TimeFrameIndex{50'000}, TimeFrameIndex{150'000});
        REQUIRE(view->size() == 10'001);
    }

    // View has been destroyed -> use_count() == 1 -> removeEvent allocates 0 bytes!
    auto const stats = measureAllocations([&] {
        return source->removeEvent(TimeFrameIndex{10});
    });

    REQUIRE(source->size() == kEvents - 1);
    INFO("post-view remove allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count == 0);
    CHECK(stats.bytes_allocated == 0);
}

// =============================================================================
// Phase 2: DigitalIntervalSeries CoW Contracts
// =============================================================================

TEST_CASE("CoW Phase 2 Contract: DigitalIntervalStorageWrapper clear() while view alive is O(1) without cloning",
          "[contracts][cow][phase2][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kIntervals = 50'000;
    OwningDigitalIntervalStorage owning;
    owning.reserve(kIntervals);
    for (std::size_t i = 0; i < kIntervals; ++i) {
        auto const start = static_cast<std::int64_t>((i + 1) * 20);
        owning.addInterval(TimeFrameInterval{TimeFrameIndex{start}, TimeFrameIndex{start + 10}},
                           EntityId{i + 1});
    }
    DigitalIntervalStorageWrapper wrapper{std::move(owning)};
    auto shared = wrapper.getSharedOwningStorage();
    ViewDigitalIntervalStorage view{shared};
    view.setAllIndices();
    REQUIRE(view.size() == kIntervals);

    auto const stats = measureAllocations([&] {
        wrapper.clear();
        return wrapper.size();
    });

    REQUIRE(wrapper.size() == 0);
    REQUIRE(view.size() == kIntervals);
    REQUIRE(wrapper.tryGetOwning() != nullptr);
    CHECK(wrapper.tryGetOwning()->assumeDisjointIntervals());
    INFO("clear() allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                           << " (> 2 MB if clear cloned before clearing)");
    CHECK(stats.bytes_allocated <= 4096);
}

TEST_CASE("CoW Phase 2 Contract: DigitalIntervalSeries no-op mutations while view alive perform zero CoW clones",
          "[contracts][cow][phase2][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kIntervals = 20'000;
    EntityRegistry registry;
    auto source = makeLargeIntervalSeries(kIntervals, registry);
    auto view = DigitalIntervalSeries::createView(
            source, TimeFrameIndex{100'000}, TimeFrameIndex{300'000});
    REQUIRE(view->size() > 5'000);

    std::vector<TimeFrameInterval> const missing_list{
            TimeFrameInterval{TimeFrameIndex{9'999'990}, TimeFrameIndex{9'999'995}}};
    auto const stats = measureAllocations([&] {
        source->addEvent(TimeFrameInterval{TimeFrameIndex{22}, TimeFrameIndex{28}});// Fully contained in [20, 30]
        bool const removed = source->removeInterval(
                TimeFrameInterval{TimeFrameIndex{9'999'990}, TimeFrameIndex{9'999'995}});
        auto const removed_batch = source->removeIntervals(missing_list);
        source->setEventAtTime(TimeFrameIndex{15}, false);// Already outside any interval
        source->setEventAtTime(TimeFrameIndex{25}, true); // Already inside [20, 30]
        return static_cast<std::size_t>(removed) + removed_batch;
    });

    REQUIRE(source->size() == kIntervals);
    INFO("no-op allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.bytes_allocated <= 1024);
}

TEST_CASE("CoW Phase 2 Contract: DigitalIntervalSeries burst of 50 removes detaches only once",
          "[contracts][cow][phase2][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kIntervals = 20'000;
    EntityRegistry registry;
    auto source = makeLargeIntervalSeries(kIntervals, registry);
    auto view = DigitalIntervalSeries::createView(
            source, TimeFrameIndex{100'000}, TimeFrameIndex{300'000});
    std::size_t const expected_view_size = view->size();
    REQUIRE(expected_view_size > 5'000);

    auto const first_remove = measureAllocations([&] {
        return source->removeInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}});
    });

    auto const next_49_removes = measureAllocations([&] {
        std::size_t removed = 0;
        for (int i = 2; i <= 50; ++i) {
            auto const start = static_cast<std::int64_t>(i * 20);
            if (source->removeInterval(TimeFrameInterval{TimeFrameIndex{start}, TimeFrameIndex{start + 10}})) {
                ++removed;
            }
        }
        return removed;
    });

    REQUIRE(source->size() == kIntervals - 50);
    REQUIRE(view->size() == expected_view_size);
    INFO("first_remove bytes=" << first_remove.bytes_allocated
                               << ", next_49_removes allocs=" << next_49_removes.alloc_count
                               << ", bytes=" << next_49_removes.bytes_allocated);
    CHECK(first_remove.bytes_allocated > 0);
    CHECK(next_49_removes.alloc_count == 0);
    CHECK(next_49_removes.bytes_allocated == 0);
}

TEST_CASE("CoW Phase 2 Contract: DigitalIntervalSeries mutation after view destruction performs zero CoW clones",
          "[contracts][cow][phase2][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kIntervals = 20'000;
    EntityRegistry registry;
    auto source = makeLargeIntervalSeries(kIntervals, registry);

    {
        auto view = DigitalIntervalSeries::createView(
                source, TimeFrameIndex{100'000}, TimeFrameIndex{300'000});
        REQUIRE(view->size() > 5'000);
    }

    auto const stats = measureAllocations([&] {
        return source->removeInterval(TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{30}});
    });

    REQUIRE(source->size() == kIntervals - 1);
    INFO("post-view remove allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count == 0);
    CHECK(stats.bytes_allocated == 0);
}

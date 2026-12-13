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

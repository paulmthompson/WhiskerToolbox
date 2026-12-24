/**
 * @file CowViewContracts.test.cpp
 * @brief Deterministic Layer 1 allocation contracts for Copy-on-Write (CoW) views.
 *
 * Guarantees that CoW safety adds zero allocation overhead to unshared mutations,
 * post-view-destruction mutations, and no-op calls; keeps clear() O(1) while views
 * exist; and detaches at most once during a burst of mutations.
 */

#include "common/AllocationCounter.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/storage/MmapAnalogConfig.hpp"
#include "AnalogTimeSeries/storage/TensorColumnAnalogStorage.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/storage/DigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "DigitalTimeSeries/storage/ViewDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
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
        for (std::int64_t i = 2; i <= 50; ++i) {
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

    REQUIRE(wrapper.empty());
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
        bool const removed = static_cast<bool>(source->removeInterval(
                TimeFrameInterval{TimeFrameIndex{9'999'990}, TimeFrameIndex{9'999'995}}));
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
        for (std::int64_t i = 2; i <= 50; ++i) {
            auto const start = i * 20;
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

// =============================================================================
// Phase 3a: MemoryMappedAnalogDataStorage Zero-Copy View Contract
// =============================================================================

TEST_CASE("CoW Phase 3a Contract: Contiguous Float32 MemoryMapped AnalogTimeSeries::createView is O(1) zero-copy",
          "[contracts][cow][phase3a][AnalogTimeSeries][mmap]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    std::filesystem::path const temp_file =
            std::filesystem::temp_directory_path() / "test_cow_contract_mmap_float32.bin";
    constexpr std::size_t kSamples = 50'000;// 200 KB of float32 samples
    std::vector<float> raw(kSamples);
    std::vector<TimeFrameIndex> times;
    times.reserve(kSamples);
    for (std::size_t i = 0; i < kSamples; ++i) {
        raw[i] = static_cast<float>(i);
        times.emplace_back(static_cast<std::int64_t>(i));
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

    auto mmap_series = AnalogTimeSeries::createMemoryMapped(config, times);
    REQUIRE(mmap_series->getAnalogTimeSeries().size() == kSamples);

    std::shared_ptr<AnalogTimeSeries> view1;
    std::shared_ptr<AnalogTimeSeries> view2;
    auto const stats = measureAllocations([&] {
        view1 = AnalogTimeSeries::createView(mmap_series, TimeFrameIndex{10'000}, TimeFrameIndex{40'000});
        view2 = AnalogTimeSeries::createView(view1, TimeFrameIndex{15'000}, TimeFrameIndex{35'000});
        return view2->getNumSamples();
    });

    REQUIRE(view1->getNumSamples() == 30'001);
    REQUIRE(view2->getNumSamples() == 20'001);
    CHECK(view2->getAnalogTimeSeries().data() == mmap_series->getAnalogTimeSeries().data() + 15'000);
    INFO("mmap view + nested view allocs=" << stats.alloc_count
                                           << ", bytes=" << stats.bytes_allocated
                                           << " (> 200 KB if samples were copied)");
    CHECK(stats.bytes_allocated <= 4096);

    view2.reset();
    view1.reset();
    mmap_series.reset();
    std::error_code ec;
    std::filesystem::remove(temp_file, ec);
}

// =============================================================================
// Phase 3b: TensorData & TensorColumnAnalogStorage CoW Contracts
// =============================================================================

TEST_CASE("CoW Phase 3b Contract: TensorData setRow burst of 50 edits while column view alive detaches only once",
          "[contracts][cow][phase3b][TensorData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kRows = 20'000;
    constexpr std::size_t kCols = 8;// 640 KB matrix
    std::vector<float> const flat(kRows * kCols, 1.0f);
    auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);
    auto ch1 = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
    REQUIRE(tensor->isStorageShared());

    std::vector<float> const replacement(kCols, 42.0f);
    auto const first_set = measureAllocations([&] {
        tensor->setRow(0, replacement);
        return tensor->version();
    });

    auto const next_49_sets = measureAllocations([&] {
        for (std::size_t r = 1; r < 50; ++r) {
            tensor->setRow(r, replacement);
        }
        return tensor->version();
    });

    CHECK(ch1->getAnalogTimeSeries()[0] == Catch::Approx(1.0f));
    INFO("first_set bytes=" << first_set.bytes_allocated
                            << ", next_49_sets allocs=" << next_49_sets.alloc_count
                            << ", bytes=" << next_49_sets.bytes_allocated);
    CHECK(first_set.bytes_allocated > 0);
    CHECK(next_49_sets.alloc_count == 0);
    CHECK(next_49_sets.bytes_allocated == 0);
}

TEST_CASE("CoW Phase 3b Contract: TensorData setRow after column view destruction performs zero CoW clones",
          "[contracts][cow][phase3b][TensorData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kRows = 20'000;
    constexpr std::size_t kCols = 8;
    std::vector<float> const flat(kRows * kCols, 1.0f);
    auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat, kRows, kCols));
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);

    {
        auto ch1 = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 1)), time_storage);
        REQUIRE(tensor->isStorageShared());
    }
    REQUIRE_FALSE(tensor->isStorageShared());

    std::vector<float> const replacement(kCols, 99.0f);
    auto const stats = measureAllocations([&] {
        tensor->setRow(0, replacement);
        return tensor->version();
    });

    INFO("post-view setRow allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count == 0);
    CHECK(stats.bytes_allocated == 0);
}

// =============================================================================
// Phase 5: createFullView() O(1) Snapshot Contracts
// =============================================================================

TEST_CASE("CoW Phase 5 Contract: DigitalEventSeries and DigitalIntervalSeries createFullView() is O(1) zero-copy",
          "[contracts][cow][phase5]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    EntityRegistry registry;
    auto events = makeLargeEventSeries(50'000, registry);
    auto intervals = makeLargeIntervalSeries(20'000, registry);

    std::shared_ptr<DigitalEventSeries const> event_snap;
    auto const event_stats = measureAllocations([&] {
        event_snap = DigitalEventSeries::createFullView(events);
        return event_snap->size();
    });
    REQUIRE(event_snap->size() == 50'000);
    INFO("event createFullView(owning) allocs=" << event_stats.alloc_count
                                                << ", bytes=" << event_stats.bytes_allocated);
    CHECK(event_stats.bytes_allocated <= 4096);

    // Passing an existing view must be 0 allocs / 0 bytes and return the exact same pointer
    std::shared_ptr<DigitalEventSeries const> event_snap_2;
    auto const event_view_stats = measureAllocations([&] {
        event_snap_2 = DigitalEventSeries::createFullView(event_snap);
        return event_snap_2->size();
    });
    CHECK(event_snap_2.get() == event_snap.get());
    CHECK(event_view_stats.alloc_count == 0);
    CHECK(event_view_stats.bytes_allocated == 0);

    std::shared_ptr<DigitalIntervalSeries const> iv_snap;
    auto const iv_stats = measureAllocations([&] {
        iv_snap = DigitalIntervalSeries::createFullView(intervals);
        return iv_snap->size();
    });
    REQUIRE(iv_snap->size() == 20'000);
    INFO("interval createFullView(owning) allocs=" << iv_stats.alloc_count
                                                   << ", bytes=" << iv_stats.bytes_allocated);
    CHECK(iv_stats.bytes_allocated <= 4096);

    std::shared_ptr<DigitalIntervalSeries const> iv_snap_2;
    auto const iv_view_stats = measureAllocations([&] {
        iv_snap_2 = DigitalIntervalSeries::createFullView(iv_snap);
        return iv_snap_2->size();
    });
    CHECK(iv_snap_2.get() == iv_snap.get());
    CHECK(iv_view_stats.alloc_count == 0);
    CHECK(iv_view_stats.bytes_allocated == 0);
}

// =============================================================================
// Phase 6: RaggedTimeSeries / RaggedStorageWrapper CoW Contracts
// =============================================================================

TEST_CASE("CoW Phase 6 Contract: RaggedTimeSeries clearAll() while view alive is O(1) without cloning payloads",
          "[contracts][cow][phase6][RaggedTimeSeries]") {
    using wt_benchmark::CountedValue;

    constexpr std::size_t kElements = 20'000;
    OwningRaggedStorage<CountedValue> owning;
    owning.reserve(kElements);
    for (std::size_t i = 0; i < kElements; ++i) {
        owning.append(
                TimeFrameIndex{static_cast<std::int64_t>(i * 10)},
                CountedValue{static_cast<std::int64_t>(i)},
                EntityId{i + 1});
    }
    RaggedStorageWrapper<CountedValue> wrapper{std::move(owning)};
    ViewRaggedStorage<CountedValue> view{wrapper.getSharedOwningStorage()};
    view.filterByTimeRange(TimeFrameIndex{20'000}, TimeFrameIndex{150'000});
    REQUIRE(view.size() == 13'001);
    REQUIRE(wrapper.isStorageShared());

    CountedValue::resetCounts();
    auto const stats = measureAllocations([&] {
        wrapper.clear();
        return wrapper.size();
    });

    CHECK(wrapper.empty());
    CHECK_FALSE(wrapper.isStorageShared());
    CHECK(view.size() == 13'001);
    // Deterministic even under ASan: zero payload copies during shared clear()
    CHECK(CountedValue::copies == 0);
    if constexpr (kAllocationCountingSupported) {
        CHECK(stats.bytes_allocated <= 4096);
    }
}

TEST_CASE("CoW Phase 6 Contract: LineData no-op mutations, single-detach bursts, and post-view mutations",
          "[contracts][cow][phase6][LineData]") {
    using wt_benchmark::CountedValue;

    constexpr std::size_t kLines = 5'000;
    EntityRegistry registry;
    auto source = std::make_shared<LineData>();
    source->setImageSize(ImageSize{.width = 640, .height = 480});
    source->setIdentityContext("cow_contract_lines", &registry);
    std::vector<EntityId> ids;
    ids.reserve(kLines);
    for (std::size_t i = 0; i < kLines; ++i) {
        std::vector<Point2D<float>> pts(16, Point2D<float>{1.0f, 2.0f});
        ids.push_back(source->addAtTime(
                TimeFrameIndex{static_cast<std::int64_t>((i + 1) * 10)},
                Line2D{std::move(pts)},
                NotifyObservers::No));
    }

    SECTION("No-op mutations while view alive perform zero CoW clones") {
        auto view = LineData::createView(source, TimeFrameIndex{1'000}, TimeFrameIndex{40'000});
        REQUIRE(source->isStorageShared());
        Line2D const * const shared_ptr = source->getStorageCache().data_ptr;

        auto target = std::make_shared<LineData>();
        std::unordered_set<EntityId> const missing_ids{EntityId{999'999'999}};
        TimeFrame const tf(std::vector<int>{0, 10, 20});

        auto const stats = measureAllocations([&] {
            bool const c1 = source->clearByEntityId(EntityId{999'999'999}, NotifyObservers::No);
            auto const c2 = source->clearByEntityIds(missing_ids, NotifyObservers::No);
            bool const c3 = source->clearAtTime(
                    TimeIndexAndFrame{TimeFrameIndex{9'999'999}, &tf}, NotifyObservers::No);
            auto const m1 = source->getMutableData(EntityId{999'999'999}, NotifyObservers::No);
            auto const mv = source->moveByEntityIds(*target, missing_ids, NotifyObservers::No);
            source->changeImageSize(ImageSize{.width = 640, .height = 480});
            return static_cast<std::size_t>(c1) + c2 + static_cast<std::size_t>(c3) +
                   static_cast<std::size_t>(m1.has_value()) + mv;
        });

        CHECK(source->isStorageShared());
        CHECK(source->getStorageCache().data_ptr == shared_ptr);
        if constexpr (kAllocationCountingSupported) {
            CHECK(stats.bytes_allocated <= 1024);
        }
    }

    SECTION("Burst of 50 deletes detaches only once on the first delete") {
        OwningRaggedStorage<CountedValue> owning;
        owning.reserve(kLines);
        for (std::size_t i = 0; i < kLines; ++i) {
            owning.append(
                    TimeFrameIndex{static_cast<std::int64_t>((i + 1) * 10)},
                    CountedValue{static_cast<std::int64_t>(i)},
                    EntityId{i + 1});
        }
        RaggedStorageWrapper<CountedValue> wrapper{std::move(owning)};
        ViewRaggedStorage<CountedValue> view{wrapper.getSharedOwningStorage()};
        view.setAllIndices();

        CountedValue::resetCounts();
        REQUIRE(wrapper.removeByEntityId(EntityId{1}));
        CHECK(CountedValue::copies == kLines);
        CHECK_FALSE(wrapper.isStorageShared());

        CountedValue::resetCounts();
        auto const next_49 = measureAllocations([&] {
            std::size_t removed = 0;
            for (std::uint64_t id = 2; id <= 50; ++id) {
                if (wrapper.removeByEntityId(EntityId{id})) {
                    ++removed;
                }
            }
            return removed;
        });
        CHECK(CountedValue::copies == 0);
        CHECK(view.size() == kLines);
        CHECK(wrapper.size() == kLines - 50);
        if constexpr (kAllocationCountingSupported) {
            CHECK(next_49.alloc_count == 0);
            CHECK(next_49.bytes_allocated == 0);
        }
    }

    SECTION("Mutation after view destruction performs zero CoW clones") {
        Line2D const * const original_ptr = source->getStorageCache().data_ptr;
        {
            auto view = LineData::createView(source, TimeFrameIndex{1'000}, TimeFrameIndex{20'000});
            REQUIRE(source->isStorageShared());
        }
        REQUIRE_FALSE(source->isStorageShared());

        auto const stats = measureAllocations([&] {
            return source->clearByEntityId(ids.back(), NotifyObservers::No);
        });
        CHECK(source->getTotalEntryCount() == kLines - 1);
        CHECK(source->getStorageCache().data_ptr == original_ptr);
        if constexpr (kAllocationCountingSupported) {
            CHECK(stats.alloc_count == 0);
            CHECK(stats.bytes_allocated == 0);
        }
    }
}

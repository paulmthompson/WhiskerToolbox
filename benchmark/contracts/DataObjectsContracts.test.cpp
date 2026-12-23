/**
 * @file DataObjectsContracts.test.cpp
 * @brief Strictly deterministic allocation and element-transfer complexity contracts for core DataObjects.
 *
 * These Catch2 tests contain ZERO wall-clock timing assertions so they never
 * flake on shared CI runners or heterogeneous developer hardware. They lock
 * down:
 *  - Geometric vector growth (O(log N) allocations, O(N) total bytes)
 *  - Linear element transfers (O(N) moves/copies on append & bulk removal)
 *  - Zero-copy move construction of AnalogTimeSeries (Rule-of-Zero guard)
 */

#include "PerfContracts.gen.hpp"
#include "common/AllocationCounter.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "AnalogTimeSeries/storage/TensorColumnAnalogStorage.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

using wt_benchmark::CountedValue;
using wt_benchmark::kAllocationCountingSupported;
using wt_benchmark::measureAllocations;

namespace pc = wt_benchmark::perf_contracts;

namespace {

// For a 10x input step:
//   O(N)     -> ~10x
//   O(N lgN) -> ~12-14x
//   O(N^2)   -> ~100x
// All numeric ceilings below are sourced directly from Doxygen @perf_alloc tags
// via PerfContracts.gen.hpp (generated at build time by benchmark/perf_contracts.py).
constexpr std::size_t kSmallN = 500;
constexpr std::size_t kLargeN = 5000;

}// namespace

// =============================================================================
// 1. OwningRaggedStorage<float, false>
// =============================================================================

// @covers RaggedAnalogTimeSeries::monotonic_append
TEST_CASE("OwningRaggedStorage<float, false>::append monotonic times allocates O(N) bytes",
          "[contracts][RaggedAnalogStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_append = [](std::size_t n) {
        OwningRaggedStorage<float, false> storage;
        for (std::size_t i = 0; i < n; ++i) {
            storage.append(TimeFrameIndex{static_cast<std::int64_t>(i)}, static_cast<float>(i));
        }
        return storage;
    };

    auto const small = measureAllocations([&] { return run_append(kSmallN); });
    auto const large = measureAllocations([&] { return run_append(kLargeN); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    double const allocs_ratio =
            static_cast<double>(large.alloc_count) / static_cast<double>(small.alloc_count);

    INFO("N=" << kSmallN << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio << ", allocs_ratio=" << allocs_ratio);

    CHECK(bytes_ratio <= pc::RaggedAnalogTimeSeries_monotonic_append::max_bytes_ratio);
    CHECK(allocs_ratio <= pc::RaggedAnalogTimeSeries_monotonic_append::max_allocs_ratio);
}

// @covers RaggedAnalogTimeSeries::monotonic_append
TEST_CASE("OwningRaggedStorage<float, false>::append same-time entries uses O(log N) allocations",
          "[contracts][RaggedAnalogStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_same_time = [](std::size_t n) {
        OwningRaggedStorage<float, false> storage;
        TimeFrameIndex const t{0};
        for (std::size_t i = 0; i < n; ++i) {
            storage.append(t, static_cast<float>(i));
        }
        return storage;
    };

    auto const small = measureAllocations([&] { return run_same_time(kSmallN); });
    auto const large = measureAllocations([&] { return run_same_time(kLargeN); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);

    INFO("N=" << kSmallN << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    // 2 vectors * ~14 geometric doublings + 1 flat time-range entry << max_same_time_allocs at N=5000.
    CHECK(large.alloc_count <= pc::RaggedAnalogTimeSeries_monotonic_append::max_same_time_allocs);
    CHECK(bytes_ratio <= pc::RaggedAnalogTimeSeries_monotonic_append::max_bytes_ratio);
}

// =============================================================================
// 2. OwningRaggedStorage<CountedValue>
// =============================================================================

// @covers RaggedTimeSeries::monotonic_append
TEST_CASE("OwningRaggedStorage::append monotonic times scales O(N) in transfers and bytes",
          "[contracts][RaggedStorage]") {
    auto run_append = [](std::size_t n) {
        OwningRaggedStorage<CountedValue> storage;
        for (std::size_t i = 0; i < n; ++i) {
            storage.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    CountedValue{static_cast<std::int64_t>(i)},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        return storage;
    };

    CountedValue::resetCounts();
    {
        auto s = run_append(kSmallN);
        (void) s;
    }
    auto const transfers_small = CountedValue::totalTransfers();

    CountedValue::resetCounts();
    {
        auto s = run_append(kLargeN);
        (void) s;
    }
    auto const transfers_large = CountedValue::totalTransfers();

    double const transfer_ratio =
            static_cast<double>(transfers_large) / static_cast<double>(transfers_small);
    INFO("transfers_small=" << transfers_small << ", transfers_large=" << transfers_large
                            << ", ratio=" << transfer_ratio);
    CHECK(transfer_ratio <= pc::RaggedTimeSeries_monotonic_append::max_transfer_ratio);

    if constexpr (kAllocationCountingSupported) {
        auto const small = measureAllocations([&] { return run_append(kSmallN); });
        auto const large = measureAllocations([&] { return run_append(kLargeN); });

        double const bytes_ratio =
                static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
        INFO("bytes_small=" << small.bytes_allocated << ", bytes_large=" << large.bytes_allocated
                            << ", ratio=" << bytes_ratio);
        CHECK(bytes_ratio <= pc::RaggedTimeSeries_monotonic_append::max_bytes_ratio);
    }
}

// @covers RaggedTimeSeries::bulk_remove
TEST_CASE("OwningRaggedStorage::removeByEntityIds bulk removal scales O(N) in transfers",
          "[contracts][RaggedStorage]") {
    auto run_bulk_remove = [](std::size_t n) {
        OwningRaggedStorage<CountedValue> storage;
        std::unordered_set<EntityId> to_remove;
        to_remove.reserve(n / 2);
        for (std::size_t i = 0; i < n; ++i) {
            EntityId const eid{static_cast<std::uint64_t>(i + 1)};
            storage.append(TimeFrameIndex{static_cast<std::int64_t>(i)}, CountedValue{static_cast<std::int64_t>(i)}, eid);
            if ((i % 2) == 0) {
                to_remove.insert(eid);
            }
        }

        CountedValue::resetCounts();
        auto const removed = storage.removeByEntityIds(to_remove);
        REQUIRE(removed == to_remove.size());
        return CountedValue::totalTransfers();
    };

    auto const transfers_small = run_bulk_remove(kSmallN);
    auto const transfers_large = run_bulk_remove(kLargeN);
    double const ratio = static_cast<double>(transfers_large) / static_cast<double>(transfers_small);

    INFO("transfers_small=" << transfers_small << ", transfers_large=" << transfers_large
                            << ", ratio=" << ratio);
    CHECK(ratio <= pc::RaggedTimeSeries_bulk_remove::max_transfer_ratio);
}

// =============================================================================
// 3. OwningDigitalEventStorage & OwningDigitalIntervalStorage
// =============================================================================

// @covers DigitalEventSeries::monotonic_append
TEST_CASE("OwningDigitalEventStorage::addEvent monotonic times allocates O(N) bytes",
          "[contracts][DigitalEventStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_add = [](std::size_t n) {
        OwningDigitalEventStorage storage;
        for (std::size_t i = 0; i < n; ++i) {
            storage.addEvent(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        return storage;
    };

    auto const small = measureAllocations([&] { return run_add(kSmallN); });
    auto const large = measureAllocations([&] { return run_add(kLargeN); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::DigitalEventSeries_monotonic_append::max_bytes_ratio);
}

// @covers DigitalIntervalSeries::monotonic_append
TEST_CASE("OwningDigitalIntervalStorage::addInterval monotonic times allocates O(N) bytes",
          "[contracts][DigitalIntervalStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_add = [](std::size_t n) {
        OwningDigitalIntervalStorage storage;
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = static_cast<std::int64_t>(i * 10);
            storage.addInterval(
                    TimeFrameInterval{TimeFrameIndex{start}, TimeFrameIndex{start + 5}},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        return storage;
    };

    auto const small = measureAllocations([&] { return run_add(kSmallN); });
    auto const large = measureAllocations([&] { return run_add(kLargeN); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::DigitalIntervalSeries_monotonic_append::max_bytes_ratio);
}

// =============================================================================
// 4. AnalogTimeSeries zero-copy move construction (Rule-of-Zero guard)
// =============================================================================

// @covers AnalogTimeSeries::bulk_move_construct
TEST_CASE("AnalogTimeSeries move construction transfers vector without copying samples",
          "[contracts][AnalogTimeSeries]") {
    constexpr std::size_t kSamples = 100'000;// 400 KB of float data
    std::vector<float> samples(kSamples, 1.0f);
    float const * const original_data_ptr = samples.data();

    wt_benchmark::ScopedAllocationCounter counter;
    AnalogTimeSeries const ats(std::move(samples), kSamples);
    auto const stats = counter.stop();

    // Pointer identity holds on every platform/sanitizer (including ASan).
    CHECK(ats.getAnalogTimeSeries().data() == original_data_ptr);

    if constexpr (kAllocationCountingSupported) {
        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                       << " (400 KB if deep-copied)");
        // Only O(1) storage-wrapper metadata should be allocated — never the 400 KB sample buffer.
        CHECK(stats.bytes_allocated <= pc::AnalogTimeSeries_bulk_move_construct::max_bytes);
    }
}

// =============================================================================
// 5. Public RaggedTimeSeries APIs (PointData, LineData, MaskData)
// =============================================================================

// @covers RaggedTimeSeries::monotonic_append
TEST_CASE("PointData::addAtTime monotonic times allocates O(N) bytes",
          "[contracts][PointData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto measure_for = [](std::size_t n) {
        // Always attach an EntityRegistry so entries receive unique EntityIds
        // (matching real DataManager usage instead of colliding on EntityId(0)).
        EntityRegistry registry;
        return measureAllocations([&] {
            PointData points;
            points.setIdentityContext("bench_points", &registry);
            for (std::size_t i = 0; i < n; ++i) {
                points.addAtTime(
                        TimeFrameIndex{static_cast<std::int64_t>(i)},
                        Point2D<float>{static_cast<float>(i), static_cast<float>(i) * 0.5f},
                        NotifyObservers::No);
            }
            return points;
        });
    };

    auto const small = measure_for(kSmallN);
    auto const large = measure_for(kLargeN);

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::RaggedTimeSeries_monotonic_append::max_bytes_ratio);
}

// @covers RaggedTimeSeries::monotonic_append
TEST_CASE("LineData::addAtTime monotonic times allocates O(N) bytes",
          "[contracts][LineData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto measure_for = [](std::size_t n) {
        EntityRegistry registry;
        return measureAllocations([&] {
            LineData lines;
            lines.setIdentityContext("bench_lines", &registry);
            for (std::size_t i = 0; i < n; ++i) {
                Line2D line({Point2D<float>{0.0f, 0.0f}, Point2D<float>{1.0f, 1.0f}});
                lines.addAtTime(
                        TimeFrameIndex{static_cast<std::int64_t>(i)},
                        std::move(line),
                        NotifyObservers::No);
            }
            return lines;
        });
    };

    auto const small = measure_for(kSmallN);
    auto const large = measure_for(kLargeN);

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::RaggedTimeSeries_monotonic_append::max_bytes_ratio);
}

// @covers RaggedTimeSeries::monotonic_append
TEST_CASE("MaskData::addAtTime monotonic times allocates O(N) bytes",
          "[contracts][MaskData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto measure_for = [](std::size_t n) {
        EntityRegistry registry;
        return measureAllocations([&] {
            MaskData masks;
            masks.setIdentityContext("bench_masks", &registry);
            for (std::size_t i = 0; i < n; ++i) {
                Mask2D mask({Point2D<uint32_t>{1, 2}, Point2D<uint32_t>{3, 4}});
                masks.addAtTime(
                        TimeFrameIndex{static_cast<std::int64_t>(i)},
                        std::move(mask),
                        NotifyObservers::No);
            }
            return masks;
        });
    };

    auto const small = measure_for(kSmallN);
    auto const large = measure_for(kLargeN);

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::RaggedTimeSeries_monotonic_append::max_bytes_ratio);
}

// =============================================================================
// 6. Zero-Allocation Steady-State Read / Query Contracts
// =============================================================================

// @covers AnalogTimeSeries::steady_query
// @covers RaggedTimeSeries::steady_query
TEST_CASE("Steady-state DataObjects queries perform zero heap allocations",
          "[contracts][zero-alloc][DataObjects]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;

    SECTION("AnalogTimeSeries::getAnalogTimeSeries span traversal") {
        std::vector<float> samples(kEntries, 1.5f);
        AnalogTimeSeries const ats(std::move(samples), kEntries);

        auto const stats = measureAllocations([&] {
            float sum = 0.0f;
            for (float const v: ats.getAnalogTimeSeries()) {
                sum += v;
            }
            return sum;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::AnalogTimeSeries_steady_query::max_allocs);
    }

    SECTION("OwningRaggedStorage::getTimeRange repeated lookups") {
        OwningRaggedStorage<Point2D<float>> storage;
        for (std::size_t i = 0; i < kEntries; ++i) {
            storage.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{static_cast<float>(i), 0.0f},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }

        auto const stats = measureAllocations([&] {
            std::size_t total = 0;
            for (std::size_t i = 0; i < kEntries; ++i) {
                auto const [start, end] = storage.getTimeRange(TimeFrameIndex{static_cast<std::int64_t>(i)});
                total += (end - start);
            }
            return total;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::RaggedTimeSeries_steady_query::max_allocs);
    }

    SECTION("PointData::getAtTime lazy view iteration") {
        EntityRegistry registry;
        PointData points;
        points.setIdentityContext("bench_points", &registry);
        for (std::size_t i = 0; i < kEntries; ++i) {
            points.addAtTime(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{static_cast<float>(i), 1.0f},
                    NotifyObservers::No);
        }

        auto const stats = measureAllocations([&] {
            float acc = 0.0f;
            for (std::size_t i = 0; i < kEntries; ++i) {
                for (auto const & pt: points.getAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)})) {
                    acc += pt.x;
                }
            }
            return acc;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::RaggedTimeSeries_steady_query::max_allocs);
    }
}

// =============================================================================
// 7. DataObject Construction, Views, and Cross-Object Transfer Contracts
// =============================================================================

// @covers RaggedTimeSeries::bulk_move_construct
TEST_CASE("LineData bulk move-construction moves Line2D payloads without deep-copying points",
          "[contracts][DataObjects][move]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    // 200 lines * 100 points * 8 bytes = 160 KB of inner Point2D<float> buffers.
    // Moving the vector into LineData should only allocate RaggedStorage metadata,
    // NOT reallocate 160 KB of Point2D buffers.
    constexpr std::size_t kLines = 200;
    constexpr std::size_t kPointsPerLine = 100;

    std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
    raw_lines.reserve(kLines);
    for (std::size_t i = 0; i < kLines; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
        raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)));
    }

    auto const stats = measureAllocations([&] {
        return LineData(std::move(raw_lines));
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (160 KB+ if Line2D payloads are deep-copied)");
    // Metadata for 200 entries is ~25 KB; copying all 200 Line2D buffers pushes bytes > 180 KB.
    CHECK(stats.bytes_allocated <= kLines * pc::RaggedTimeSeries_bulk_move_construct::max_bytes_per_elem);
}

// @covers AnalogTimeSeries::zero_copy_view
TEST_CASE("AnalogTimeSeries::createView (vector-backed) allocates O(1) bytes without copying samples",
          "[contracts][DataObjects][view]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kSamples = 100'000;// 400 KB of float data
    std::vector<float> samples(kSamples);
    for (std::size_t i = 0; i < kSamples; ++i) {
        samples[i] = static_cast<float>(i);
    }
    auto source = std::make_shared<AnalogTimeSeries>(std::move(samples), kSamples);

    std::shared_ptr<AnalogTimeSeries> view1;
    auto const stats = measureAllocations([&] {
        view1 = AnalogTimeSeries::createView(source, TimeFrameIndex{10'000}, TimeFrameIndex{90'000});
        return view1->getNumSamples();
    });

    REQUIRE(view1->getAnalogTimeSeries()[0] == 10'000.0f);
    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (320 KB+ if slice is copied)");
    CHECK(stats.bytes_allocated <= pc::AnalogTimeSeries_zero_copy_view::max_bytes);

    // View-of-a-view: must stay O(1) and preserve exact cumulative offset
    std::shared_ptr<AnalogTimeSeries> view2;
    auto const nested_stats = measureAllocations([&] {
        view2 = AnalogTimeSeries::createView(view1, TimeFrameIndex{25'000}, TimeFrameIndex{75'000});
        return view2->getNumSamples();
    });
    REQUIRE(view2->getAnalogTimeSeries()[0] == 25'000.0f);
    INFO("nested allocs=" << nested_stats.alloc_count << ", bytes=" << nested_stats.bytes_allocated);
    CHECK(nested_stats.bytes_allocated <= pc::AnalogTimeSeries_zero_copy_view::max_bytes);
}

// @covers AnalogTimeSeries::zero_copy_view
TEST_CASE("AnalogTimeSeries::createView (TensorColumnAnalogStorage) allocates O(1) bytes without copying samples",
          "[contracts][DataObjects][view]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kSamples = 100'000;// 400 KB per column
    constexpr std::size_t kCols = 4;
    std::vector<float> flat(kSamples * kCols, 0.0f);
    for (std::size_t r = 0; r < kSamples; ++r) {
        flat[r * kCols + 1] = static_cast<float>(r);
    }
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kSamples);
    auto tensor = std::make_shared<TensorData const>(
            TensorData::createTimeSeries2D(flat, kSamples, kCols, time_storage, nullptr));

    auto col_storage = TensorColumnAnalogStorage(tensor, 1);
    auto source = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(col_storage), time_storage);

    std::shared_ptr<AnalogTimeSeries> view1;
    auto const stats = measureAllocations([&] {
        view1 = AnalogTimeSeries::createView(source, TimeFrameIndex{10'000}, TimeFrameIndex{90'000});
        return view1->getNumSamples();
    });

    REQUIRE(view1->getAnalogTimeSeries()[0] == 10'000.0f);
    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (400 KB+ if TensorColumnAnalogStorage falls back to materialize())");
    CHECK(stats.bytes_allocated <= pc::AnalogTimeSeries_zero_copy_view::max_bytes);

    // View-of-a-view on tensor column: must stay O(1) and preserve exact cumulative offset
    std::shared_ptr<AnalogTimeSeries> view2;
    auto const nested_stats = measureAllocations([&] {
        view2 = AnalogTimeSeries::createView(view1, TimeFrameIndex{25'000}, TimeFrameIndex{75'000});
        return view2->getNumSamples();
    });
    REQUIRE(view2->getAnalogTimeSeries()[0] == 25'000.0f);
    INFO("nested allocs=" << nested_stats.alloc_count << ", bytes=" << nested_stats.bytes_allocated);
    CHECK(nested_stats.bytes_allocated <= pc::AnalogTimeSeries_zero_copy_view::max_bytes);
}

// @covers RaggedTimeSeries::bulk_transfer
TEST_CASE("LineData::moveByEntityIds transfers Line2D payloads without deep-copying points",
          "[contracts][DataObjects][move]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    // 500 lines * 100 points * 8 bytes = 400 KB of inner Point2D<float> buffers.
    constexpr std::size_t kTotalLines = 1000;
    constexpr std::size_t kMoveCount = 500;
    constexpr std::size_t kPointsPerLine = 100;

    EntityRegistry registry;
    LineData source;
    source.setIdentityContext("source_lines", &registry);
    LineData target;
    target.setIdentityContext("target_lines", &registry);

    std::unordered_set<EntityId> to_move;
    to_move.reserve(kMoveCount);
    for (std::size_t i = 0; i < kTotalLines; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
        source.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)), NotifyObservers::No);
    }
    std::size_t seen = 0;
    for (auto const elem: source.elements()) {
        if (seen++ < kMoveCount) {
            to_move.insert(elem.id());
        }
    }

    auto const stats = measureAllocations([&] {
        return source.moveByEntityIds(target, to_move, NotifyObservers::No);
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (400-800 KB+ if Line2D payloads are deep-copied once or twice)");
    // Moving pointers + metadata should stay well under budget (double-copying 400 KB exceeds 800 KB).
    CHECK(stats.bytes_allocated <= kMoveCount * pc::RaggedTimeSeries_bulk_transfer::max_bytes_per_elem);
}

// @covers RaggedTimeSeries::rebuild_entity_ids
TEST_CASE("LineData::rebuildAllEntityIds assigns EntityIds in place without deep-copying Line2D payloads",
          "[contracts][DataObjects][entity]") {
    // 500 lines * 100 points * 8 bytes = 400 KB of inner Point2D<float> buffers.
    constexpr std::size_t kLines = 500;
    constexpr std::size_t kPointsPerLine = 100;

    std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
    raw_lines.reserve(kLines);
    for (std::size_t i = 0; i < kLines; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
        raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)));
    }

    LineData lines(std::move(raw_lines));
    Line2D const * const data_buf_before = lines.getStorageCache().data_ptr;
    Point2D<float> const * const first_pt_before = &*(*lines.elements().begin()).data().begin();

    EntityRegistry registry;
    lines.setIdentityContext("bench_rebuild_lines", &registry);

    auto const stats = measureAllocations([&] {
        lines.rebuildAllEntityIds();
        return lines.getTotalEntryCount();
    });

    // Pointer identity guarantees neither _data nor Line2D buffers were reallocated/copied (works even under ASan).
    CHECK(lines.getStorageCache().data_ptr == data_buf_before);
    CHECK(&*(*lines.elements().begin()).data().begin() == first_pt_before);

    if constexpr (kAllocationCountingSupported) {
        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                       << " (400 KB+ extra if Line2D payloads are deep-copied)");
        CHECK(stats.bytes_allocated <= kLines * pc::RaggedTimeSeries_rebuild_entity_ids::max_bytes_per_elem);
    }
}

// @covers RaggedTimeSeries::flat_iteration
TEST_CASE("LineData::elements() flat iteration yields zero-copy RaggedElement handles with zero allocations",
          "[contracts][DataObjects][elements]") {
    constexpr std::size_t kLines = 500;
    constexpr std::size_t kPointsPerLine = 100;

    EntityRegistry registry;
    LineData lines;
    lines.setIdentityContext("bench_flat_iter_lines", &registry);
    for (std::size_t i = 0; i < kLines; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.5f, 2.5f});
        lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)), NotifyObservers::No);
    }

    Line2D const * const storage_first_line = &lines.getStorageCache().getData(0);

    auto const stats = measureAllocations([&] {
        float acc = 0.0f;
        for (auto const elem: lines.elements()) {
            acc += elem.data().begin()->x + static_cast<float>(elem.id().id & 0xFFU);
        }
        return acc;
    });

    // Even under ASan, pointer identity proves zero-copy direct reference into SoA storage.
    CHECK(&(*lines.elements().begin()).data() == storage_first_line);

    if constexpr (kAllocationCountingSupported) {
        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::RaggedTimeSeries_flat_iteration::max_allocs);
    }
}

// @covers RaggedTimeSeries::zero_copy_view
TEST_CASE("LineData::createView allocates O(1) bytes without copying Line2D payloads",
          "[contracts][DataObjects][view][RaggedTimeSeries]") {
    // 10,000 lines * 16 points * 8 bytes = 1.28 MB of inner Point2D<float> buffers.
    constexpr std::size_t kLines = 10'000;
    constexpr std::size_t kPointsPerLine = 16;

    std::vector<int> tf_times(kLines + 16);
    std::ranges::iota(tf_times, 0);
    auto tf = std::make_shared<TimeFrame>(tf_times);
    auto alt_tf = std::make_shared<TimeFrame>(tf_times);

    std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
    raw_lines.reserve(kLines);
    for (std::size_t i = 0; i < kLines; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{static_cast<float>(i), 2.5f});
        raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i * 10)}, Line2D(std::move(pts)));
    }

    EntityRegistry registry;
    auto source = std::make_shared<LineData>(std::move(raw_lines));
    source->setTimeFrame(tf);
    source->setIdentityContext("bench_ragged_view_lines", &registry);
    source->rebuildAllEntityIds();

    Line2D const * const root_data_ptr = source->getStorageCache().data_ptr;
    REQUIRE(root_data_ptr != nullptr);

    std::shared_ptr<LineData> view1;
    auto const stats = measureAllocations([&] {
        view1 = LineData::createView(
                source,
                TimeFrameIndex{10'000},
                TimeFrameIndex{80'000});
        return view1->getTotalEntryCount();
    });

    REQUIRE(view1->isView());
    REQUIRE(view1->getTotalEntryCount() == 7'001);
    // Pointer identity holds under all builds (including ASan): zero Line2D copies.
    CHECK(view1->getStorageCache().isValid());
    CHECK(view1->getStorageCache().data_ptr == root_data_ptr + 1'000);
    CHECK(&(*view1->elements().begin()).data() == root_data_ptr + 1'000);

    // View-of-a-view: flattens to depth 1 in O(log T) with O(1) bytes
    std::shared_ptr<LineData> view2;
    auto const nested_stats = measureAllocations([&] {
        view2 = LineData::createView(
                view1,
                TimeFrameIndex{20'000},
                TimeFrameIndex{50'000});
        return view2->getTotalEntryCount();
    });
    REQUIRE(view2->isView());
    REQUIRE(view2->getTotalEntryCount() == 3'001);
    CHECK(view2->getStorageCache().data_ptr == root_data_ptr + 2'000);

    // createFullView and withTimeFrame also share storage with zero payload copies
    std::shared_ptr<LineData const> full_view;
    auto const full_stats = measureAllocations([&] {
        full_view = LineData::createFullView(source);
        return full_view->getTotalEntryCount();
    });
    REQUIRE(full_view->getTotalEntryCount() == kLines);
    CHECK(full_view->getStorageCache().data_ptr == root_data_ptr);

    std::shared_ptr<LineData> tf_view;
    auto const tf_stats = measureAllocations([&] {
        tf_view = LineData::withTimeFrame(source, alt_tf);
        return tf_view->getTotalEntryCount();
    });
    REQUIRE(tf_view->getTotalEntryCount() == kLines);
    CHECK(tf_view->getTimeFrame() == alt_tf);
    CHECK(tf_view->getStorageCache().data_ptr == root_data_ptr);

    // CountedValue verification: zero element copies or moves even when ASan disables malloc hooks
    {
        OwningRaggedStorage<CountedValue> counted_owning;
        counted_owning.reserve(256);
        for (std::size_t i = 0; i < 256; ++i) {
            counted_owning.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    CountedValue{static_cast<std::int64_t>(i)},
                    EntityId{i + 1});
        }
        RaggedStorageWrapper<CountedValue> const wrapper{std::move(counted_owning)};
        CountedValue::resetCounts();
        ViewRaggedStorage<CountedValue> counted_view{wrapper.getSharedOwningStorage()};
        counted_view.filterByTimeRange(TimeFrameIndex{32}, TimeFrameIndex{192});
        CHECK(counted_view.size() == 161);
        CHECK(CountedValue::copies == 0);
        CHECK(CountedValue::moves == 0);
    }

    if constexpr (kAllocationCountingSupported) {
        INFO("createView allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.bytes_allocated <= pc::RaggedTimeSeries_zero_copy_view::max_bytes);
        CHECK(nested_stats.bytes_allocated <= pc::RaggedTimeSeries_zero_copy_view::max_bytes);
        CHECK(full_stats.bytes_allocated <= pc::RaggedTimeSeries_zero_copy_view::max_bytes);
        CHECK(tf_stats.bytes_allocated <= pc::RaggedTimeSeries_zero_copy_view::max_bytes);
    }
}

// @covers DigitalEventSeries::steady_query
TEST_CASE("DigitalEventSeries::viewInRange steady-state queries perform zero heap allocations",
          "[contracts][zero-alloc][DataObjects][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;
    std::vector<int> times(kEntries + 32);
    for (std::size_t i = 0; i < times.size(); ++i) {
        times[i] = static_cast<int>(i);
    }
    auto tf = std::make_shared<TimeFrame>(std::move(times));

    EntityRegistry registry;
    DigitalEventSeries events;
    events.setTimeFrame(tf);
    events.setIdentityContext("bench_events", &registry);
    for (std::size_t i = 0; i < kEntries; ++i) {
        events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i)});
    }

    auto const stats = measureAllocations([&] {
        std::int64_t acc = 0;
        for (std::size_t i = 0; i < kEntries; ++i) {
            auto const start = TimeFrameIndex{static_cast<std::int64_t>(i)};
            auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i + 10)};
            for (auto const & ev: events.viewInRange(start, stop, *tf)) {
                acc += ev.time().getValue();
            }
        }
        return acc;
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count <= pc::DigitalEventSeries_steady_query::max_allocs);
}

// @covers DigitalEventSeries::zero_copy_view
TEST_CASE("DigitalEventSeries::createView allocates O(1) bytes without copying events",
          "[contracts][DataObjects][view][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEvents = 50'000;
    EntityRegistry registry;
    auto source = std::make_shared<DigitalEventSeries>();
    source->setIdentityContext("bench_events_view", &registry);
    for (std::size_t i = 0; i < kEvents; ++i) {
        source->addEvent(TimeFrameIndex{static_cast<std::int64_t>(i)});
    }

    std::shared_ptr<DigitalEventSeries> view1;
    auto const stats = measureAllocations([&] {
        view1 = DigitalEventSeries::createView(
                source,
                TimeFrameIndex{5'000},
                TimeFrameIndex{45'000});
        return view1->size();
    });

    REQUIRE(view1->size() == 40'001);
    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (320 KB+ if events or index vector are copied)");
    CHECK(stats.bytes_allocated <= pc::DigitalEventSeries_zero_copy_view::max_bytes);

    // View-of-a-view: must stay O(1) and intersect with parent view
    std::shared_ptr<DigitalEventSeries> view2;
    auto const nested_stats = measureAllocations([&] {
        view2 = DigitalEventSeries::createView(
                view1,
                TimeFrameIndex{0},
                TimeFrameIndex{25'000});
        return view2->size();
    });
    REQUIRE(view2->size() == 20'001);// [5000, 25000]
    INFO("nested allocs=" << nested_stats.alloc_count << ", bytes=" << nested_stats.bytes_allocated);
    CHECK(nested_stats.bytes_allocated <= pc::DigitalEventSeries_zero_copy_view::max_bytes);
}

// @covers DigitalIntervalSeries::steady_query
TEST_CASE("DigitalIntervalSeries::viewInRange steady-state queries perform zero heap allocations",
          "[contracts][zero-alloc][DataObjects][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;
    std::vector<int> times(kEntries * 10 + 32);
    for (std::size_t i = 0; i < times.size(); ++i) {
        times[i] = static_cast<int>(i);
    }
    auto tf = std::make_shared<TimeFrame>(std::move(times));

    std::vector<TimeFrameInterval> ivs;
    ivs.reserve(kEntries);
    for (std::size_t i = 0; i < kEntries; ++i) {
        auto const start = static_cast<std::int64_t>(i * 10);
        ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 5});
    }

    EntityRegistry registry;
    DigitalIntervalSeries intervals(ivs);
    intervals.setTimeFrame(tf);
    intervals.setIdentityContext("bench_intervals", &registry);

    auto const stats = measureAllocations([&] {
        std::int64_t acc = 0;
        for (std::size_t i = 0; i < kEntries; ++i) {
            auto const start = TimeFrameIndex{static_cast<std::int64_t>(i * 10)};
            auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i * 10 + 15)};
            for (auto const & iv: intervals.viewInRange(start, stop, *tf)) {
                acc += iv.time().getValue();
            }
        }
        return acc;
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count <= pc::DigitalIntervalSeries_steady_query::max_allocs);
}

// @covers DigitalIntervalSeries::zero_copy_view
TEST_CASE("DigitalIntervalSeries::createView allocates O(1) bytes without copying intervals",
          "[contracts][DataObjects][view][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kIntervals = 50'000;
    std::vector<TimeFrameInterval> ivs;
    ivs.reserve(kIntervals);
    for (std::size_t i = 0; i < kIntervals; ++i) {
        auto const start = static_cast<std::int64_t>(i * 10);
        ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 5});
    }

    EntityRegistry registry;
    auto source = std::make_shared<DigitalIntervalSeries>(ivs);
    source->setIdentityContext("bench_intervals_view", &registry);

    std::shared_ptr<DigitalIntervalSeries> view1;
    auto const stats = measureAllocations([&] {
        view1 = DigitalIntervalSeries::createView(
                source,
                TimeFrameIndex{50'000},
                TimeFrameIndex{450'000});
        return view1->size();
    });

    REQUIRE(view1->size() == 40'001);
    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (320 KB+ if intervals or index vector are copied)");
    CHECK(stats.bytes_allocated <= pc::DigitalIntervalSeries_zero_copy_view::max_bytes);

    // View-of-a-view: must stay O(1) and intersect with parent view
    std::shared_ptr<DigitalIntervalSeries> view2;
    auto const nested_stats = measureAllocations([&] {
        view2 = DigitalIntervalSeries::createView(
                view1,
                TimeFrameIndex{0},
                TimeFrameIndex{250'000});
        return view2->size();
    });
    REQUIRE(view2->size() == 20'001);// [50000, 250000]
    INFO("nested allocs=" << nested_stats.alloc_count << ", bytes=" << nested_stats.bytes_allocated);
    CHECK(nested_stats.bytes_allocated <= pc::DigitalIntervalSeries_zero_copy_view::max_bytes);
}

// =============================================================================
// 8. AnalogTimeSeries & RaggedAnalogTimeSeries / Non-Entity Ragged Storage Contracts
// =============================================================================

// @covers RaggedAnalogTimeSeries::steady_query
TEST_CASE("OwningRaggedStorage<float, false>::getSpanAtTime steady-state queries perform zero heap allocations",
          "[contracts][zero-alloc][RaggedAnalogStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;
    OwningRaggedStorage<float, false> storage;
    for (std::size_t i = 0; i < kEntries; ++i) {
        auto const t = TimeFrameIndex{static_cast<std::int64_t>(i)};
        storage.append(t, static_cast<float>(i));
        storage.append(t, static_cast<float>(i) + 0.5f);
    }

    auto const stats = measureAllocations([&] {
        float acc = 0.0f;
        for (std::size_t i = 0; i < kEntries; ++i) {
            for (float const v: storage.getSpanAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)})) {
                acc += v;
            }
        }
        return acc;
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count <= pc::RaggedAnalogTimeSeries_steady_query::max_allocs);
}

// @covers RaggedAnalogTimeSeries::monotonic_append
TEST_CASE("RaggedAnalogTimeSeries::appendAtTime monotonic times allocates O(N) bytes",
          "[contracts][RaggedAnalogTimeSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    // Reuse a pre-allocated batch vector so only RaggedAnalogTimeSeries's own storage growth is measured.
    std::vector<float> const batch{1.0f, 2.0f};
    auto run_append = [&](std::size_t n) {
        RaggedAnalogTimeSeries ragged;
        for (std::size_t i = 0; i < n; ++i) {
            ragged.appendAtTime(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    batch,
                    NotifyObservers::No);
        }
        return ragged;
    };

    auto const small = measureAllocations([&] { return run_append(kSmallN); });
    auto const large = measureAllocations([&] { return run_append(kLargeN); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::RaggedAnalogTimeSeries_monotonic_append::max_bytes_ratio);
}

// @covers RaggedAnalogTimeSeries::steady_query
TEST_CASE("RaggedAnalogTimeSeries::getDataAtTime steady-state queries perform zero heap allocations",
          "[contracts][zero-alloc][RaggedAnalogTimeSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;
    RaggedAnalogTimeSeries ragged;
    std::vector<float> const batch{1.0f, 2.5f};
    for (std::size_t i = 0; i < kEntries; ++i) {
        ragged.appendAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, batch, NotifyObservers::No);
    }

    SECTION("getDataAtTime span lookup") {
        auto const stats = measureAllocations([&] {
            float acc = 0.0f;
            for (std::size_t i = 0; i < kEntries; ++i) {
                for (float const v: ragged.getDataAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)})) {
                    acc += v;
                }
            }
            return acc;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::RaggedAnalogTimeSeries_steady_query::max_allocs);
    }

    SECTION("elements() flat range traversal") {
        auto const stats = measureAllocations([&] {
            float acc = 0.0f;
            for (auto const elem: ragged.elements()) {
                (void) elem.time();
                acc += elem.value();
            }
            return acc;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::RaggedAnalogTimeSeries_steady_query::max_allocs);
    }
}

// @covers AnalogTimeSeries::range_query
TEST_CASE("AnalogTimeSeries::getDataInTimeFrameIndexRange steady-state queries perform zero heap allocations",
          "[contracts][zero-alloc][AnalogTimeSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;

    SECTION("Dense regular sampling") {
        std::vector<float> samples(kEntries, 1.25f);
        AnalogTimeSeries const ats(std::move(samples), kEntries);

        auto const stats = measureAllocations([&] {
            float acc = 0.0f;
            for (std::size_t i = 0; i < kEntries; ++i) {
                auto const start = TimeFrameIndex{static_cast<std::int64_t>(i)};
                auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i + 8)};
                for (float const v: ats.getDataInTimeFrameIndexRange(start, stop)) {
                    acc += v;
                }
            }
            return acc;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::AnalogTimeSeries_range_query::max_allocs);
    }

    SECTION("Irregular timestamp vector") {
        std::vector<float> samples(kEntries, 1.25f);
        std::vector<TimeFrameIndex> times;
        times.reserve(kEntries);
        for (std::size_t i = 0; i < kEntries; ++i) {
            times.emplace_back(static_cast<std::int64_t>(i * 3 + (i % 2)));
        }
        AnalogTimeSeries const ats(std::move(samples), std::move(times));

        auto const stats = measureAllocations([&] {
            float acc = 0.0f;
            for (std::size_t i = 0; i < kEntries; ++i) {
                auto const start = TimeFrameIndex{static_cast<std::int64_t>(i * 3)};
                auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i * 3 + 12)};
                for (float const v: ats.getDataInTimeFrameIndexRange(start, stop)) {
                    acc += v;
                }
            }
            return acc;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count <= pc::AnalogTimeSeries_range_query::max_allocs);
    }
}

// =============================================================================
// 9. TensorData & TimeFrame Contracts
// =============================================================================

// @covers TensorData::monotonic_append
TEST_CASE("TensorData::upsertRows batch insert allocates O(N) bytes",
          "[contracts][TensorData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kCols = 4;

    auto measure_upsert = [](std::size_t n) {
        std::vector<int> times(n);
        std::vector<std::pair<int, std::vector<float>>> frame_rows;
        frame_rows.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            times[i] = static_cast<int>(i);
            frame_rows.emplace_back(
                    static_cast<int>(i),
                    std::vector<float>{
                            static_cast<float>(i),
                            static_cast<float>(i) + 1.0f,
                            static_cast<float>(i) + 2.0f,
                            static_cast<float>(i) + 3.0f});
        }
        auto tf = std::make_shared<TimeFrame>(times);

        return measureAllocations([&] {
            TensorData tensor;
            tensor.upsertRows(frame_rows, tf);
            return tensor;
        });
    };

    auto const small = measure_upsert(kSmallN);
    auto const large = measure_upsert(kLargeN);

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " (cols=" << kCols << ") -> allocs=" << small.alloc_count
              << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " (cols=" << kCols << ") -> allocs=" << large.alloc_count
              << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::TensorData_monotonic_append::max_bytes_ratio);
}

// @covers TensorData::steady_query
TEST_CASE("TensorData::getColumn allocates O(N) bytes",
          "[contracts][TensorData]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kCols = 4;

    auto measure_get_col = [](std::size_t n) {
        std::vector<float> const flat(n * kCols, 1.25f);
        auto time_storage = TimeIndexStorageFactory::createDenseFromZero(n);
        auto const tensor = TensorData::createTimeSeries2D(flat, n, kCols, time_storage, nullptr);

        return measureAllocations([&] { return tensor.getColumn(1); });
    };

    auto const small = measure_get_col(kSmallN);
    auto const large = measure_get_col(kLargeN);

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=" << kSmallN << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=" << kLargeN << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= pc::TensorData_steady_query::max_bytes_ratio);
}

// @covers TensorData::zero_copy_view
TEST_CASE("TensorColumnAnalogStorage creates zero-copy AnalogTimeSeries view over TensorData column",
          "[contracts][TensorData][view]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kRows = 100'000;// 400 KB per column, 1.6 MB matrix
    constexpr std::size_t kCols = 4;
    std::vector<float> const flat(kRows * kCols, 2.5f);
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(kRows);
    auto tensor = std::make_shared<TensorData const>(
            TensorData::createTimeSeries2D(flat, kRows, kCols, time_storage, nullptr));

    auto const * arma_storage = tensor->storage().getAsChecked<ArmadilloTensorStorage>(
            TensorStorageType::Armadillo);
    REQUIRE(arma_storage != nullptr);
    float const * const expected_col_ptr = arma_storage->matrix().colptr(2);

    wt_benchmark::ScopedAllocationCounter counter;
    auto col_storage = TensorColumnAnalogStorage(tensor, 2);
    auto analog_view = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(col_storage), time_storage);
    auto const create_stats = counter.stop();

    // Pointer identity guarantees zero-copy directly into the Armadillo column buffer.
    CHECK(analog_view->getAnalogTimeSeries().data() == expected_col_ptr);

    INFO("create: allocs=" << create_stats.alloc_count << ", bytes=" << create_stats.bytes_allocated
                           << " (400 KB+ if column is copied)");
    CHECK(create_stats.bytes_allocated <= pc::TensorData_zero_copy_view::max_bytes);

    auto const read_stats = measureAllocations([&] {
        float acc = 0.0f;
        for (float const v: analog_view->getAnalogTimeSeries()) {
            acc += v;
        }
        return acc;
    });

    INFO("read: allocs=" << read_stats.alloc_count << ", bytes=" << read_stats.bytes_allocated);
    CHECK(read_stats.alloc_count == 0);
}

// @covers TimeFrame::steady_query
TEST_CASE("TimeFrame::getIndexAtTime steady-state queries perform zero heap allocations",
          "[contracts][zero-alloc][TimeFrame]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kEntries = 2000;
    std::vector<int> times(kEntries);
    for (std::size_t i = 0; i < kEntries; ++i) {
        times[i] = static_cast<int>(i * 2);
    }
    TimeFrame const tf(times);

    auto const stats = measureAllocations([&] {
        std::int64_t acc = 0;
        for (std::size_t i = 0; i < kEntries; ++i) {
            auto const exact = tf.getIndexAtTime(ClockTicks{static_cast<int>(i * 2)});
            auto const between = tf.getIndexAtTime(ClockTicks{static_cast<int>(i * 2 + 1)});
            acc += exact.getValue() + between.getValue();
        }
        return acc;
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
    CHECK(stats.alloc_count <= pc::TimeFrame_steady_query::max_allocs);
}

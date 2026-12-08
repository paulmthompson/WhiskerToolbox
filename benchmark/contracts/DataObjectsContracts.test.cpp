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
#include "AnalogTimeSeries/storage/RaggedAnalogStorage.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/RaggedStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"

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
// 1. OwningRaggedAnalogStorage
// =============================================================================

// @covers RaggedAnalogStorage::monotonic_append
TEST_CASE("OwningRaggedAnalogStorage::append monotonic times allocates O(N) bytes",
          "[contracts][RaggedAnalogStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_append = [](std::size_t n) {
        OwningRaggedAnalogStorage storage;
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

    CHECK(bytes_ratio <= pc::RaggedAnalogStorage_monotonic_append::max_bytes_ratio);
    CHECK(allocs_ratio <= pc::RaggedAnalogStorage_monotonic_append::max_allocs_ratio);
}

// @covers RaggedAnalogStorage::monotonic_append
TEST_CASE("OwningRaggedAnalogStorage::append same-time entries uses O(log N) allocations",
          "[contracts][RaggedAnalogStorage]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_same_time = [](std::size_t n) {
        OwningRaggedAnalogStorage storage;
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

    // 2 vectors * ~14 geometric doublings + 1 map node << max_same_time_allocs at N=5000.
    CHECK(large.alloc_count <= pc::RaggedAnalogStorage_monotonic_append::max_same_time_allocs);
    CHECK(bytes_ratio <= pc::RaggedAnalogStorage_monotonic_append::max_bytes_ratio);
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
    AnalogTimeSeries ats(std::move(samples), kSamples);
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
TEST_CASE("AnalogTimeSeries::createView allocates O(1) bytes without copying samples",
          "[contracts][DataObjects][view]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kSamples = 100'000;// 400 KB of float data
    std::vector<float> samples(kSamples, 1.0f);
    auto source = std::make_shared<AnalogTimeSeries>(std::move(samples), kSamples);

    auto const stats = measureAllocations([&] {
        return AnalogTimeSeries::createView(source, TimeFrameIndex{10'000}, TimeFrameIndex{90'000});
    });

    INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated
                   << " (320 KB+ if slice is copied)");
    CHECK(stats.bytes_allocated <= pc::AnalogTimeSeries_zero_copy_view::max_bytes);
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
    for (auto const & [t, entry]: source.elements()) {
        (void) t;
        if (seen++ < kMoveCount) {
            to_move.insert(entry.entity_id);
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

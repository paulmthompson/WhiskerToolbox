/**
 * @file PlottingContracts.test.cpp
 * @brief Strictly deterministic allocation contracts for GatherResult, CorePlotting, and SpatialIndex hot paths.
 *
 * Zero wall-clock timing assertions — catches O(N) -> O(N^2) allocation blowups
 * and accidental full-buffer copies in plotting and trial-alignment paths.
 * All DataObjects fixtures attach an EntityRegistry to reflect real DataManager usage.
 */

#include "common/AllocationCounter.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/boundingbox.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "CorePlotting/Layout/LayoutTransform.hpp"
#include "CorePlotting/Layout/SeriesLayout.hpp"
#include "CorePlotting/LineBatch/LineBatchBuilder.hpp"
#include "CorePlotting/LineDecimation/MinMaxPolylineDecimation.hpp"
#include "CorePlotting/Mappers/TimeSeriesMapper.hpp"
#include "CorePlotting/SceneGraph/RenderablePrimitives.hpp"
#include "CorePlotting/SceneGraph/SceneBuilder.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "GatherResult/GatherResult.hpp"
#include "Lines/Line_Data.hpp"
#include "SpatialIndex/QuadTree.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <random>
#include <vector>

using wt_benchmark::kAllocationCountingSupported;
using wt_benchmark::measureAllocations;

namespace {

constexpr double kMaxLinearBytesRatio = 16.0;

std::shared_ptr<TimeFrame> makeIdentityTimeFrame(std::size_t length) {
    std::vector<int> times(length);
    std::iota(times.begin(), times.end(), 0);
    return std::make_shared<TimeFrame>(std::move(times));
}

std::shared_ptr<DigitalIntervalSeries> makeTrialIntervals(
        std::size_t num_trials,
        std::int64_t spacing,
        std::int64_t width,
        std::shared_ptr<TimeFrame> const & tf,
        EntityRegistry & registry) {
    std::vector<TimeFrameInterval> intervals;
    intervals.reserve(num_trials);
    for (std::size_t i = 0; i < num_trials; ++i) {
        auto const start = static_cast<std::int64_t>(i) * spacing;
        intervals.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + width});
    }
    auto series = std::make_shared<DigitalIntervalSeries>(intervals);
    series->setTimeFrame(tf);
    series->setIdentityContext("bench_trials", &registry);
    return series;
}

CorePlotting::RenderablePolyLineBatch makeDensePolyLine(std::size_t num_vertices) {
    CorePlotting::RenderablePolyLineBatch batch;
    batch.vertices.reserve(num_vertices * 2);
    for (std::size_t i = 0; i < num_vertices; ++i) {
        auto const x = static_cast<float>(i);
        batch.vertices.push_back(x);
        batch.vertices.push_back(std::sin(x * 0.05f));
    }
    batch.line_start_indices.push_back(0);
    batch.line_vertex_counts.push_back(static_cast<std::int32_t>(num_vertices));
    return batch;
}

}// namespace

// =============================================================================
// 1. GatherResult — Trial Alignment Allocation Scaling
// =============================================================================

TEST_CASE("GatherResult::gather on DigitalEventSeries scales O(N_trials) in bytes",
          "[contracts][GatherResult]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kSmallTrials = 100;
    constexpr std::size_t kLargeTrials = 1000;
    constexpr std::int64_t kSpacing = 100;
    constexpr std::int64_t kWindow = 50;
    constexpr std::size_t kTimelineLen = kLargeTrials * static_cast<std::size_t>(kSpacing) + 200;

    EntityRegistry registry;
    auto tf = makeIdentityTimeFrame(kTimelineLen);

    auto events = std::make_shared<DigitalEventSeries>();
    events->setTimeFrame(tf);
    events->setIdentityContext("bench_events", &registry);
    for (std::int64_t t = 0; t < static_cast<std::int64_t>(kTimelineLen); t += 10) {
        events->addEvent(TimeFrameIndex{t});
    }

    auto trials_small = makeTrialIntervals(kSmallTrials, kSpacing, kWindow, tf, registry);
    auto trials_large = makeTrialIntervals(kLargeTrials, kSpacing, kWindow, tf, registry);

    auto const small = measureAllocations([&] { return gather(events, trials_small); });
    auto const large = measureAllocations([&] { return gather(events, trials_large); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("trials=" << kSmallTrials << " -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("trials=" << kLargeTrials << " -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= kMaxLinearBytesRatio);
}

TEST_CASE("GatherResult::gather on AnalogTimeSeries uses zero-copy views O(N_trials) bytes",
          "[contracts][GatherResult]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr std::size_t kSmallTrials = 100;
    constexpr std::size_t kLargeTrials = 1000;
    constexpr std::int64_t kSpacing = 200;
    constexpr std::int64_t kWindow = 100;
    constexpr std::size_t kSamples = kLargeTrials * static_cast<std::size_t>(kSpacing) + 200;

    EntityRegistry registry;
    auto tf = makeIdentityTimeFrame(kSamples);

    std::vector<float> values(kSamples, 1.0f);
    auto analog = std::make_shared<AnalogTimeSeries>(std::move(values), kSamples);
    analog->setTimeFrame(tf);

    auto trials_small = makeTrialIntervals(kSmallTrials, kSpacing, kWindow, tf, registry);
    auto trials_large = makeTrialIntervals(kLargeTrials, kSpacing, kWindow, tf, registry);

    auto const small = measureAllocations([&] { return gather(analog, trials_small); });
    auto const large = measureAllocations([&] { return gather(analog, trials_large); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("trials=" << kSmallTrials << " -> bytes=" << small.bytes_allocated);
    INFO("trials=" << kLargeTrials << " -> bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= kMaxLinearBytesRatio);
    // Zero-copy views must not copy the 100-sample float payload (400 KB) per trial;
    // ensure average bytes allocated per trial stays compact.
    CHECK(large.bytes_allocated < kLargeTrials * 2048);
}

// =============================================================================
// 2. CorePlotting — Min-Max Polyline Decimation O(buckets) Memory Contract
// =============================================================================

TEST_CASE("decimatePolyLineBatchMinMax allocates O(buckets) bytes independent of input N",
          "[contracts][CorePlotting]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    constexpr CorePlotting::MinMaxDecimationParams kParams{.bucket_count = 512};
    auto const batch_small = makeDensePolyLine(10'000);
    auto const batch_large = makeDensePolyLine(100'000);

    auto const small = measureAllocations([&] {
        return CorePlotting::decimatePolyLineBatchMinMax(batch_small, kParams);
    });
    auto const large = measureAllocations([&] {
        return CorePlotting::decimatePolyLineBatchMinMax(batch_large, kParams);
    });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=10k  -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=100k -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio << " (expected ~1.0x for fixed bucket_count=512)");

    // Output depends on bucket_count, not input vertex count (10x more input must NOT allocate ~10x bytes).
    CHECK(bytes_ratio <= 2.0);
    // Tight absolute ceiling for 512 buckets (at most 2*512+2 vertices * 8 bytes ~ 8 KB + bucket scratch):
    // catches constant-factor regressions where both 10k and 100k allocate bloated intermediates.
    CHECK(large.bytes_allocated < 32'768);
}

// =============================================================================
// 3. CorePlotting — LineBatchBuilder & SceneBuilder
// =============================================================================

TEST_CASE("buildLineBatchFromLineData allocates O(N) bytes",
          "[contracts][CorePlotting]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto build_lines = [](std::size_t n, EntityRegistry & registry) {
        LineData lines;
        lines.setIdentityContext("bench_lines", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            auto const y = static_cast<float>(i);
            Line2D line({Point2D<float>{0.0f, y}, Point2D<float>{5.0f, y + 1.0f}, Point2D<float>{10.0f, y}});
            lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, std::move(line), NotifyObservers::No);
        }
        return lines;
    };

    EntityRegistry reg_small;
    auto const lines_small = build_lines(500, reg_small);
    EntityRegistry reg_large;
    auto const lines_large = build_lines(5000, reg_large);

    auto const small = measureAllocations([&] {
        return CorePlotting::buildLineBatchFromLineData(lines_small, 100.0f, 100.0f);
    });
    auto const large = measureAllocations([&] {
        return CorePlotting::buildLineBatchFromLineData(lines_large, 100.0f, 100.0f);
    });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=500  -> bytes=" << small.bytes_allocated);
    INFO("N=5000 -> bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= kMaxLinearBytesRatio);
}

TEST_CASE("SceneBuilder::addGlyphs + build scales O(N) in bytes",
          "[contracts][CorePlotting]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto measure_scene = [](std::size_t n) {
        EntityRegistry registry;
        auto tf = makeIdentityTimeFrame(n + 16);
        DigitalEventSeries events;
        events.setTimeFrame(tf);
        events.setIdentityContext("bench_events", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i)});
        }

        CorePlotting::SeriesLayout const layout("events", CorePlotting::LayoutTransform(0.0f, 1.0f), 0);
        BoundingBox const bounds(0.0f, -2.0f, static_cast<float>(n) + 1.0f, 2.0f);

        return measureAllocations([&] {
            return CorePlotting::SceneBuilder()
                    .setBounds(bounds)
                    .addGlyphs("events", CorePlotting::TimeSeriesMapper::mapEvents(events, layout, *tf))
                    .build();
        });
    };

    auto const small = measure_scene(500);
    auto const large = measure_scene(5000);

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=500  -> bytes=" << small.bytes_allocated);
    INFO("N=5000 -> bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= kMaxLinearBytesRatio);
}

// =============================================================================
// 4. SpatialIndex — QuadTree Allocation Scaling
// =============================================================================

TEST_CASE("QuadTree::insert distributed 2D points scales O(N) in bytes",
          "[contracts][SpatialIndex]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    auto run_insert = [](std::size_t n) {
        BoundingBox const bounds(0.0f, 0.0f, 1000.0f, 1000.0f);
        QuadTree<EntityId> tree(bounds);
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> dist(1.0f, 999.0f);
        for (std::size_t i = 0; i < n; ++i) {
            tree.insert(dist(rng), dist(rng), EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        return tree;
    };

    auto const small = measureAllocations([&] { return run_insert(500); });
    auto const large = measureAllocations([&] { return run_insert(5000); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=500  -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=5000 -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio);

    CHECK(bytes_ratio <= kMaxLinearBytesRatio);
}

// =============================================================================
// 5. Zero-Allocation Steady-State Plotting & Spatial Query Contracts
// =============================================================================

TEST_CASE("Steady-state plotting mappers and spatial queries perform zero heap allocations",
          "[contracts][zero-alloc][CorePlotting][SpatialIndex]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    SECTION("QuadTree::queryPointers with reusable scratch buffer") {
        constexpr std::size_t kPoints = 4000;
        BoundingBox const bounds(0.0f, 0.0f, 1000.0f, 1000.0f);
        QuadTree<EntityId> tree(bounds);

        std::vector<std::pair<float, float>> coords;
        coords.reserve(kPoints);
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> dist(1.0f, 999.0f);
        for (std::size_t i = 0; i < kPoints; ++i) {
            float const x = dist(rng);
            float const y = dist(rng);
            coords.emplace_back(x, y);
            tree.insert(x, y, EntityId{static_cast<std::uint64_t>(i + 1)});
        }

        // Pre-allocate scratch output buffer once outside the hot query loop.
        std::vector<QuadTreePoint<EntityId> const *> hits;
        hits.reserve(256);

        auto const stats = measureAllocations([&] {
            std::size_t total_hits = 0;
            for (std::size_t i = 0; i < 1000; ++i) {
                hits.clear();
                auto const [x, y] = coords[i];
                tree.queryPointers(BoundingBox(x - 2.0f, y - 2.0f, x + 2.0f, y + 2.0f), hits);
                total_hits += hits.size();
            }
            return total_hits;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count == 0);
    }

    SECTION("TimeSeriesMapper::mapEvents lazy range traversal") {
        constexpr std::size_t kEvents = 5000;
        EntityRegistry registry;
        auto tf = makeIdentityTimeFrame(kEvents + 16);
        DigitalEventSeries events;
        events.setTimeFrame(tf);
        events.setIdentityContext("bench_events", &registry);
        for (std::size_t i = 0; i < kEvents; ++i) {
            events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i)});
        }

        CorePlotting::SeriesLayout const layout("events", CorePlotting::LayoutTransform(0.0f, 1.0f), 0);

        auto const stats = measureAllocations([&] {
            float x_sum = 0.0f;
            for (auto const & elem: CorePlotting::TimeSeriesMapper::mapEvents(events, layout, *tf)) {
                x_sum += elem.x;
            }
            return x_sum;
        });

        INFO("allocs=" << stats.alloc_count << ", bytes=" << stats.bytes_allocated);
        CHECK(stats.alloc_count == 0);
    }
}

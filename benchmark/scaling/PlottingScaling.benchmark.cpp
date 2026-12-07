/**
 * @file PlottingScaling.benchmark.cpp
 * @brief Fast Google Benchmark asymptotic complexity suite for GatherResult, CorePlotting, and SpatialIndex.
 *
 * Headless CPU hot paths (no Qt or OpenGL context required). All DataObjects
 * fixtures attach an EntityRegistry to reflect realistic DataManager usage.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/boundingbox.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "CorePlotting/Layout/LayoutTransform.hpp"
#include "CorePlotting/Layout/SeriesLayout.hpp"
#include "CorePlotting/LineBatch/CpuLineBatchIntersector.hpp"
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

#include <benchmark/benchmark.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <random>
#include <vector>

namespace {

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

// =============================================================================
// 1. GatherResult Trial Alignment
// =============================================================================

void BM_GatherResult_EventsByTrials(benchmark::State & state) {
    auto const num_trials = static_cast<std::size_t>(state.range(0));
    constexpr std::int64_t kSpacing = 100;
    constexpr std::int64_t kWindow = 50;
    constexpr std::size_t kMaxTimeline = 2048 * static_cast<std::size_t>(kSpacing) + 200;

    EntityRegistry registry;
    auto tf = makeIdentityTimeFrame(kMaxTimeline);
    auto events = std::make_shared<DigitalEventSeries>();
    events->setTimeFrame(tf);
    events->setIdentityContext("bench_events", &registry);
    for (std::int64_t t = 0; t < static_cast<std::int64_t>(kMaxTimeline); t += 10) {
        events->addEvent(TimeFrameIndex{t});
    }
    auto trials = makeTrialIntervals(num_trials, kSpacing, kWindow, tf, registry);

    for (auto _: state) {
        auto gathered = gather(events, trials);
        benchmark::DoNotOptimize(gathered.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_GatherResult_EventsByTrials)
        ->RangeMultiplier(4)
        ->Range(32, 2048)
        ->Complexity();

void BM_GatherResult_AnalogByTrials(benchmark::State & state) {
    auto const num_trials = static_cast<std::size_t>(state.range(0));
    constexpr std::int64_t kSpacing = 100;
    constexpr std::int64_t kWindow = 50;
    constexpr std::size_t kMaxSamples = 2048 * static_cast<std::size_t>(kSpacing) + 200;

    EntityRegistry registry;
    auto tf = makeIdentityTimeFrame(kMaxSamples);
    std::vector<float> values(kMaxSamples, 1.0f);
    auto analog = std::make_shared<AnalogTimeSeries>(std::move(values), kMaxSamples);
    analog->setTimeFrame(tf);
    auto trials = makeTrialIntervals(num_trials, kSpacing, kWindow, tf, registry);

    for (auto _: state) {
        auto gathered = gather(analog, trials);
        benchmark::DoNotOptimize(gathered.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_GatherResult_AnalogByTrials)
        ->RangeMultiplier(4)
        ->Range(32, 2048)
        ->Complexity();

// =============================================================================
// 2. CorePlotting — Min-Max Polyline Decimation
// =============================================================================

void BM_DecimatePolyLine_MinMax(benchmark::State & state) {
    auto const num_vertices = static_cast<std::size_t>(state.range(0));
    CorePlotting::RenderablePolyLineBatch batch;
    batch.vertices.reserve(num_vertices * 2);
    for (std::size_t i = 0; i < num_vertices; ++i) {
        auto const x = static_cast<float>(i);
        batch.vertices.push_back(x);
        batch.vertices.push_back(std::sin(x * 0.05f));
    }
    batch.line_start_indices.push_back(0);
    batch.line_vertex_counts.push_back(static_cast<std::int32_t>(num_vertices));
    constexpr CorePlotting::MinMaxDecimationParams kParams{.bucket_count = 512};

    for (auto _: state) {
        auto decimated = CorePlotting::decimatePolyLineBatchMinMax(batch, kParams);
        benchmark::DoNotOptimize(decimated.vertices.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_DecimatePolyLine_MinMax)
        ->RangeMultiplier(4)
        ->Range(1024, 262144)
        ->Complexity();

// =============================================================================
// 3. CorePlotting — LineBatchBuilder & CpuLineBatchIntersector
// =============================================================================

void BM_LineBatch_BuildFromLineData(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    EntityRegistry registry;
    LineData lines;
    lines.setIdentityContext("bench_lines", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        auto const y = static_cast<float>(i);
        Line2D line({Point2D<float>{0.0f, y}, Point2D<float>{5.0f, y + 1.0f}, Point2D<float>{10.0f, y}});
        lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, std::move(line), NotifyObservers::No);
    }

    for (auto _: state) {
        auto batch = CorePlotting::buildLineBatchFromLineData(lines, 100.0f, 100.0f);
        benchmark::DoNotOptimize(batch.segments.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_LineBatch_BuildFromLineData)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

void BM_LineBatch_CpuIntersect(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    EntityRegistry registry;
    LineData lines;
    lines.setIdentityContext("bench_lines", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        float const y = -0.9f + 1.8f * (static_cast<float>(i) / static_cast<float>(n));
        Line2D line({Point2D<float>{-0.8f, y}, Point2D<float>{0.0f, y + 0.01f}, Point2D<float>{0.8f, y}});
        lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, std::move(line), NotifyObservers::No);
    }
    auto const batch = CorePlotting::buildLineBatchFromLineData(lines, 2.0f, 2.0f);
    CorePlotting::CpuLineBatchIntersector const intersector;
    CorePlotting::LineIntersectionQuery const query{
            .start_ndc = {0.0f, -0.5f},
            .end_ndc = {0.0f, 0.5f},
            .tolerance = 0.02f,
            .mvp = glm::mat4(1.0f)};

    for (auto _: state) {
        auto result = intersector.intersect(batch, query);
        benchmark::DoNotOptimize(result.intersected_line_indices.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_LineBatch_CpuIntersect)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// =============================================================================
// 4. CorePlotting — SceneBuilder (Mapped Events -> GPU Batch + Spatial Index)
// =============================================================================

void BM_SceneBuilder_AddGlyphsAndBuild(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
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

    for (auto _: state) {
        auto scene = CorePlotting::SceneBuilder()
                             .setBounds(bounds)
                             .addGlyphs("events", CorePlotting::TimeSeriesMapper::mapEvents(events, layout, *tf))
                             .build();
        benchmark::DoNotOptimize(scene.glyph_batches.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_SceneBuilder_AddGlyphsAndBuild)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// =============================================================================
// 5. SpatialIndex — QuadTree Insert & Query
// =============================================================================

void BM_QuadTree_Insert(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    BoundingBox const bounds(0.0f, 0.0f, 1000.0f, 1000.0f);

    std::vector<std::pair<float, float>> coords;
    coords.reserve(n);
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(1.0f, 999.0f);
    for (std::size_t i = 0; i < n; ++i) {
        coords.emplace_back(dist(rng), dist(rng));
    }

    for (auto _: state) {
        QuadTree<EntityId> tree(bounds);
        for (std::size_t i = 0; i < n; ++i) {
            tree.insert(coords[i].first, coords[i].second, EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        benchmark::DoNotOptimize(tree.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_QuadTree_Insert)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

void BM_QuadTree_RangeQuery(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    BoundingBox const bounds(0.0f, 0.0f, 1000.0f, 1000.0f);
    QuadTree<EntityId> tree(bounds);

    std::vector<std::pair<float, float>> coords;
    coords.reserve(n);
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(1.0f, 999.0f);
    for (std::size_t i = 0; i < n; ++i) {
        float const x = dist(rng);
        float const y = dist(rng);
        coords.emplace_back(x, y);
        tree.insert(x, y, EntityId{static_cast<std::uint64_t>(i + 1)});
    }

    std::vector<QuadTreePoint<EntityId> const *> hits;
    hits.reserve(32);

    for (auto _: state) {
        std::size_t total_hits = 0;
        for (std::size_t i = 0; i < n; ++i) {
            hits.clear();
            auto const [x, y] = coords[i];
            tree.queryPointers(BoundingBox(x - 2.0f, y - 2.0f, x + 2.0f, y + 2.0f), hits);
            total_hits += hits.size();
        }
        benchmark::DoNotOptimize(total_hits);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_QuadTree_RangeQuery)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

}// namespace

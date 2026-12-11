/**
 * @file DataObjectsScaling.benchmark.cpp
 * @brief Fast Google Benchmark asymptotic complexity suite for core DataObjects.
 *
 * Each benchmark sweeps N from 64 to 16384 (5 points, RangeMultiplier(4)) and
 * enables Google Benchmark's built-in Big-O fitting (->Complexity()). Run with
 * --benchmark_min_time=0.05s to finish in a few seconds locally, and validate
 * the fitted Big-O classes with benchmark/check_complexity.py.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/storage/RaggedAnalogStorage.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/RaggedStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <benchmark/benchmark.h>

#include <cstdint>
#include <vector>

namespace {

// @covers RaggedAnalogStorage::monotonic_append
void BM_RaggedAnalog_AppendMonotonic(benchmark::State & state) {
    auto const n = state.range(0);
    for (auto _: state) {
        OwningRaggedAnalogStorage storage;
        for (std::int64_t i = 0; i < n; ++i) {
            storage.append(TimeFrameIndex{i}, static_cast<float>(i));
        }
        benchmark::DoNotOptimize(storage.size());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedAnalog_AppendMonotonic)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedAnalogStorage::monotonic_append
void BM_RaggedAnalog_AppendSameTime(benchmark::State & state) {
    auto const n = state.range(0);
    TimeFrameIndex const t{0};
    for (auto _: state) {
        OwningRaggedAnalogStorage storage;
        for (std::int64_t i = 0; i < n; ++i) {
            storage.append(t, static_cast<float>(i));
        }
        benchmark::DoNotOptimize(storage.size());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedAnalog_AppendSameTime)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::monotonic_append
void BM_RaggedStorage_AppendMonotonic(benchmark::State & state) {
    auto const n = state.range(0);
    for (auto _: state) {
        OwningRaggedStorage<Point2D<float>> storage;
        for (std::int64_t i = 0; i < n; ++i) {
            storage.append(
                    TimeFrameIndex{i},
                    Point2D<float>{static_cast<float>(i), 0.0f},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        benchmark::DoNotOptimize(storage.size());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedStorage_AppendMonotonic)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::steady_query
void BM_RaggedStorage_QueryByTime(benchmark::State & state) {
    auto const n = state.range(0);
    OwningRaggedStorage<Point2D<float>> storage;
    for (std::int64_t i = 0; i < n; ++i) {
        storage.append(
                TimeFrameIndex{i},
                Point2D<float>{static_cast<float>(i), 0.0f},
                EntityId{static_cast<std::uint64_t>(i + 1)});
    }

    for (auto _: state) {
        std::size_t total = 0;
        for (std::int64_t i = 0; i < n; ++i) {
            auto const range = storage.getTimeRange(TimeFrameIndex{i});
            total += (range.second - range.first);
        }
        benchmark::DoNotOptimize(total);
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedStorage_QueryByTime)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers DigitalEventSeries::monotonic_append
void BM_DigitalEvent_AddMonotonic(benchmark::State & state) {
    auto const n = state.range(0);
    for (auto _: state) {
        OwningDigitalEventStorage storage;
        for (std::int64_t i = 0; i < n; ++i) {
            storage.addEvent(TimeFrameIndex{i}, EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        benchmark::DoNotOptimize(storage.size());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_DigitalEvent_AddMonotonic)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers DigitalIntervalSeries::monotonic_append
void BM_DigitalInterval_AddMonotonic(benchmark::State & state) {
    auto const n = state.range(0);
    for (auto _: state) {
        OwningDigitalIntervalStorage storage;
        for (std::int64_t i = 0; i < n; ++i) {
            auto const start = i * 10;
            storage.addInterval(
                    TimeFrameInterval{TimeFrameIndex{start}, TimeFrameIndex{start + 5}},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        benchmark::DoNotOptimize(storage.size());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_DigitalInterval_AddMonotonic)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::monotonic_append
void BM_PointData_AddMonotonic(benchmark::State & state) {
    auto const n = state.range(0);
    for (auto _: state) {
        // Attach an EntityRegistry so every entry gets a unique EntityId,
        // matching real DataManager usage (without it, all entries collide on
        // EntityId(0) and hide _entity_to_index map growth).
        EntityRegistry registry;
        PointData points;
        points.setIdentityContext("bench_points", &registry);
        for (std::int64_t i = 0; i < n; ++i) {
            points.addAtTime(
                    TimeFrameIndex{i},
                    Point2D<float>{static_cast<float>(i), 0.0f},
                    NotifyObservers::No);
        }
        benchmark::DoNotOptimize(points.getTotalEntryCount());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_PointData_AddMonotonic)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers AnalogTimeSeries::steady_query
void BM_AnalogTimeSeries_SpanSum(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    std::vector<float> values(n, 1.25f);
    AnalogTimeSeries ats(std::move(values), n);

    for (auto _: state) {
        auto const span = ats.getAnalogTimeSeries();
        float acc = 0.0f;
        for (float v: span) {
            acc += v;
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_AnalogTimeSeries_SpanSum)
        ->RangeMultiplier(4)
        ->Range(256, 65536)
        ->Complexity();

// @covers ObserverData::notify_fanout
void BM_ObserverData_NotifyFanOut(benchmark::State & state) {
    auto const n = state.range(0);
    ObserverData subject;
    std::int64_t hits = 0;
    for (std::int64_t i = 0; i < n; ++i) {
        subject.addObserver([&hits]() { ++hits; });
    }

    for (auto _: state) {
        subject.notifyObservers();
        benchmark::DoNotOptimize(hits);
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_ObserverData_NotifyFanOut)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

}// namespace

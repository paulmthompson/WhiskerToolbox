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
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "AnalogTimeSeries/storage/RaggedAnalogStorage.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalEventStorage.hpp"
#include "DigitalTimeSeries/storage/OwningDigitalIntervalStorage.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <benchmark/benchmark.h>

#include <cstdint>
#include <unordered_set>
#include <utility>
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
        ->Range(256, 65536)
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
    AnalogTimeSeries const ats(std::move(values), n);

    for (auto _: state) {
        auto const span = ats.getAnalogTimeSeries();
        float acc = 0.0f;
        for (float const v: span) {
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

// @covers DigitalEventSeries::steady_query
void BM_DigitalEvent_ViewInRange(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    std::vector<int> times(n + 32);
    for (std::size_t i = 0; i < times.size(); ++i) {
        times[i] = static_cast<int>(i);
    }
    auto tf = std::make_shared<TimeFrame>(std::move(times));

    EntityRegistry registry;
    DigitalEventSeries events;
    events.setTimeFrame(tf);
    events.setIdentityContext("bench_events", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i)});
    }

    for (auto _: state) {
        std::int64_t acc = 0;
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = TimeFrameIndex{static_cast<std::int64_t>(i)};
            auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i + 4)};
            for (auto const & ev: events.viewInRange(start, stop, *tf)) {
                acc += ev.time().getValue();
            }
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_DigitalEvent_ViewInRange)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers DigitalIntervalSeries::steady_query
void BM_DigitalInterval_ViewInRange(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    std::vector<int> times(n * 10 + 32);
    for (std::size_t i = 0; i < times.size(); ++i) {
        times[i] = static_cast<int>(i);
    }
    auto tf = std::make_shared<TimeFrame>(std::move(times));

    std::vector<TimeFrameInterval> ivs;
    ivs.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        auto const start = static_cast<std::int64_t>(i * 10);
        ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 5});
    }

    EntityRegistry registry;
    DigitalIntervalSeries intervals(ivs);
    intervals.setTimeFrame(tf);
    intervals.setIdentityContext("bench_intervals", &registry);

    for (auto _: state) {
        std::int64_t acc = 0;
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = TimeFrameIndex{static_cast<std::int64_t>(i * 10)};
            auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i * 10 + 15)};
            for (auto const & iv: intervals.viewInRange(start, stop, *tf)) {
                acc += iv.time().getValue();
            }
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_DigitalInterval_ViewInRange)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedAnalogStorage::steady_query
void BM_RaggedAnalog_QueryByTime(benchmark::State & state) {
    auto const n = state.range(0);
    OwningRaggedAnalogStorage storage;
    for (std::int64_t i = 0; i < n; ++i) {
        storage.append(TimeFrameIndex{i}, static_cast<float>(i));
    }

    for (auto _: state) {
        float acc = 0.0f;
        for (std::int64_t i = 0; i < n; ++i) {
            for (float const v: storage.getValuesAtTime(TimeFrameIndex{i})) {
                acc += v;
            }
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedAnalog_QueryByTime)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedAnalogTimeSeries::monotonic_append
void BM_RaggedAnalogTimeSeries_AppendMonotonic(benchmark::State & state) {
    auto const n = state.range(0);
    std::vector<float> const batch{1.0f, 2.0f};
    for (auto _: state) {
        RaggedAnalogTimeSeries ragged;
        for (std::int64_t i = 0; i < n; ++i) {
            ragged.appendAtTime(TimeFrameIndex{i}, batch, NotifyObservers::No);
        }
        benchmark::DoNotOptimize(ragged.getTotalValueCount());
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedAnalogTimeSeries_AppendMonotonic)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedAnalogTimeSeries::steady_query
void BM_RaggedAnalogTimeSeries_GetDataAtTime(benchmark::State & state) {
    auto const n = state.range(0);
    RaggedAnalogTimeSeries ragged;
    std::vector<float> const batch{1.0f, 2.5f};
    for (std::int64_t i = 0; i < n; ++i) {
        ragged.appendAtTime(TimeFrameIndex{i}, batch, NotifyObservers::No);
    }

    for (auto _: state) {
        float acc = 0.0f;
        for (std::int64_t i = 0; i < n; ++i) {
            for (float const v: ragged.getDataAtTime(TimeFrameIndex{i})) {
                acc += v;
            }
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(n);
}
BENCHMARK(BM_RaggedAnalogTimeSeries_GetDataAtTime)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers AnalogTimeSeries::range_query
void BM_AnalogTimeSeries_RangeQuery(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    std::vector<float> values(n, 1.25f);
    std::vector<TimeFrameIndex> times;
    times.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        times.emplace_back(static_cast<std::int64_t>(i * 3 + (i % 2)));
    }
    AnalogTimeSeries const ats(std::move(values), std::move(times));

    for (auto _: state) {
        float acc = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = TimeFrameIndex{static_cast<std::int64_t>(i * 3)};
            auto const stop = TimeFrameIndex{static_cast<std::int64_t>(i * 3 + 9)};
            for (float const v: ats.getDataInTimeFrameIndexRange(start, stop)) {
                acc += v;
            }
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_AnalogTimeSeries_RangeQuery)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::bulk_move_construct
void BM_RaggedTimeSeries_BulkMoveConstruct(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    constexpr std::size_t kPointsPerLine = 16;

    for (auto _: state) {
        state.PauseTiming();
        std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
        raw_lines.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
            raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)));
        }
        state.ResumeTiming();

        LineData const lines(std::move(raw_lines));
        benchmark::DoNotOptimize(lines.getTotalEntryCount());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_RaggedTimeSeries_BulkMoveConstruct)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::bulk_remove
void BM_RaggedTimeSeries_BulkRemove(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    std::unordered_set<EntityId> to_remove;
    to_remove.reserve(n / 2);
    for (std::size_t i = 0; i < n; i += 2) {
        to_remove.insert(EntityId{static_cast<std::uint64_t>(i + 1)});
    }

    for (auto _: state) {
        state.PauseTiming();
        OwningRaggedStorage<Point2D<float>> storage;
        storage.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            storage.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{static_cast<float>(i), 0.0f},
                    EntityId{static_cast<std::uint64_t>(i + 1)});
        }
        state.ResumeTiming();

        auto const removed = storage.removeByEntityIds(to_remove);
        benchmark::DoNotOptimize(removed);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_RaggedTimeSeries_BulkRemove)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::bulk_transfer
void BM_RaggedTimeSeries_BulkTransfer(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    constexpr std::size_t kPointsPerLine = 16;

    for (auto _: state) {
        state.PauseTiming();
        EntityRegistry registry;
        LineData source;
        source.setIdentityContext("bench_src_lines", &registry);
        LineData target;
        target.setIdentityContext("bench_dst_lines", &registry);

        for (std::size_t i = 0; i < n; ++i) {
            std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
            source.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)), NotifyObservers::No);
        }

        std::unordered_set<EntityId> to_move;
        to_move.reserve(n / 2);
        std::size_t idx = 0;
        for (auto const elem: source.elements()) {
            if ((idx++ % 2) == 0) {
                to_move.insert(elem.id());
            }
        }
        state.ResumeTiming();

        auto const moved = source.moveByEntityIds(target, to_move, NotifyObservers::No);
        benchmark::DoNotOptimize(moved);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_RaggedTimeSeries_BulkTransfer)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

// @covers RaggedTimeSeries::flat_iteration
void BM_RaggedTimeSeries_FlatIteration(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    constexpr std::size_t kPointsPerLine = 100;

    EntityRegistry registry;
    LineData lines;
    lines.setIdentityContext("bench_flat_iter_lines", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
        lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)), NotifyObservers::No);
    }

    for (auto _: state) {
        float acc = 0.0f;
        for (auto const elem: lines.elements()) {
            acc += elem.data().begin()->x;
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_RaggedTimeSeries_FlatIteration)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers RaggedTimeSeries::rebuild_entity_ids
void BM_RaggedTimeSeries_RebuildEntityIds(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    constexpr std::size_t kPointsPerLine = 16;

    std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
    raw_lines.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
        raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)));
    }
    LineData lines(std::move(raw_lines));

    for (auto _: state) {
        state.PauseTiming();
        EntityRegistry registry;
        lines.setIdentityContext("bench_rebuild_scaling", &registry);
        state.ResumeTiming();

        lines.rebuildAllEntityIds();
        benchmark::DoNotOptimize(lines.getTotalEntryCount());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_RaggedTimeSeries_RebuildEntityIds)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

// @covers TensorData::monotonic_append
void BM_TensorData_UpsertRows(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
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

    for (auto _: state) {
        TensorData tensor;
        tensor.upsertRows(frame_rows, tf);
        benchmark::DoNotOptimize(tensor.numRows());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_TensorData_UpsertRows)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

// @covers TensorData::steady_query
void BM_TensorData_GetColumn(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    constexpr std::size_t kCols = 4;
    std::vector<float> const flat(n * kCols, 1.25f);
    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(n);
    auto const tensor = TensorData::createTimeSeries2D(flat, n, kCols, time_storage, nullptr);

    for (auto _: state) {
        auto col = tensor.getColumn(1);
        benchmark::DoNotOptimize(col.data());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_TensorData_GetColumn)
        ->RangeMultiplier(4)
        ->Range(256, 65536)
        ->Complexity();

// @covers TimeFrame::steady_query
void BM_TimeFrame_GetIndexAtTime(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    std::vector<int> times(n);
    for (std::size_t i = 0; i < n; ++i) {
        times[i] = static_cast<int>(i * 2);
    }
    TimeFrame const tf(times);

    for (auto _: state) {
        std::int64_t acc = 0;
        for (std::size_t i = 0; i < n; ++i) {
            acc += tf.getIndexAtTime(ClockTicks{static_cast<int>(i * 2 + 1)}).getValue();
        }
        benchmark::DoNotOptimize(acc);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_TimeFrame_GetIndexAtTime)
        ->RangeMultiplier(4)
        ->Range(64, 16384)
        ->Complexity();

}// namespace

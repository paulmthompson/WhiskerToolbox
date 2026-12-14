/**
 * @file IOScaling.benchmark.cpp
 * @brief Fast Google Benchmark asymptotic complexity suite for Binary and CSV IO loaders & savers.
 *
 * Generates synthetic files in temporary directories (cleaned up via RAII) and
 * benchmarks pure save or pure load scaling across N so accidental O(N) -> O(N^2)
 * regressions in parsing, string formatting, or container population are caught.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "IO/formats/Binary/analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Event_Series_Binary.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary.hpp"
#include "IO/formats/CSV/analogtimeseries/Analog_Time_Series_CSV.hpp"
#include "IO/formats/CSV/digitaltimeseries/Digital_Event_Series_CSV.hpp"
#include "IO/formats/CSV/digitaltimeseries/Digital_Interval_Series_CSV.hpp"
#include "IO/formats/CSV/lines/Line_Data_CSV.hpp"
#include "IO/formats/CSV/mask/Mask_Data_CSV.hpp"
#include "IO/formats/CSV/points/Point_Data_CSV.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <benchmark/benchmark.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

class ScopedTempDir {
public:
    ScopedTempDir() {
        static std::atomic<std::uint64_t> counter{0};
        auto const id = counter.fetch_add(1, std::memory_order_relaxed);
        _dir = std::filesystem::temp_directory_path() /
               ("wt_bench_io_scaling_" + std::to_string(id));
        std::filesystem::create_directories(_dir);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(_dir, ec);
    }

    ScopedTempDir(ScopedTempDir const &) = delete;
    ScopedTempDir & operator=(ScopedTempDir const &) = delete;

    [[nodiscard]] std::string file(std::string const & name) const {
        return (_dir / name).string();
    }

private:
    std::filesystem::path _dir;
};

// =============================================================================
// 1. Binary AnalogTimeSeries Load
// =============================================================================

// @covers IO::Binary::AnalogTimeSeries::load
void BM_IO_BinaryAnalog_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("analog.bin");

    {
        std::vector<std::int16_t> raw(n);
        for (std::size_t i = 0; i < n; ++i) {
            raw[i] = static_cast<std::int16_t>((i * 17) % 1024 - 512);
        }
        std::ofstream out(filepath, std::ios::binary);
        out.write(reinterpret_cast<char const *>(raw.data()),
                  static_cast<std::streamsize>(raw.size() * sizeof(std::int16_t)));
    }

    BinaryAnalogLoadFormat fmt{};
    fmt.binary_data_type = BinaryAnalogDataType::int16;
    fmt.num_channels = parameter_schema::PositiveInt{1};

    for (auto _: state) {
        auto channels = load(filepath, fmt);
        benchmark::DoNotOptimize(channels.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_BinaryAnalog_Load)
        ->RangeMultiplier(4)
        ->Range(1024, 262144)
        ->Complexity();

// =============================================================================
// 2. CSV AnalogTimeSeries Save & Load
// =============================================================================

// @covers IO::CSV::AnalogTimeSeries::save
void BM_IO_CSVAnalog_Save(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("analog_save.csv");

    std::vector<float> values(n);
    for (std::size_t i = 0; i < n; ++i) {
        values[i] = static_cast<float>(i) * 0.25f;
    }
    AnalogTimeSeries const ats(std::move(values), n);
    CSVAnalogSaveFormat const fmt{};

    for (auto _: state) {
        bool const ok = save(filepath, &ats, fmt);
        benchmark::DoNotOptimize(ok);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVAnalog_Save)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// @covers IO::CSV::AnalogTimeSeries::load
void BM_IO_CSVAnalog_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("analog_load.csv");

    {
        std::vector<float> values(n);
        for (std::size_t i = 0; i < n; ++i) {
            values[i] = static_cast<float>(i) * 0.25f;
        }
        AnalogTimeSeries const ats(std::move(values), n);
        (void) save(filepath, &ats, CSVAnalogSaveFormat{});
    }

    CSVAnalogLoadFormat fmt{};
    fmt.has_header = true;
    fmt.single_column_format = false;

    for (auto _: state) {
        auto loaded = load(filepath, fmt);
        benchmark::DoNotOptimize(loaded->getNumSamples());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVAnalog_Load)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// =============================================================================
// 3. CSV PointData Save & Load
// =============================================================================

// @covers IO::CSV::PointData::save
void BM_IO_CSVPoint_Save(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("points_save.csv");

    EntityRegistry registry;
    PointData points;
    points.setIdentityContext("bench_points", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        points.addAtTime(
                TimeFrameIndex{static_cast<std::int64_t>(i)},
                Point2D<float>{static_cast<float>(i) * 0.5f, static_cast<float>(i) * 0.25f},
                NotifyObservers::No);
    }
    CSVPointSaveFormat fmt{};
    fmt.has_header = false;

    for (auto _: state) {
        bool const ok = save(filepath, &points, fmt);
        benchmark::DoNotOptimize(ok);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVPoint_Save)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// @covers IO::CSV::PointData::load
void BM_IO_CSVPoint_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("points_load.csv");

    {
        EntityRegistry registry;
        PointData points;
        points.setIdentityContext("bench_points", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            points.addAtTime(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{static_cast<float>(i) * 0.5f, static_cast<float>(i) * 0.25f},
                    NotifyObservers::No);
        }
        CSVPointSaveFormat save_fmt{};
        save_fmt.has_header = false;
        (void) save(filepath, &points, save_fmt);
    }

    CSVPointLoadFormat fmt{};
    fmt.delimiter = parameter_schema::ColumnDelimiter{","};

    for (auto _: state) {
        auto loaded = load(filepath, fmt);
        benchmark::DoNotOptimize(loaded.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVPoint_Load)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// =============================================================================
// 4. CSV LineData & MaskData (RLE) Save & Load
// =============================================================================

// @covers IO::CSV::LineData::save
void BM_IO_CSVLine_Save(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("lines_save.csv");

    EntityRegistry registry;
    LineData lines;
    lines.setIdentityContext("bench_lines", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        auto const y = static_cast<float>(i);
        Line2D line({Point2D<float>{0.0f, y},
                     Point2D<float>{2.5f, y + 1.0f},
                     Point2D<float>{5.0f, y + 0.5f},
                     Point2D<float>{7.5f, y + 1.5f},
                     Point2D<float>{10.0f, y}});
        lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, std::move(line), NotifyObservers::No);
    }
    CSVSingleFileLineSaveFormat const fmt{};

    for (auto _: state) {
        bool const ok = save(filepath, &lines, fmt);
        benchmark::DoNotOptimize(ok);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVLine_Save)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

// @covers IO::CSV::LineData::load
void BM_IO_CSVLine_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("lines_load.csv");

    {
        EntityRegistry registry;
        LineData lines;
        lines.setIdentityContext("bench_lines", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            auto const y = static_cast<float>(i);
            Line2D line({Point2D<float>{0.0f, y},
                         Point2D<float>{2.5f, y + 1.0f},
                         Point2D<float>{5.0f, y + 0.5f},
                         Point2D<float>{7.5f, y + 1.5f},
                         Point2D<float>{10.0f, y}});
            lines.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, std::move(line), NotifyObservers::No);
        }
        (void) save(filepath, &lines, CSVSingleFileLineSaveFormat{});
    }

    CSVSingleFileLineLoadFormat const fmt{};
    for (auto _: state) {
        auto loaded = load(filepath, fmt);
        benchmark::DoNotOptimize(loaded.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVLine_Load)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

// @covers IO::CSV::MaskData::save
void BM_IO_CSVMaskRLE_Save(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("masks_save.csv");

    EntityRegistry registry;
    MaskData masks;
    masks.setIdentityContext("bench_masks", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        std::vector<Point2D<uint32_t>> pts;
        pts.reserve(20);
        for (uint32_t y = 0; y < 4; ++y) {
            for (uint32_t x = 10; x < 15; ++x) {
                pts.emplace_back(x, y);
            }
        }
        masks.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, Mask2D(std::move(pts)), NotifyObservers::No);
    }
    CSVMaskRLESaveFormat const fmt{};

    for (auto _: state) {
        bool const ok = save(filepath, &masks, fmt);
        benchmark::DoNotOptimize(ok);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVMaskRLE_Save)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

// @covers IO::CSV::MaskData::load
void BM_IO_CSVMaskRLE_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("masks_load.csv");

    {
        EntityRegistry registry;
        MaskData masks;
        masks.setIdentityContext("bench_masks", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            std::vector<Point2D<uint32_t>> pts;
            pts.reserve(20);
            for (uint32_t y = 0; y < 4; ++y) {
                for (uint32_t x = 10; x < 15; ++x) {
                    pts.emplace_back(x, y);
                }
            }
            masks.addAtTime(TimeFrameIndex{static_cast<std::int64_t>(i)}, Mask2D(std::move(pts)), NotifyObservers::No);
        }
        (void) save(filepath, &masks, CSVMaskRLESaveFormat{});
    }

    CSVMaskRLELoadFormat const fmt{};
    for (auto _: state) {
        auto loaded = load(filepath, fmt);
        benchmark::DoNotOptimize(loaded.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVMaskRLE_Load)
        ->RangeMultiplier(4)
        ->Range(64, 4096)
        ->Complexity();

// =============================================================================
// 5. CSV DigitalEventSeries & DigitalIntervalSeries Load
// =============================================================================

// @covers IO::CSV::DigitalEventSeries::load
void BM_IO_CSVEvent_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("events_load.csv");

    {
        EntityRegistry registry;
        DigitalEventSeries events;
        events.setIdentityContext("bench_events", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i * 10)});
        }
        (void) save(filepath, &events, CSVEventSaveFormat{});
    }

    CSVEventLoadFormat fmt{};
    fmt.has_header = true;
    for (auto _: state) {
        auto loaded = load(filepath, fmt);
        benchmark::DoNotOptimize(loaded.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVEvent_Load)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// @covers IO::CSV::DigitalIntervalSeries::load
void BM_IO_CSVInterval_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("intervals_load.csv");

    {
        EntityRegistry registry;
        std::vector<TimeFrameInterval> ivs;
        ivs.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = static_cast<std::int64_t>(i * 20);
            ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 10});
        }
        DigitalIntervalSeries intervals(ivs);
        intervals.setIdentityContext("bench_intervals", &registry);
        (void) save(filepath, &intervals, CSVIntervalSaveFormat{});
    }

    CSVIntervalLoadFormat fmt{};
    fmt.has_header = true;
    for (auto _: state) {
        auto loaded = load(filepath, fmt);
        benchmark::DoNotOptimize(loaded.size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVInterval_Load)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// @covers IO::CSV::DigitalEventSeries::save
void BM_IO_CSVEvent_Save(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("events_save.csv");

    EntityRegistry registry;
    DigitalEventSeries events;
    events.setIdentityContext("bench_events", &registry);
    for (std::size_t i = 0; i < n; ++i) {
        events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i * 10)});
    }

    CSVEventSaveFormat const fmt{};
    for (auto _: state) {
        bool const ok = save(filepath, &events, fmt);
        benchmark::DoNotOptimize(ok);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVEvent_Save)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// @covers IO::CSV::DigitalIntervalSeries::save
void BM_IO_CSVInterval_Save(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("intervals_save.csv");

    EntityRegistry registry;
    std::vector<TimeFrameInterval> ivs;
    ivs.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        auto const start = static_cast<std::int64_t>(i * 20);
        ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 10});
    }
    DigitalIntervalSeries intervals(ivs);
    intervals.setIdentityContext("bench_intervals", &registry);

    CSVIntervalSaveFormat const fmt{};
    for (auto _: state) {
        bool const ok = save(filepath, &intervals, fmt);
        benchmark::DoNotOptimize(ok);
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_CSVInterval_Save)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// =============================================================================
// 6. Binary DigitalEventSeries & DigitalIntervalSeries Load
// =============================================================================

// @covers IO::Binary::DigitalEventSeries::load
void BM_IO_BinaryEvent_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("events_load.bin");

    {
        std::vector<std::uint16_t> words(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            words[i] = static_cast<std::uint16_t>((i / 2) % 2);
        }
        std::ofstream out(filepath, std::ios::binary);
        out.write(reinterpret_cast<char const *>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(std::uint16_t)));
    }

    BinaryDigitalLoadFormat const fmt{};
    for (auto _: state) {
        auto loaded = loadIntoDigitalEventSeries(filepath, fmt);
        benchmark::DoNotOptimize(loaded->size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_BinaryEvent_Load)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

// @covers IO::Binary::DigitalIntervalSeries::load
void BM_IO_BinaryInterval_Load(benchmark::State & state) {
    auto const n = static_cast<std::size_t>(state.range(0));
    ScopedTempDir const tmp;
    auto const filepath = tmp.file("intervals_load.bin");

    {
        std::vector<std::uint16_t> words(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            words[i] = static_cast<std::uint16_t>((i / 2) % 2);
        }
        std::ofstream out(filepath, std::ios::binary);
        out.write(reinterpret_cast<char const *>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(std::uint16_t)));
    }

    BinaryDigitalLoadFormat const fmt{};
    for (auto _: state) {
        auto loaded = loadIntoDigitalIntervalSeries(filepath, fmt);
        benchmark::DoNotOptimize(loaded->size());
    }
    state.SetComplexityN(state.range(0));
}
BENCHMARK(BM_IO_BinaryInterval_Load)
        ->RangeMultiplier(4)
        ->Range(256, 16384)
        ->Complexity();

}// namespace

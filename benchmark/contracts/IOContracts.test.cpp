/**
 * @file IOContracts.test.cpp
 * @brief Strictly deterministic allocation complexity contracts for Binary and CSV IO loaders & savers.
 *
 * Uses synthetic temporary files in std::filesystem::temp_directory_path()
 * cleaned up automatically via RAII. Zero wall-clock timing assertions — catches
 * quadratic buffer growth, per-row reallocation explosions, and unintended copies
 * during file save and load.
 */

#include "PerfContracts.gen.hpp"
#include "common/AllocationCounter.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "IO/formats/Binary/analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Event_Series_Binary.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary.hpp"
#include "IO/formats/CSV/CSVLoader.hpp"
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

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using wt_benchmark::kAllocationCountingSupported;
using wt_benchmark::measureAllocations;

namespace pc = wt_benchmark::perf_contracts;

namespace {

class ScopedTempDir {
public:
    ScopedTempDir() {
        static std::atomic<std::uint64_t> counter{0};
        auto const id = counter.fetch_add(1, std::memory_order_relaxed);
        _dir = std::filesystem::temp_directory_path() /
               ("wt_bench_io_contracts_" + std::to_string(id));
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

void writeSyntheticInt16Binary(std::string const & filepath, std::size_t num_samples) {
    std::vector<std::int16_t> raw(num_samples);
    for (std::size_t i = 0; i < num_samples; ++i) {
        raw[i] = static_cast<std::int16_t>((i * 17) % 1024 - 512);
    }
    std::ofstream out(filepath, std::ios::binary);
    out.write(reinterpret_cast<char const *>(raw.data()),
              static_cast<std::streamsize>(raw.size() * sizeof(std::int16_t)));
}

}// namespace

// =============================================================================
// 1. Binary AnalogTimeSeries Load
// =============================================================================

// @covers IO::Binary::AnalogTimeSeries::load
TEST_CASE("IO Binary AnalogTimeSeries::load allocates O(N) bytes",
          "[contracts][IO][Binary]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto const path_small = tmp.file("analog_10k.bin");
    auto const path_large = tmp.file("analog_100k.bin");
    writeSyntheticInt16Binary(path_small, 10'000);
    writeSyntheticInt16Binary(path_large, 100'000);

    BinaryAnalogLoadFormat fmt;
    fmt.binary_data_type = BinaryAnalogDataType::int16;
    fmt.num_channels = parameter_schema::PositiveInt{1};

    auto const small = measureAllocations([&] { return load(path_small, fmt); });
    auto const large = measureAllocations([&] { return load(path_large, fmt); });

    double const bytes_ratio =
            static_cast<double>(large.bytes_allocated) / static_cast<double>(small.bytes_allocated);
    INFO("N=10k  -> allocs=" << small.alloc_count << ", bytes=" << small.bytes_allocated);
    INFO("N=100k -> allocs=" << large.alloc_count << ", bytes=" << large.bytes_allocated);
    INFO("bytes_ratio=" << bytes_ratio << ", bytes_per_sample=" << (static_cast<double>(large.bytes_allocated) / 100'000.0));

    CHECK(bytes_ratio <= pc::IO_Binary_AnalogTimeSeries_load::max_bytes_ratio);
    // Theoretical minimum is ~6 bytes/sample (2 B int16 read buffer + 4 B float output).
    // Ceiling sourced directly from @perf_alloc on IO::Binary::AnalogTimeSeries::load.
    CHECK(large.bytes_allocated <= 100'000 * pc::IO_Binary_AnalogTimeSeries_load::max_bytes_per_elem);
}

// =============================================================================
// 2. CSV AnalogTimeSeries Save & Load
// =============================================================================

// @covers IO::CSV::AnalogTimeSeries::save
TEST_CASE("IO CSV AnalogTimeSeries::save allocates O(N) bytes",
          "[contracts][IO][CSV]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_analog = [](std::size_t n) {
        std::vector<float> values(n);
        for (std::size_t i = 0; i < n; ++i) {
            values[i] = static_cast<float>(i) * 0.25f;
        }
        return AnalogTimeSeries(std::move(values), n);
    };

    auto const ats_small = make_analog(500);
    auto const ats_large = make_analog(5000);
    auto const path_small = tmp.file("analog_save_500.csv");
    auto const path_large = tmp.file("analog_save_5000.csv");

    CSVAnalogSaveFormat const save_fmt{};
    auto const save_small = measureAllocations([&] { return save(path_small, &ats_small, save_fmt); });
    auto const save_large = measureAllocations([&] { return save(path_large, &ats_large, save_fmt); });

    double const save_ratio =
            static_cast<double>(save_large.bytes_allocated) / static_cast<double>(save_small.bytes_allocated);

    INFO("save: small=" << save_small.bytes_allocated << ", large=" << save_large.bytes_allocated
                        << ", ratio=" << save_ratio);

    CHECK(save_ratio <= pc::IO_CSV_AnalogTimeSeries_save::max_bytes_ratio);
}

// @covers IO::CSV::AnalogTimeSeries::load
TEST_CASE("IO CSV AnalogTimeSeries::load allocates O(N) bytes",
          "[contracts][IO][CSV]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_analog = [](std::size_t n) {
        std::vector<float> values(n);
        for (std::size_t i = 0; i < n; ++i) {
            values[i] = static_cast<float>(i) * 0.25f;
        }
        return AnalogTimeSeries(std::move(values), n);
    };

    auto const ats_small = make_analog(500);
    auto const ats_large = make_analog(5000);
    auto const path_small = tmp.file("analog_load_500.csv");
    auto const path_large = tmp.file("analog_load_5000.csv");

    CSVAnalogSaveFormat const save_fmt{};
    REQUIRE(save(path_small, &ats_small, save_fmt));
    REQUIRE(save(path_large, &ats_large, save_fmt));

    CSVAnalogLoadFormat load_fmt{};
    load_fmt.has_header = true;
    load_fmt.single_column_format = false;
    auto const load_small = measureAllocations([&] { return load(path_small, load_fmt); });
    auto const load_large = measureAllocations([&] { return load(path_large, load_fmt); });

    double const load_ratio =
            static_cast<double>(load_large.bytes_allocated) / static_cast<double>(load_small.bytes_allocated);

    INFO("load: small=" << load_small.bytes_allocated << ", large=" << load_large.bytes_allocated
                        << ", ratio=" << load_ratio
                        << ", large_allocs=" << load_large.alloc_count
                        << " (" << (static_cast<double>(load_large.alloc_count) / 5000.0) << " allocs/row, "
                        << (static_cast<double>(load_large.bytes_allocated) / 5000.0) << " bytes/row)");

    CHECK(load_ratio <= pc::IO_CSV_AnalogTimeSeries_load::max_bytes_ratio);
    // Tight constant-factor budget sourced directly from @perf_alloc on IO::CSV::AnalogTimeSeries::load:
    CHECK(load_large.alloc_count <= pc::IO_CSV_AnalogTimeSeries_load::max_allocs);
    CHECK(load_large.bytes_allocated <= 5000 * pc::IO_CSV_AnalogTimeSeries_load::max_bytes_per_elem);
}

// =============================================================================
// 3. CSV PointData Save & Load
// =============================================================================

// @covers IO::CSV::PointData::save
// @covers IO::CSV::PointData::load
TEST_CASE("IO CSV PointData save and load allocate O(N) bytes",
          "[contracts][IO][CSV]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_points = [](std::size_t n, EntityRegistry & registry) {
        PointData points;
        points.setIdentityContext("bench_points", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            points.addAtTime(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{static_cast<float>(i) * 0.5f, static_cast<float>(i) * 0.25f},
                    NotifyObservers::No);
        }
        return points;
    };

    EntityRegistry reg_small;
    EntityRegistry reg_large;
    auto const pts_small = make_points(500, reg_small);
    auto const pts_large = make_points(5000, reg_large);
    auto const path_small = tmp.file("points_500.csv");
    auto const path_large = tmp.file("points_5000.csv");

    CSVPointSaveFormat save_fmt{};
    save_fmt.has_header = false;
    auto const save_small = measureAllocations([&] { return save(path_small, &pts_small, save_fmt); });
    auto const save_large = measureAllocations([&] { return save(path_large, &pts_large, save_fmt); });

    CSVPointLoadFormat load_fmt{};
    load_fmt.delimiter = parameter_schema::ColumnDelimiter{","};
    auto const load_small = measureAllocations([&] { return load(path_small, load_fmt); });
    auto const load_large = measureAllocations([&] { return load(path_large, load_fmt); });

    double const save_ratio =
            static_cast<double>(save_large.bytes_allocated) / static_cast<double>(save_small.bytes_allocated);
    double const load_ratio =
            static_cast<double>(load_large.bytes_allocated) / static_cast<double>(load_small.bytes_allocated);

    INFO("save_ratio=" << save_ratio << ", load_ratio=" << load_ratio);
    CHECK(save_ratio <= pc::IO_CSV_PointData_save::max_bytes_ratio);
    CHECK(load_ratio <= pc::IO_CSV_PointData_load::max_bytes_ratio);
}

// =============================================================================
// 4. CSV LineData & MaskData (RLE) Save & Load
// =============================================================================

// @covers IO::CSV::LineData::save
// @covers IO::CSV::LineData::load
TEST_CASE("IO CSV LineData single-file save and load allocate O(N) bytes",
          "[contracts][IO][CSV]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_lines = [](std::size_t n, EntityRegistry & registry) {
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
        return lines;
    };

    EntityRegistry reg_small;
    EntityRegistry reg_large;
    auto const lines_small = make_lines(200, reg_small);
    auto const lines_large = make_lines(2000, reg_large);
    auto const path_small = tmp.file("lines_200.csv");
    auto const path_large = tmp.file("lines_2000.csv");

    CSVSingleFileLineSaveFormat const save_fmt{};
    auto const save_small = measureAllocations([&] { return save(path_small, &lines_small, save_fmt); });
    auto const save_large = measureAllocations([&] { return save(path_large, &lines_large, save_fmt); });

    CSVSingleFileLineLoadFormat const load_fmt{};
    auto const load_small = measureAllocations([&] { return load(path_small, load_fmt); });
    auto const load_large = measureAllocations([&] { return load(path_large, load_fmt); });

    double const save_ratio =
            static_cast<double>(save_large.bytes_allocated) / static_cast<double>(save_small.bytes_allocated);
    double const load_ratio =
            static_cast<double>(load_large.bytes_allocated) / static_cast<double>(load_small.bytes_allocated);

    INFO("save_ratio=" << save_ratio << ", load_ratio=" << load_ratio);
    CHECK(save_ratio <= pc::IO_CSV_LineData_save::max_bytes_ratio);
    CHECK(load_ratio <= pc::IO_CSV_LineData_load::max_bytes_ratio);
}

// @covers IO::CSV::MaskData::save
// @covers IO::CSV::MaskData::load
TEST_CASE("IO CSV MaskData RLE save and load allocate O(N) bytes",
          "[contracts][IO][CSV]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_masks = [](std::size_t n, EntityRegistry & registry) {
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
        return masks;
    };

    EntityRegistry reg_small;
    EntityRegistry reg_large;
    auto const masks_small = make_masks(200, reg_small);
    auto const masks_large = make_masks(2000, reg_large);
    auto const path_small = tmp.file("masks_200.csv");
    auto const path_large = tmp.file("masks_2000.csv");

    CSVMaskRLESaveFormat const save_fmt{};
    auto const save_small = measureAllocations([&] { return save(path_small, &masks_small, save_fmt); });
    auto const save_large = measureAllocations([&] { return save(path_large, &masks_large, save_fmt); });

    CSVMaskRLELoadFormat const load_fmt{};
    auto const load_small = measureAllocations([&] { return load(path_small, load_fmt); });
    auto const load_large = measureAllocations([&] { return load(path_large, load_fmt); });

    double const save_ratio =
            static_cast<double>(save_large.bytes_allocated) / static_cast<double>(save_small.bytes_allocated);
    double const load_ratio =
            static_cast<double>(load_large.bytes_allocated) / static_cast<double>(load_small.bytes_allocated);

    INFO("save_ratio=" << save_ratio << ", load_ratio=" << load_ratio);
    CHECK(save_ratio <= pc::IO_CSV_MaskData_save::max_bytes_ratio);
    CHECK(load_ratio <= pc::IO_CSV_MaskData_load::max_bytes_ratio);
}

// =============================================================================
// 5. CSV DigitalEventSeries & DigitalIntervalSeries Save & Load
// =============================================================================

// @covers IO::CSV::DigitalEventSeries::load
// @covers IO::CSV::DigitalIntervalSeries::load
TEST_CASE("IO CSV DigitalEventSeries and DigitalIntervalSeries load allocate O(N) bytes",
          "[contracts][IO][CSV]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;

    auto make_events = [](std::size_t n, EntityRegistry & registry) {
        DigitalEventSeries events;
        events.setIdentityContext("bench_events", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i * 10)});
        }
        return events;
    };

    EntityRegistry reg_ev_s;
    EntityRegistry reg_ev_l;
    auto const ev_small = make_events(500, reg_ev_s);
    auto const ev_large = make_events(5000, reg_ev_l);
    auto const ev_path_s = tmp.file("events_500.csv");
    auto const ev_path_l = tmp.file("events_5000.csv");
    REQUIRE(save(ev_path_s, &ev_small, CSVEventSaveFormat{}));
    REQUIRE(save(ev_path_l, &ev_large, CSVEventSaveFormat{}));

    CSVEventLoadFormat ev_load_fmt{};
    ev_load_fmt.has_header = true;
    auto const load_ev_s = measureAllocations([&] { return load(ev_path_s, ev_load_fmt); });
    auto const load_ev_l = measureAllocations([&] { return load(ev_path_l, ev_load_fmt); });
    double const ev_ratio =
            static_cast<double>(load_ev_l.bytes_allocated) / static_cast<double>(load_ev_s.bytes_allocated);
    INFO("event load_ratio=" << ev_ratio);
    CHECK(ev_ratio <= pc::IO_CSV_DigitalEventSeries_load::max_bytes_ratio);

    auto make_intervals = [](std::size_t n, EntityRegistry & registry) {
        std::vector<TimeFrameInterval> ivs;
        ivs.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = static_cast<std::int64_t>(i * 20);
            ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 10});
        }
        DigitalIntervalSeries series(ivs);
        series.setIdentityContext("bench_intervals", &registry);
        return series;
    };

    EntityRegistry reg_iv_s;
    EntityRegistry reg_iv_l;
    auto const iv_small = make_intervals(500, reg_iv_s);
    auto const iv_large = make_intervals(5000, reg_iv_l);
    auto const iv_path_s = tmp.file("intervals_500.csv");
    auto const iv_path_l = tmp.file("intervals_5000.csv");
    REQUIRE(save(iv_path_s, &iv_small, CSVIntervalSaveFormat{}));
    REQUIRE(save(iv_path_l, &iv_large, CSVIntervalSaveFormat{}));

    CSVIntervalLoadFormat iv_load_fmt{};
    iv_load_fmt.has_header = true;
    auto const load_iv_s = measureAllocations([&] { return load(iv_path_s, iv_load_fmt); });
    auto const load_iv_l = measureAllocations([&] { return load(iv_path_l, iv_load_fmt); });
    double const iv_ratio =
            static_cast<double>(load_iv_l.bytes_allocated) / static_cast<double>(load_iv_s.bytes_allocated);
    INFO("interval load_ratio=" << iv_ratio);
    CHECK(iv_ratio <= pc::IO_CSV_DigitalIntervalSeries_load::max_bytes_ratio);
}

// =============================================================================
// 6. End-to-End CSVLoader -> DataObject -> DataManager::setData Handoff
// =============================================================================

// @covers IO::CSV::PointData::load
TEST_CASE("End-to-end CSVLoader::load + DataManager::setData PointData allocation budget",
          "[contracts][IO][DataManager]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    constexpr std::size_t kRows = 5000;
    auto const filepath = tmp.file("e2e_points_5000.csv");

    {
        EntityRegistry reg;
        PointData points;
        points.setIdentityContext("seed", &reg);
        for (std::size_t i = 0; i < kRows; ++i) {
            points.addAtTime(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{static_cast<float>(i) * 0.5f, static_cast<float>(i) * 0.25f},
                    NotifyObservers::No);
        }
        CSVPointSaveFormat save_fmt{};
        save_fmt.has_header = false;
        REQUIRE(save(filepath, &points, save_fmt));
    }

    CSVLoader const loader;
    nlohmann::json const config = {{"delimiter", ","}};

    DataManager dm;
    auto const stats = measureAllocations([&] {
        auto result = loader.load(filepath, DM_DataType::Points, config);
        REQUIRE(result.success);
        auto ptr = std::get<std::shared_ptr<PointData>>(result.data);
        dm.setData("loaded_points", std::move(ptr), TimeKey("time"));
        return dm.getData<PointData>("loaded_points")->getTotalEntryCount();
    });

    double const allocs_per_point = static_cast<double>(stats.alloc_count) / static_cast<double>(kRows);
    double const bytes_per_point = static_cast<double>(stats.bytes_allocated) / static_cast<double>(kRows);
    INFO("N=" << kRows << " -> allocs=" << stats.alloc_count << " (" << allocs_per_point
              << " allocs/point), bytes=" << stats.bytes_allocated << " (" << bytes_per_point
              << " bytes/point)");

    // Ceiling sourced directly from @perf_alloc on IO::CSV::PointData::load.
    CHECK(allocs_per_point <= pc::IO_CSV_PointData_load::max_allocs_per_elem);
}

// =============================================================================
// 7. CSV DigitalEventSeries & DigitalIntervalSeries Save
// =============================================================================

// @covers IO::CSV::DigitalEventSeries::save
TEST_CASE("IO CSV DigitalEventSeries::save allocates O(N) bytes",
          "[contracts][IO][CSV][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_events = [](std::size_t n, EntityRegistry & registry) {
        DigitalEventSeries events;
        events.setIdentityContext("bench_events_save", &registry);
        for (std::size_t i = 0; i < n; ++i) {
            events.addEvent(TimeFrameIndex{static_cast<std::int64_t>(i * 10)});
        }
        return events;
    };

    EntityRegistry reg_s;
    EntityRegistry reg_l;
    auto const ev_s = make_events(500, reg_s);
    auto const ev_l = make_events(5000, reg_l);
    auto const path_s = tmp.file("events_save_500.csv");
    auto const path_l = tmp.file("events_save_5000.csv");

    auto const stats_s = measureAllocations([&] { return save(path_s, &ev_s, CSVEventSaveFormat{}); });
    auto const stats_l = measureAllocations([&] { return save(path_l, &ev_l, CSVEventSaveFormat{}); });

    double const ratio = (stats_s.bytes_allocated > 0)
                                 ? static_cast<double>(stats_l.bytes_allocated) /
                                           static_cast<double>(stats_s.bytes_allocated)
                                 : 0.0;
    INFO("small=" << stats_s.bytes_allocated << " B (" << stats_s.alloc_count << " allocs), "
                  << "large=" << stats_l.bytes_allocated << " B (" << stats_l.alloc_count << " allocs), "
                  << "ratio=" << ratio);
    CHECK(ratio <= pc::IO_CSV_DigitalEventSeries_save::max_bytes_ratio);
}

// @covers IO::CSV::DigitalIntervalSeries::save
TEST_CASE("IO CSV DigitalIntervalSeries::save allocates O(N) bytes",
          "[contracts][IO][CSV][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto make_intervals = [](std::size_t n, EntityRegistry & registry) {
        std::vector<TimeFrameInterval> ivs;
        ivs.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            auto const start = static_cast<std::int64_t>(i * 20);
            ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + 10});
        }
        DigitalIntervalSeries series(ivs);
        series.setIdentityContext("bench_intervals_save", &registry);
        return series;
    };

    EntityRegistry reg_s;
    EntityRegistry reg_l;
    auto const iv_s = make_intervals(500, reg_s);
    auto const iv_l = make_intervals(5000, reg_l);
    auto const path_s = tmp.file("intervals_save_500.csv");
    auto const path_l = tmp.file("intervals_save_5000.csv");

    auto const stats_s = measureAllocations([&] { return save(path_s, &iv_s, CSVIntervalSaveFormat{}); });
    auto const stats_l = measureAllocations([&] { return save(path_l, &iv_l, CSVIntervalSaveFormat{}); });

    double const ratio = (stats_s.bytes_allocated > 0)
                                 ? static_cast<double>(stats_l.bytes_allocated) /
                                           static_cast<double>(stats_s.bytes_allocated)
                                 : 0.0;
    INFO("small=" << stats_s.bytes_allocated << " B (" << stats_s.alloc_count << " allocs), "
                  << "large=" << stats_l.bytes_allocated << " B (" << stats_l.alloc_count << " allocs), "
                  << "ratio=" << ratio);
    CHECK(ratio <= pc::IO_CSV_DigitalIntervalSeries_save::max_bytes_ratio);
}

// =============================================================================
// 8. Binary DigitalEventSeries & DigitalIntervalSeries Load
// =============================================================================

// @covers IO::Binary::DigitalEventSeries::load
TEST_CASE("IO Binary DigitalEventSeries::load allocates O(N) bytes",
          "[contracts][IO][Binary][DigitalEventSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto write_packed_binary = [](std::string const & path, std::size_t n_samples) {
        std::vector<std::uint16_t> words(n_samples, 0);
        for (std::size_t i = 0; i < n_samples; ++i) {
            words[i] = static_cast<std::uint16_t>((i / 2) % 2);
        }
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<char const *>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(std::uint16_t)));
    };

    auto const path_s = tmp.file("events_2000.bin");
    auto const path_l = tmp.file("events_20000.bin");
    write_packed_binary(path_s, 2000);
    write_packed_binary(path_l, 20000);

    BinaryDigitalLoadFormat fmt{};
    auto const stats_s = measureAllocations([&] { return loadIntoDigitalEventSeries(path_s, fmt); });
    auto const stats_l = measureAllocations([&] { return loadIntoDigitalEventSeries(path_l, fmt); });

    double const ratio =
            static_cast<double>(stats_l.bytes_allocated) / static_cast<double>(stats_s.bytes_allocated);
    INFO("small=" << stats_s.bytes_allocated << " B (" << stats_s.alloc_count << " allocs), "
                  << "large=" << stats_l.bytes_allocated << " B (" << stats_l.alloc_count << " allocs), "
                  << "ratio=" << ratio);
    CHECK(ratio <= pc::IO_Binary_DigitalEventSeries_load::max_bytes_ratio);
}

// @covers IO::Binary::DigitalIntervalSeries::load
TEST_CASE("IO Binary DigitalIntervalSeries::load allocates O(N) bytes",
          "[contracts][IO][Binary][DigitalIntervalSeries]") {
    if constexpr (!kAllocationCountingSupported) {
        SKIP("Allocation hooks disabled under AddressSanitizer");
    }

    ScopedTempDir const tmp;
    auto write_packed_binary = [](std::string const & path, std::size_t n_samples) {
        std::vector<std::uint16_t> words(n_samples, 0);
        for (std::size_t i = 0; i < n_samples; ++i) {
            words[i] = static_cast<std::uint16_t>((i / 2) % 2);
        }
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<char const *>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(std::uint16_t)));
    };

    auto const path_s = tmp.file("intervals_2000.bin");
    auto const path_l = tmp.file("intervals_20000.bin");
    write_packed_binary(path_s, 2000);
    write_packed_binary(path_l, 20000);

    BinaryDigitalLoadFormat fmt{};
    auto const stats_s = measureAllocations([&] { return loadIntoDigitalIntervalSeries(path_s, fmt); });
    auto const stats_l = measureAllocations([&] { return loadIntoDigitalIntervalSeries(path_l, fmt); });

    double const ratio =
            static_cast<double>(stats_l.bytes_allocated) / static_cast<double>(stats_s.bytes_allocated);
    INFO("small=" << stats_s.bytes_allocated << " B (" << stats_s.alloc_count << " allocs), "
                  << "large=" << stats_l.bytes_allocated << " B (" << stats_l.alloc_count << " allocs), "
                  << "ratio=" << ratio);
    CHECK(ratio <= pc::IO_Binary_DigitalIntervalSeries_load::max_bytes_ratio);
}

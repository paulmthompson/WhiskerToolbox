/**
 * @file fuzz_parquet_point_roundtrip.cpp
 * @brief Fuzz tests for Apache Parquet PointData round-trip (save -> load -> compare)
 *        and malformed input robustness.
 *
 * Verifies exact bitwise preservation of timestamps, multi-point-per-frame collections,
 * IEEE-754 float coordinates (including NaN, +/-inf, -0.0f, subnormals), and optional
 * EntityId columns across Snappy, Zstd, and Uncompressed codecs in float32/float64 modes.
 */

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

#include "IO/formats/Parquet/ParquetFormatLoader.hpp"
#include "IO/formats/Parquet/points/Point_Data_Parquet.hpp"
#include "Points/Point_Data.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

struct ScopedTempDir {
    std::filesystem::path path;

    explicit ScopedTempDir(char const * name)
        : path(std::filesystem::temp_directory_path() / name) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ParquetCompression codecFromIndex(int codec_index) {
    switch (codec_index) {
        case 0:
            return ParquetCompression::Snappy;
        case 1:
            return ParquetCompression::Zstd;
        default:
            return ParquetCompression::Uncompressed;
    }
}

std::shared_ptr<PointData> buildPointData(
        std::vector<int64_t> const & frame_indices,
        std::vector<float> const & x_coords,
        std::vector<float> const & y_coords,
        std::vector<int64_t> const & entity_ids,
        bool use_entity_ids) {
    auto points = std::make_shared<PointData>();
    auto const n = std::min({frame_indices.size(), x_coords.size(), y_coords.size()});
    for (std::size_t i = 0; i < n; ++i) {
        TimeFrameIndex const t(frame_indices[i]);
        Point2D<float> const pt{x_coords[i], y_coords[i]};
        if (use_entity_ids && i < entity_ids.size()) {
            points->addEntryAtTime(
                    t, pt, EntityId(static_cast<uint64_t>(entity_ids[i])), NotifyObservers::No);
        } else {
            points->addAtTime(t, pt, NotifyObservers::No);
        }
    }
    return points;
}

void assertFloatBitEqual(float expected, float actual, char const * label, int64_t time) {
    if (std::isnan(expected)) {
        EXPECT_TRUE(std::isnan(actual)) << "Expected NaN for " << label << " at time " << time;
    } else {
        EXPECT_EQ(std::bit_cast<uint32_t>(actual), std::bit_cast<uint32_t>(expected))
                << "Bitwise mismatch for " << label << " at time " << time
                << " (expected=" << expected << ", actual=" << actual << ")";
    }
}

void assertBitExactPointEquality(
        PointData const & original,
        PointData const & loaded,
        bool check_entity_ids) {
    struct FlatPoint {
        int64_t time;
        uint64_t entity_id;
        float x;
        float y;
    };

    auto flatten = [](PointData const & pd) {
        std::vector<FlatPoint> out;
        for (auto const elem: pd.elements()) {
            out.push_back(FlatPoint{
                    .time = elem.time().getValue(),
                    .entity_id = elem.id().id,
                    .x = elem.data().x,
                    .y = elem.data().y});
        }
        return out;
    };

    auto const orig_rows = flatten(original);
    auto const loaded_rows = flatten(loaded);

    ASSERT_EQ(loaded_rows.size(), orig_rows.size());
    for (std::size_t i = 0; i < orig_rows.size(); ++i) {
        EXPECT_EQ(loaded_rows[i].time, orig_rows[i].time) << "Time mismatch at row " << i;
        if (check_entity_ids) {
            EXPECT_EQ(loaded_rows[i].entity_id, orig_rows[i].entity_id)
                    << "EntityId mismatch at row " << i;
        }
        assertFloatBitEqual(orig_rows[i].x, loaded_rows[i].x, "X", orig_rows[i].time);
        assertFloatBitEqual(orig_rows[i].y, loaded_rows[i].y, "Y", orig_rows[i].time);
    }
}

/**
 * @brief Lossless round-trip fuzz test covering empty data, multi-point frames,
 *        full IEEE-754 floats, optional EntityId preservation, codecs, and float64.
 */
void FuzzParquetPointRoundTrip(
        std::vector<int64_t> const & frame_indices,
        std::vector<float> const & x_coords,
        std::vector<float> const & y_coords,
        std::vector<int64_t> const & entity_ids,
        bool include_entity_id,
        int codec_index,
        bool use_float64) {
    auto const point_data =
            buildPointData(frame_indices, x_coords, y_coords, entity_ids, include_entity_id);

    ScopedTempDir const tmp("whisker_fuzz_parquet_point");
    auto const filepath = (tmp.path / "fuzz_points.parquet").string();

    ParquetPointSaveFormat save_fmt;
    save_fmt.include_entity_id = include_entity_id;
    save_fmt.compression = codecFromIndex(codec_index);
    save_fmt.use_float64 = use_float64;

    std::string err;
    ASSERT_TRUE(save(filepath, point_data.get(), save_fmt, &err)) << err;

    ParquetPointLoadFormat load_fmt;
    if (include_entity_id) {
        load_fmt.entity_id_column = save_fmt.entity_id_column;
    }

    auto const loaded_data = load(filepath, load_fmt);
    ASSERT_NE(loaded_data, nullptr);

    assertBitExactPointEquality(*point_data, *loaded_data, include_entity_id);
}

FUZZ_TEST(ParquetPointRoundTripFuzz, FuzzParquetPointRoundTrip)
        .WithDomains(
                fuzztest::VectorOf(fuzztest::InRange<int64_t>(0, 10'000))
                        .WithMinSize(0)
                        .WithMaxSize(300),
                fuzztest::VectorOf(fuzztest::Arbitrary<float>())
                        .WithMinSize(0)
                        .WithMaxSize(300),
                fuzztest::VectorOf(fuzztest::Arbitrary<float>())
                        .WithMinSize(0)
                        .WithMaxSize(300),
                fuzztest::VectorOf(fuzztest::InRange<int64_t>(0, 1'000'000))
                        .WithMinSize(0)
                        .WithMaxSize(300),
                fuzztest::Arbitrary<bool>(),
                fuzztest::InRange(0, 2),
                fuzztest::Arbitrary<bool>());

/**
 * @brief Round-trip fuzz test with arbitrary distinct column names.
 */
void FuzzParquetPointCustomColumns(
        std::vector<int64_t> const & frame_indices,
        std::vector<float> const & x_coords,
        std::vector<float> const & y_coords,
        std::string const & time_column,
        std::string const & x_column,
        std::string const & y_column,
        std::string const & entity_id_column,
        bool include_entity_id,
        int codec_index) {
    if (time_column.empty() || x_column.empty() || y_column.empty()) {
        return;
    }
    if (include_entity_id && entity_id_column.empty()) {
        return;
    }

    std::unordered_set<std::string> names{time_column, x_column, y_column};
    std::size_t expected = 3;
    if (include_entity_id) {
        names.insert(entity_id_column);
        expected = 4;
    }
    if (names.size() != expected) {
        return;
    }

    std::vector<int64_t> entity_ids;
    auto const n = std::min({frame_indices.size(), x_coords.size(), y_coords.size()});
    entity_ids.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        entity_ids.push_back(static_cast<int64_t>(i + 1));
    }

    auto const point_data =
            buildPointData(frame_indices, x_coords, y_coords, entity_ids, include_entity_id);

    ScopedTempDir const tmp("whisker_fuzz_parquet_point_cols");
    auto const filepath = (tmp.path / "fuzz_points_cols.parquet").string();

    ParquetPointSaveFormat save_fmt;
    save_fmt.time_column = time_column;
    save_fmt.x_column = x_column;
    save_fmt.y_column = y_column;
    save_fmt.include_entity_id = include_entity_id;
    save_fmt.entity_id_column = entity_id_column;
    save_fmt.compression = codecFromIndex(codec_index);

    std::string err;
    ASSERT_TRUE(save(filepath, point_data.get(), save_fmt, &err)) << err;

    ParquetPointLoadFormat load_fmt;
    load_fmt.time_column = time_column;
    load_fmt.x_column = x_column;
    load_fmt.y_column = y_column;
    if (include_entity_id) {
        load_fmt.entity_id_column = entity_id_column;
    }

    auto const loaded_data = load(filepath, load_fmt);
    ASSERT_NE(loaded_data, nullptr);

    assertBitExactPointEquality(*point_data, *loaded_data, include_entity_id);
}

FUZZ_TEST(ParquetPointRoundTripFuzz, FuzzParquetPointCustomColumns)
        .WithDomains(
                fuzztest::VectorOf(fuzztest::InRange<int64_t>(0, 10'000))
                        .WithMinSize(0)
                        .WithMaxSize(150),
                fuzztest::VectorOf(fuzztest::Arbitrary<float>())
                        .WithMinSize(0)
                        .WithMaxSize(150),
                fuzztest::VectorOf(fuzztest::Arbitrary<float>())
                        .WithMinSize(0)
                        .WithMaxSize(150),
                fuzztest::PrintableAsciiString().WithMinSize(1).WithMaxSize(32),
                fuzztest::PrintableAsciiString().WithMinSize(1).WithMaxSize(32),
                fuzztest::PrintableAsciiString().WithMinSize(1).WithMaxSize(32),
                fuzztest::PrintableAsciiString().WithMinSize(1).WithMaxSize(32),
                fuzztest::Arbitrary<bool>(),
                fuzztest::InRange(0, 2));

/**
 * @brief Robustness fuzz test: arbitrary/corrupt bytes must never crash ParquetFormatLoader::load().
 */
void FuzzParquetPointGarbageInput(std::string const & raw_bytes) {
    ScopedTempDir const tmp("whisker_fuzz_parquet_point_garbage");
    auto const filepath = (tmp.path / "garbage.parquet").string();

    {
        std::ofstream ofs(filepath, std::ios::binary | std::ios::trunc);
        ofs.write(raw_bytes.data(), static_cast<std::streamsize>(raw_bytes.size()));
    }

    ParquetFormatLoader const loader;
    auto const res_default = loader.load(filepath, DM_DataType::Points, nlohmann::json::object());
    (void) res_default;
    auto const res_eid = loader.load(
            filepath, DM_DataType::Points, nlohmann::json{{"entity_id_column", "EntityID"}});
    (void) res_eid;
}

FUZZ_TEST(ParquetPointRoundTripFuzz, FuzzParquetPointGarbageInput)
        .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(4096));

}// namespace

/**
 * @file fuzz_parquet_analog_roundtrip.cpp
 * @brief Fuzz tests for Apache Parquet AnalogTimeSeries round-trip (save -> load -> compare)
 *        and malformed input robustness.
 *
 * Unlike CSV, Parquet is a lossless binary columnar format: every finite float,
 * signed zero, infinity, and NaN round-trips without decimal formatting loss
 * across Snappy, Zstd, and Uncompressed codecs in both float32 and float64 modes.
 */

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "IO/formats/Parquet/ParquetFormatLoader.hpp"
#include "IO/formats/Parquet/analogtimeseries/Analog_Time_Series_Parquet.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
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

std::shared_ptr<AnalogTimeSeries> buildAnalogSeries(
        std::vector<int64_t> const & time_indices,
        std::vector<float> const & values) {
    auto const n = std::min(time_indices.size(), values.size());
    if (n == 0) {
        return std::make_shared<AnalogTimeSeries>();
    }

    // Deduplicate and sort by timestamp (last value wins for duplicate times)
    std::map<int64_t, float> ordered;
    for (std::size_t i = 0; i < n; ++i) {
        ordered[time_indices[i]] = values[i];
    }

    std::vector<float> data_values;
    std::vector<TimeFrameIndex> time_values;
    data_values.reserve(ordered.size());
    time_values.reserve(ordered.size());
    for (auto const & [t, v]: ordered) {
        time_values.emplace_back(t);
        data_values.push_back(v);
    }

    return std::make_shared<AnalogTimeSeries>(std::move(data_values), std::move(time_values));
}

void assertBitExactAnalogEquality(
        AnalogTimeSeries const & original,
        AnalogTimeSeries const & loaded) {
    ASSERT_EQ(loaded.getNumSamples(), original.getNumSamples());

    auto orig_samples = original.getAllSamples();
    auto loaded_samples = loaded.getAllSamples();
    auto orig_it = orig_samples.begin();
    auto loaded_it = loaded_samples.begin();

    while (orig_it != orig_samples.end() && loaded_it != loaded_samples.end()) {
        auto const & orig = *orig_it;
        auto const & got = *loaded_it;

        EXPECT_EQ(got.time_frame_index.getValue(), orig.time_frame_index.getValue())
                << "Time mismatch";

        if (std::isnan(orig.value())) {
            EXPECT_TRUE(std::isnan(got.value()))
                    << "Expected NaN at time " << orig.time_frame_index.getValue();
        } else {
            EXPECT_EQ(std::bit_cast<uint32_t>(got.value()),
                      std::bit_cast<uint32_t>(orig.value()))
                    << "Bitwise float mismatch at time " << orig.time_frame_index.getValue()
                    << " (orig=" << orig.value() << ", loaded=" << got.value() << ")";
        }

        ++orig_it;
        ++loaded_it;
    }
}

/**
 * @brief Lossless round-trip fuzz test across arbitrary timestamps (including empty),
 *        full IEEE-754 float domain (NaN, +/-inf, -0.0f, subnormals), compression codecs,
 *        and float32 vs float64 storage.
 */
void FuzzParquetAnalogRoundTrip(
        std::vector<int64_t> const & time_indices,
        std::vector<float> const & values,
        int codec_index,
        bool use_float64) {
    auto const analog_data = buildAnalogSeries(time_indices, values);

    ScopedTempDir const tmp("whisker_fuzz_parquet_analog");
    auto const filepath = (tmp.path / "fuzz_analog.parquet").string();

    ParquetAnalogSaveFormat save_fmt;
    switch (codec_index) {
        case 0:
            save_fmt.compression = ParquetCompression::Snappy;
            break;
        case 1:
            save_fmt.compression = ParquetCompression::Zstd;
            break;
        default:
            save_fmt.compression = ParquetCompression::Uncompressed;
            break;
    }
    save_fmt.use_float64 = use_float64;

    std::string err;
    ASSERT_TRUE(save(filepath, analog_data.get(), save_fmt, &err)) << err;

    auto const loaded_data = load(filepath, ParquetAnalogLoadFormat{});
    ASSERT_NE(loaded_data, nullptr);

    assertBitExactAnalogEquality(*analog_data, *loaded_data);
}

FUZZ_TEST(ParquetAnalogRoundTripFuzz, FuzzParquetAnalogRoundTrip)
        .WithDomains(
                fuzztest::VectorOf(fuzztest::InRange<int64_t>(0, 1'000'000))
                        .WithMinSize(0)
                        .WithMaxSize(500),
                fuzztest::VectorOf(fuzztest::Arbitrary<float>())
                        .WithMinSize(0)
                        .WithMaxSize(500),
                fuzztest::InRange(0, 2),
                fuzztest::Arbitrary<bool>());

/**
 * @brief Round-trip fuzz test with arbitrary distinct column names.
 */
void FuzzParquetAnalogCustomColumns(
        std::vector<int64_t> const & time_indices,
        std::vector<float> const & values,
        std::string const & time_column,
        std::string const & value_column,
        int codec_index) {
    if (time_column.empty() || value_column.empty() || time_column == value_column) {
        return;
    }

    auto const analog_data = buildAnalogSeries(time_indices, values);

    ScopedTempDir const tmp("whisker_fuzz_parquet_analog_cols");
    auto const filepath = (tmp.path / "fuzz_analog_cols.parquet").string();

    ParquetAnalogSaveFormat save_fmt;
    save_fmt.time_column = time_column;
    save_fmt.value_column = value_column;
    save_fmt.compression =
            codec_index == 0 ? ParquetCompression::Snappy
                             : (codec_index == 1 ? ParquetCompression::Zstd
                                                 : ParquetCompression::Uncompressed);

    std::string err;
    ASSERT_TRUE(save(filepath, analog_data.get(), save_fmt, &err)) << err;

    ParquetAnalogLoadFormat load_fmt;
    load_fmt.time_column = time_column;
    load_fmt.value_column = value_column;

    auto const loaded_data = load(filepath, load_fmt);
    ASSERT_NE(loaded_data, nullptr);

    assertBitExactAnalogEquality(*analog_data, *loaded_data);
}

FUZZ_TEST(ParquetAnalogRoundTripFuzz, FuzzParquetAnalogCustomColumns)
        .WithDomains(
                fuzztest::VectorOf(fuzztest::InRange<int64_t>(0, 100'000))
                        .WithMinSize(0)
                        .WithMaxSize(200),
                fuzztest::VectorOf(fuzztest::Arbitrary<float>())
                        .WithMinSize(0)
                        .WithMaxSize(200),
                fuzztest::PrintableAsciiString().WithMinSize(1).WithMaxSize(32),
                fuzztest::PrintableAsciiString().WithMinSize(1).WithMaxSize(32),
                fuzztest::InRange(0, 2));

/**
 * @brief Robustness fuzz test: arbitrary/corrupt bytes must never crash ParquetFormatLoader::load().
 */
void FuzzParquetAnalogGarbageInput(std::string const & raw_bytes) {
    ScopedTempDir const tmp("whisker_fuzz_parquet_analog_garbage");
    auto const filepath = (tmp.path / "garbage.parquet").string();

    {
        std::ofstream ofs(filepath, std::ios::binary | std::ios::trunc);
        ofs.write(raw_bytes.data(), static_cast<std::streamsize>(raw_bytes.size()));
    }

    ParquetFormatLoader const loader;
    auto const res = loader.load(filepath, DM_DataType::Analog, nlohmann::json::object());
    (void) res;
}

FUZZ_TEST(ParquetAnalogRoundTripFuzz, FuzzParquetAnalogGarbageInput)
        .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(4096));

}// namespace

/**
 * @file fuzz_binary_digital_loader.cpp
 * @brief ASan fuzz tests for packed binary DigitalEventSeries and DigitalIntervalSeries loaders.
 *
 * Covers:
 * 1. Synthetic packed bit-stream write -> load verification across all 4 word widths
 *    (1, 2, 4, 8 bytes), bit channels 0..(8*width-1), arbitrary header sizes, and
 *    rising/falling transitions for both DigitalEventSeries and DigitalIntervalSeries.
 * 2. Malformed / truncated / arbitrary raw binary files with fuzzed BinaryDigitalLoadFormat
 *    options through LoaderRegistry::tryLoad.
 */

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Event_Series_Binary.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace {

void ensureLoadersRegistered() {
    static bool const registered = []() {
        registerInternalLoaders();
        return true;
    }();
    (void) registered;
}

int wordBytesFromIndex(int idx) {
    switch (idx) {
        case 0:
            return 1;
        case 1:
            return 2;
        case 2:
            return 4;
        case 3:
            return 8;
        default:
            return 2;
    }
}

void writePackedDigitalFile(
        std::filesystem::path const & path,
        std::size_t header_size,
        int data_type_bytes,
        int channel,
        std::vector<uint8_t> const & bits) {

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (header_size > 0) {
        std::vector<char> const header(header_size, static_cast<char>(0x5A));
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
    }

    auto write_words = [&]<typename T>() {
        std::vector<T> words(bits.size(), T{0});
        T const target_mask = static_cast<T>(1) << channel;
        for (std::size_t i = 0; i < bits.size(); ++i) {
            // Mix deterministic noise into non-target bits to verify bit isolation
            T const noise = static_cast<T>((i * 2654435761ULL) & ~static_cast<uint64_t>(target_mask));
            words[i] = (bits[i] != 0) ? static_cast<T>(noise | target_mask) : noise;
        }
        if (!words.empty()) {
            out.write(reinterpret_cast<char const *>(words.data()),
                      static_cast<std::streamsize>(words.size() * sizeof(T)));
        }
    };

    switch (data_type_bytes) {
        case 1:
            write_words.template operator()<uint8_t>();
            break;
        case 2:
            write_words.template operator()<uint16_t>();
            break;
        case 4:
            write_words.template operator()<uint32_t>();
            break;
        case 8:
            write_words.template operator()<uint64_t>();
            break;
        default:
            break;
    }
}

/**
 * @brief Fuzz packed binary digital event extraction across all word widths, channels, headers, and edges.
 */
void FuzzBinaryDigitalEventLoad(
        int width_idx,
        int channel_raw,
        int header_size,
        bool is_rising,
        std::vector<uint8_t> const & raw_bits) {

    if (raw_bits.empty()) {
        return;
    }

    ensureLoadersRegistered();

    int const data_type_bytes = wordBytesFromIndex(width_idx);
    int const max_channels = data_type_bytes * 8;
    int const channel = channel_raw % max_channels;
    auto const transition = is_rising ? BinaryTransitionType::rising : BinaryTransitionType::falling;

    // Ground-truth edge detection
    std::vector<int64_t> expected_events;
    for (std::size_t i = 1; i < raw_bits.size(); ++i) {
        bool const prev = raw_bits[i - 1] != 0;
        bool const curr = raw_bits[i] != 0;
        if ((is_rising && !prev && curr) || (!is_rising && prev && !curr)) {
            expected_events.push_back(static_cast<int64_t>(i));
        }
    }

    auto const temp_dir = std::filesystem::temp_directory_path() / "whisker_fuzz_binary_digital_event";
    std::filesystem::create_directories(temp_dir);
    auto const bin_path = temp_dir / "events.bin";

    writePackedDigitalFile(
            bin_path, static_cast<std::size_t>(header_size), data_type_bytes, channel, raw_bits);

    BinaryDigitalLoadFormat fmt;
    fmt.header_size_bytes = static_cast<std::size_t>(header_size);
    fmt.data_type_bytes = data_type_bytes;
    fmt.channel = channel;
    fmt.transition_type = transition;

    // 1. Direct path-free loadBinaryEvents()
    auto const direct = loadBinaryEvents(bin_path.string(), fmt);
    ASSERT_EQ(direct.size(), expected_events.size());
    for (std::size_t i = 0; i < expected_events.size(); ++i) {
        EXPECT_EQ(direct[i].getValue(), expected_events[i]);
    }

    // 2. LoaderRegistry::tryLoad() JSON path
    nlohmann::json const config = {
            {"header_size_bytes", header_size},
            {"data_type_bytes", data_type_bytes},
            {"channel", channel},
            {"transition_type", std::string(toTransitionString(transition))},
    };
    auto const result = LoaderRegistry::getInstance().tryLoad(
            "binary", DM_DataType::DigitalEvent, bin_path.string(), config);
    ASSERT_TRUE(result.success) << result.error_message;

    auto const series = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
    ASSERT_NE(series, nullptr);
    ASSERT_EQ(series->size(), expected_events.size());
    for (std::size_t i = 0; i < expected_events.size(); ++i) {
        EXPECT_EQ(series->getStoredEvent(i).getValue(), expected_events[i]);
    }

    std::filesystem::remove_all(temp_dir);
}

FUZZ_TEST(BinaryDigitalLoaderFuzz, FuzzBinaryDigitalEventLoad)
        .WithDomains(
                fuzztest::InRange(0, 3),
                fuzztest::InRange(0, 63),
                fuzztest::InRange(0, 64),
                fuzztest::Arbitrary<bool>(),
                fuzztest::VectorOf(fuzztest::InRange<uint8_t>(0, 1)).WithMinSize(1).WithMaxSize(512));

/**
 * @brief Fuzz packed binary digital interval extraction across all word widths, channels, headers, and edges.
 */
void FuzzBinaryDigitalIntervalLoad(
        int width_idx,
        int channel_raw,
        int header_size,
        bool is_rising,
        std::vector<uint8_t> const & raw_bits) {

    if (raw_bits.empty()) {
        return;
    }

    ensureLoadersRegistered();

    int const data_type_bytes = wordBytesFromIndex(width_idx);
    int const max_channels = data_type_bytes * 8;
    int const channel = channel_raw % max_channels;
    auto const transition = is_rising ? BinaryTransitionType::rising : BinaryTransitionType::falling;

    // Ground-truth interval detection
    std::vector<std::pair<int64_t, int64_t>> expected_intervals;
    bool in_interval = false;
    int64_t start_idx = 0;
    for (std::size_t i = 1; i < raw_bits.size(); ++i) {
        bool const prev = raw_bits[i - 1] != 0;
        bool const curr = raw_bits[i] != 0;
        bool const start_edge = (is_rising && !prev && curr) || (!is_rising && prev && !curr);
        bool const end_edge = (is_rising && prev && !curr) || (!is_rising && !prev && curr);
        if (!in_interval && start_edge) {
            start_idx = static_cast<int64_t>(i);
            in_interval = true;
        } else if (in_interval && end_edge) {
            expected_intervals.emplace_back(start_idx, static_cast<int64_t>(i - 1));
            in_interval = false;
        }
    }

    auto const temp_dir = std::filesystem::temp_directory_path() / "whisker_fuzz_binary_digital_interval";
    std::filesystem::create_directories(temp_dir);
    auto const bin_path = temp_dir / "intervals.bin";

    writePackedDigitalFile(
            bin_path, static_cast<std::size_t>(header_size), data_type_bytes, channel, raw_bits);

    BinaryDigitalLoadFormat fmt;
    fmt.header_size_bytes = static_cast<std::size_t>(header_size);
    fmt.data_type_bytes = data_type_bytes;
    fmt.channel = channel;
    fmt.transition_type = transition;

    // 1. Direct path-free loadBinaryIntervals()
    auto const direct = loadBinaryIntervals(bin_path.string(), fmt);
    ASSERT_EQ(direct.size(), expected_intervals.size());
    for (std::size_t i = 0; i < expected_intervals.size(); ++i) {
        EXPECT_EQ(direct[i].start.getValue(), expected_intervals[i].first);
        EXPECT_EQ(direct[i].end.getValue(), expected_intervals[i].second);
    }

    // 2. LoaderRegistry::tryLoad() JSON path
    nlohmann::json const config = {
            {"header_size_bytes", header_size},
            {"data_type_bytes", data_type_bytes},
            {"channel", channel},
            {"transition_type", std::string(toTransitionString(transition))},
    };
    auto const result = LoaderRegistry::getInstance().tryLoad(
            "binary", DM_DataType::DigitalInterval, bin_path.string(), config);
    ASSERT_TRUE(result.success) << result.error_message;

    auto const series = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);
    ASSERT_NE(series, nullptr);
    ASSERT_EQ(series->size(), expected_intervals.size());
    for (std::size_t i = 0; i < expected_intervals.size(); ++i) {
        auto const stored = series->getStoredInterval(i);
        EXPECT_EQ(stored.start.getValue(), expected_intervals[i].first);
        EXPECT_EQ(stored.end.getValue(), expected_intervals[i].second);
    }

    std::filesystem::remove_all(temp_dir);
}

FUZZ_TEST(BinaryDigitalLoaderFuzz, FuzzBinaryDigitalIntervalLoad)
        .WithDomains(
                fuzztest::InRange(0, 3),
                fuzztest::InRange(0, 63),
                fuzztest::InRange(0, 64),
                fuzztest::Arbitrary<bool>(),
                fuzztest::VectorOf(fuzztest::InRange<uint8_t>(0, 1)).WithMinSize(1).WithMaxSize(512));

/**
 * @brief Fuzz arbitrary/truncated raw bytes and invalid JSON options for both binary digital loaders.
 */
void FuzzBinaryDigitalMalformedInput(
        std::vector<uint8_t> const & raw_bytes,
        int data_type_bytes,
        int channel,
        int header_size,
        std::string const & transition_type) {

    ensureLoadersRegistered();

    auto const temp_dir = std::filesystem::temp_directory_path() / "whisker_fuzz_binary_digital_raw";
    std::filesystem::create_directories(temp_dir);
    auto const bin_path = temp_dir / "malformed.bin";

    {
        std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
        if (!raw_bytes.empty()) {
            out.write(reinterpret_cast<char const *>(raw_bytes.data()),
                      static_cast<std::streamsize>(raw_bytes.size()));
        }
    }

    nlohmann::json const config = {
            {"header_size_bytes", header_size},
            {"data_type_bytes", data_type_bytes},
            {"channel", channel},
            {"transition_type", transition_type},
    };

    auto const ev = LoaderRegistry::getInstance().tryLoad(
            "binary", DM_DataType::DigitalEvent, bin_path.string(), config);
    if (ev.success) {
        auto const series = std::get<std::shared_ptr<DigitalEventSeries>>(ev.data);
        ASSERT_NE(series, nullptr);
    }

    auto const iv = LoaderRegistry::getInstance().tryLoad(
            "binary", DM_DataType::DigitalInterval, bin_path.string(), config);
    if (iv.success) {
        auto const series = std::get<std::shared_ptr<DigitalIntervalSeries>>(iv.data);
        ASSERT_NE(series, nullptr);
    }

    std::filesystem::remove_all(temp_dir);
}

FUZZ_TEST(BinaryDigitalLoaderFuzz, FuzzBinaryDigitalMalformedInput)
        .WithDomains(
                fuzztest::VectorOf(fuzztest::Arbitrary<uint8_t>()).WithMaxSize(512),
                fuzztest::InRange(-2, 12),
                fuzztest::InRange(-2, 70),
                fuzztest::InRange(0, 256),
                fuzztest::OneOf(fuzztest::Just(std::string("rising")),
                                fuzztest::Just(std::string("falling")),
                                fuzztest::Just(std::string("both")),
                                fuzztest::Just(std::string(""))));

}// namespace

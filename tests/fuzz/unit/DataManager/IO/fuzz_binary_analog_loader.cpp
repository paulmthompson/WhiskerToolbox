/**
 * @file fuzz_binary_analog_loader.cpp
 * @brief Fuzz tests for Binary AnalogTimeSeries loading across all data types and storage paths.
 *
 * Covers:
 * 1. Synthetic raw binary write -> load verification across all 5 BinaryAnalogDataType values
 *    (int8, int16, uint16, float32, float64) and all 4 execution paths (in-memory, mmap,
 *    in-memory tensor-backed, block-cached mmap tensor-backed), plus LoaderRegistry batch loads.
 * 2. Memory-mapped offset, stride, num_samples, scale_factor, and offset_value accuracy.
 * 3. Malformed / truncated / arbitrary raw binary files with fuzzed BinaryAnalogLoadFormat options.
 */

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/Binary/analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "Tensors/TensorData.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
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

BinaryAnalogDataType dataTypeFromIndex(int idx) {
    switch (idx) {
        case 0:
            return BinaryAnalogDataType::int8;
        case 1:
            return BinaryAnalogDataType::int16;
        case 2:
            return BinaryAnalogDataType::uint16;
        case 3:
            return BinaryAnalogDataType::float32;
        case 4:
            return BinaryAnalogDataType::float64;
        default:
            return BinaryAnalogDataType::int16;
    }
}

std::string dataTypeToString(BinaryAnalogDataType dtype) {
    switch (dtype) {
        case BinaryAnalogDataType::int8:
            return "int8";
        case BinaryAnalogDataType::int16:
            return "int16";
        case BinaryAnalogDataType::uint16:
            return "uint16";
        case BinaryAnalogDataType::float32:
            return "float32";
        case BinaryAnalogDataType::float64:
            return "float64";
    }
    return "int16";
}

/**
 * @brief Write raw interleaved samples in the requested binary encoding and return expected float values.
 */
std::vector<std::vector<float>> writeInterleavedBinaryFile(
        std::filesystem::path const & path,
        std::size_t header_size,
        std::size_t num_channels,
        std::vector<int> const & raw_ints,
        BinaryAnalogDataType dtype) {

    std::size_t const num_samples = raw_ints.size() / num_channels;
    std::vector<std::vector<float>> expected(num_channels);
    for (std::size_t ch = 0; ch < num_channels; ++ch) {
        expected[ch].resize(num_samples);
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (header_size > 0) {
        std::vector<char> const header(header_size, static_cast<char>(0xAB));
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
    }

    auto write_typed = [&]<typename T>(auto transform) {
        std::vector<T> interleaved(num_samples * num_channels);
        for (std::size_t t = 0; t < num_samples; ++t) {
            for (std::size_t ch = 0; ch < num_channels; ++ch) {
                T const val = transform(raw_ints[t * num_channels + ch]);
                interleaved[t * num_channels + ch] = val;
                expected[ch][t] = static_cast<float>(val);
            }
        }
        if (!interleaved.empty()) {
            out.write(reinterpret_cast<char const *>(interleaved.data()),
                      static_cast<std::streamsize>(interleaved.size() * sizeof(T)));
        }
    };

    switch (dtype) {
        case BinaryAnalogDataType::int8:
            write_typed.template operator()<int8_t>([](int v) { return static_cast<int8_t>(v); });
            break;
        case BinaryAnalogDataType::int16:
            write_typed.template operator()<int16_t>([](int v) { return static_cast<int16_t>(v); });
            break;
        case BinaryAnalogDataType::uint16:
            write_typed.template operator()<uint16_t>([](int v) { return static_cast<uint16_t>(v); });
            break;
        case BinaryAnalogDataType::float32:
            write_typed.template operator()<float>([](int v) { return static_cast<float>(v) * 0.25f; });
            break;
        case BinaryAnalogDataType::float64:
            write_typed.template operator()<double>([](int v) { return static_cast<double>(v) * 0.125; });
            break;
    }

    out.close();
    return expected;
}

void verifyChannelsMatch(
        std::vector<std::shared_ptr<AnalogTimeSeries>> const & loaded,
        std::vector<std::vector<float>> const & expected) {
    ASSERT_EQ(loaded.size(), expected.size());
    for (std::size_t ch = 0; ch < expected.size(); ++ch) {
        ASSERT_NE(loaded[ch], nullptr);
        ASSERT_EQ(loaded[ch]->getNumSamples(), expected[ch].size());
        std::size_t idx = 0;
        for (auto const & sample: loaded[ch]->getAllSamples()) {
            EXPECT_EQ(sample.time_frame_index.getValue(), static_cast<int64_t>(idx));
            EXPECT_FLOAT_EQ(sample.value(), expected[ch][idx])
                    << "Channel " << ch << " sample " << idx;
            ++idx;
        }
        EXPECT_EQ(idx, expected[ch].size());
    }
}

/**
 * @brief Fuzz binary analog loading across all data types, channel counts, header sizes, and storage modes.
 */
void FuzzBinaryAnalogMultiChannelLoad(
        int data_type_idx,
        int num_channels,
        int header_size,
        std::vector<int> const & raw_ints,
        bool use_memory_mapped,
        bool use_tensor_backed) {

    auto const ch_count = static_cast<std::size_t>(num_channels);
    std::size_t const num_samples = raw_ints.size() / ch_count;
    if (num_samples == 0) {
        return;
    }

    ensureLoadersRegistered();

    auto const dtype = dataTypeFromIndex(data_type_idx);
    auto const temp_dir = std::filesystem::temp_directory_path() / "whisker_fuzz_binary_analog";
    std::filesystem::create_directories(temp_dir);
    auto const bin_path = temp_dir / "fuzz_analog.bin";

    auto const expected = writeInterleavedBinaryFile(
            bin_path, static_cast<std::size_t>(header_size), ch_count, raw_ints, dtype);

    BinaryAnalogLoadFormat fmt;
    fmt.header_size = header_size;
    fmt.num_channels = num_channels;
    fmt.use_memory_mapped = use_memory_mapped;
    fmt.binary_data_type = dtype;
    fmt.use_tensor_backed = use_tensor_backed;

    // 1. Direct loadTensorBacked() (exercises all 4 paths: in-mem, mmap, in-mem tensor, mmap tensor)
    auto tensor_result = loadTensorBacked(bin_path.string(), fmt);
    verifyChannelsMatch(tensor_result.channels, expected);
    if (use_tensor_backed && num_channels > 1) {
        ASSERT_NE(tensor_result.tensor, nullptr);
        EXPECT_EQ(tensor_result.tensor->numRows(), num_samples);
        EXPECT_EQ(tensor_result.tensor->numColumns(), ch_count);
    } else {
        EXPECT_EQ(tensor_result.tensor, nullptr);
    }

    // 2. Direct LoaderRegistry::tryLoadBatch() JSON path
    nlohmann::json const config = {
            {"header_size", header_size},
            {"num_channels", num_channels},
            {"use_memory_mapped", use_memory_mapped},
            {"binary_data_type", dataTypeToString(dtype)},
            {"use_tensor_backed", use_tensor_backed},
    };
    auto batch = LoaderRegistry::getInstance().tryLoadBatch(
            "binary", DM_DataType::Analog, bin_path.string(), config);
    ASSERT_TRUE(batch.success) << batch.error_message;

    std::vector<std::shared_ptr<AnalogTimeSeries>> registry_channels;
    for (auto const & lr: batch.results) {
        if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(lr.data)) {
            registry_channels.push_back(std::get<std::shared_ptr<AnalogTimeSeries>>(lr.data));
        }
    }
    verifyChannelsMatch(registry_channels, expected);

    std::filesystem::remove_all(temp_dir);
}

FUZZ_TEST(BinaryAnalogLoaderFuzz, FuzzBinaryAnalogMultiChannelLoad)
        .WithDomains(
                fuzztest::InRange(0, 4),
                fuzztest::InRange(1, 8),
                fuzztest::InRange(0, 64),
                fuzztest::VectorOf(fuzztest::InRange(-32768, 32767)).WithMinSize(1).WithMaxSize(512),
                fuzztest::Arbitrary<bool>(),
                fuzztest::Arbitrary<bool>());

/**
 * @brief Fuzz memory-mapped offset, stride, num_samples, scale_factor, and offset_value options.
 */
void FuzzBinaryAnalogMmapOptions(
        int data_type_idx,
        int num_channels,
        int header_size,
        int stride,
        int sample_offset,
        int requested_samples,
        float scale_factor,
        float offset_value,
        std::vector<int> const & raw_ints) {

    auto const ch_count = static_cast<std::size_t>(num_channels);
    std::size_t const num_frames = raw_ints.size() / ch_count;
    if (num_frames == 0 || !std::isfinite(scale_factor) || !std::isfinite(offset_value)) {
        return;
    }

    auto const dtype = dataTypeFromIndex(data_type_idx);
    auto const temp_dir = std::filesystem::temp_directory_path() / "whisker_fuzz_binary_analog_mmap";
    std::filesystem::create_directories(temp_dir);
    auto const bin_path = temp_dir / "fuzz_mmap.bin";

    auto const expected_full = writeInterleavedBinaryFile(
            bin_path, static_cast<std::size_t>(header_size), ch_count, raw_ints, dtype);

    // Flatten expected values in interleaved order for element-index verification
    std::size_t const total_elements = num_frames * ch_count;
    std::vector<float> flat(total_elements);
    for (std::size_t t = 0; t < num_frames; ++t) {
        for (std::size_t ch = 0; ch < ch_count; ++ch) {
            flat[t * ch_count + ch] = expected_full[ch][t];
        }
    }

    auto const elem_offset = static_cast<std::size_t>(sample_offset);
    auto const elem_stride = static_cast<std::size_t>(stride) * ch_count;

    // Check whether all channels can satisfy requested_samples
    bool all_channels_valid = true;
    for (std::size_t ch = 0; ch < ch_count; ++ch) {
        std::size_t const ch_offset = elem_offset + ch;
        if (requested_samples > 0) {
            if (ch_offset >= total_elements) {
                all_channels_valid = false;
                break;
            }
            std::size_t const max_steps = (total_elements - 1 - ch_offset) / elem_stride;
            auto const req_steps = static_cast<std::size_t>(requested_samples - 1);
            if (req_steps > max_steps) {
                all_channels_valid = false;
                break;
            }
        }
    }

    BinaryAnalogLoadFormat fmt;
    fmt.header_size = header_size;
    fmt.num_channels = num_channels;
    fmt.use_memory_mapped = true;
    fmt.offset = elem_offset;
    fmt.stride = stride;
    fmt.binary_data_type = dtype;
    fmt.scale_factor = scale_factor;
    fmt.offset_value = offset_value;
    fmt.num_samples = static_cast<std::size_t>(requested_samples);

    if (!all_channels_valid) {
        EXPECT_THROW((void) load(bin_path.string(), fmt), std::runtime_error);
        std::filesystem::remove_all(temp_dir);
        return;
    }

    auto loaded = load(bin_path.string(), fmt);
    ASSERT_EQ(loaded.size(), ch_count);

    for (std::size_t ch = 0; ch < ch_count; ++ch) {
        std::size_t const ch_offset = elem_offset + ch;
        std::size_t expected_count = 0;
        if (requested_samples > 0) {
            expected_count = static_cast<std::size_t>(requested_samples);
        } else if (total_elements > ch_offset) {
            expected_count = ((total_elements - ch_offset) + elem_stride - 1) / elem_stride;
        }

        ASSERT_EQ(loaded[ch]->getNumSamples(), expected_count);
        std::size_t idx = 0;
        for (auto const & sample: loaded[ch]->getAllSamples()) {
            std::size_t const elem_idx = ch_offset + idx * elem_stride;
            float const expected_val = flat[elem_idx] * scale_factor + offset_value;
            EXPECT_FLOAT_EQ(sample.value(), expected_val);
            ++idx;
        }
    }

    std::filesystem::remove_all(temp_dir);
}

FUZZ_TEST(BinaryAnalogLoaderFuzz, FuzzBinaryAnalogMmapOptions)
        .WithDomains(
                fuzztest::InRange(0, 4),
                fuzztest::InRange(1, 4),
                fuzztest::InRange(0, 32),
                fuzztest::InRange(1, 4),
                fuzztest::InRange(0, 16),
                fuzztest::InRange(0, 32),
                fuzztest::InRange(-10.0F, 10.0F),
                fuzztest::InRange(-100.0F, 100.0F),
                fuzztest::VectorOf(fuzztest::InRange(-1000, 1000)).WithMinSize(1).WithMaxSize(256));

/**
 * @brief Fuzz malformed, truncated, or arbitrary raw binary bytes through LoaderRegistry::tryLoadBatch.
 *
 * Ensures no crashes, heap-buffer-overflows, integer underflows, or out-of-bounds reads regardless
 * of file length, alignment, header_size, channel count, or storage mode.
 */
void FuzzBinaryAnalogMalformedInput(
        std::vector<uint8_t> const & raw_bytes,
        int data_type_idx,
        int num_channels,
        int header_size,
        int offset,
        int stride,
        int num_samples,
        bool use_memory_mapped,
        bool use_tensor_backed) {

    ensureLoadersRegistered();

    auto const temp_dir = std::filesystem::temp_directory_path() / "whisker_fuzz_binary_analog_raw";
    std::filesystem::create_directories(temp_dir);
    auto const bin_path = temp_dir / "malformed.bin";

    {
        std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
        if (!raw_bytes.empty()) {
            out.write(reinterpret_cast<char const *>(raw_bytes.data()),
                      static_cast<std::streamsize>(raw_bytes.size()));
        }
    }

    auto const dtype = dataTypeFromIndex(data_type_idx);
    nlohmann::json const config = {
            {"header_size", header_size},
            {"num_channels", num_channels},
            {"use_memory_mapped", use_memory_mapped},
            {"offset", offset},
            {"stride", stride},
            {"binary_data_type", dataTypeToString(dtype)},
            {"num_samples", num_samples},
            {"use_tensor_backed", use_tensor_backed},
    };

    auto batch = LoaderRegistry::getInstance().tryLoadBatch(
            "binary", DM_DataType::Analog, bin_path.string(), config);

    // If loading succeeded, reading every returned sample must also be memory-safe
    if (batch.success) {
        for (auto const & lr: batch.results) {
            if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(lr.data)) {
                auto const & series = std::get<std::shared_ptr<AnalogTimeSeries>>(lr.data);
                ASSERT_NE(series, nullptr);
                for (auto const & sample: series->getAllSamples()) {
                    float const volatile sink = sample.value();
                    (void) sink;
                }
            }
        }
    }

    std::filesystem::remove_all(temp_dir);
}

FUZZ_TEST(BinaryAnalogLoaderFuzz, FuzzBinaryAnalogMalformedInput)
        .WithDomains(
                fuzztest::VectorOf(fuzztest::Arbitrary<uint8_t>()).WithMaxSize(512),
                fuzztest::InRange(0, 4),
                fuzztest::InRange(1, 8),
                fuzztest::InRange(0, 256),
                fuzztest::InRange(0, 64),
                fuzztest::InRange(1, 8),
                fuzztest::InRange(0, 64),
                fuzztest::Arbitrary<bool>(),
                fuzztest::Arbitrary<bool>());

}// namespace

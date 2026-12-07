#include "Analog_Time_Series_Binary.hpp"

#include "formats/Binary/common/binary_loaders.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/storage/AnalogDataStorage.hpp"
#include "AnalogTimeSeries/storage/BlockCachedMmapAnalogStorage.hpp"
#include "AnalogTimeSeries/storage/MemoryMappedAnalogDataStorage.hpp"
#include "AnalogTimeSeries/storage/SharedMmapBlockCache.hpp"
#include "AnalogTimeSeries/storage/TensorColumnAnalogStorage.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/MmapTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <armadillo>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>

namespace {

MmapDataType toMmapDataType(BinaryAnalogDataType dtype) {
    switch (dtype) {
        case BinaryAnalogDataType::int8:
            return MmapDataType::Int8;
        case BinaryAnalogDataType::int16:
            return MmapDataType::Int16;
        case BinaryAnalogDataType::uint16:
            return MmapDataType::UInt16;
        case BinaryAnalogDataType::float32:
            return MmapDataType::Float32;
        case BinaryAnalogDataType::float64:
            return MmapDataType::Float64;
    }
    return MmapDataType::Int16;
}

/**
 * @brief Read a multi-channel interleaved binary file and convert to float.
 */
std::vector<std::vector<float>> readMultiChannelAsFloat(
        Loader::BinaryAnalogOptions const & loader_opts,
        BinaryAnalogDataType data_type) {

    auto convert = [](auto const & raw_channels) {
        std::vector<std::vector<float>> result;
        result.reserve(raw_channels.size());
        for (auto const & ch: raw_channels) {
            std::vector<float> fch(ch.size());
            for (std::size_t i = 0; i < ch.size(); ++i) {
                fch[i] = static_cast<float>(ch[i]);
            }
            result.push_back(std::move(fch));
        }
        return result;
    };

    switch (data_type) {
        case BinaryAnalogDataType::float32:
            return convert(Loader::readBinaryFileMultiChannel<float>(loader_opts));
        case BinaryAnalogDataType::float64:
            return convert(Loader::readBinaryFileMultiChannel<double>(loader_opts));
        case BinaryAnalogDataType::int8:
            return convert(Loader::readBinaryFileMultiChannel<int8_t>(loader_opts));
        case BinaryAnalogDataType::uint16:
            return convert(Loader::readBinaryFileMultiChannel<uint16_t>(loader_opts));
        case BinaryAnalogDataType::int16:
            return convert(Loader::readBinaryFileMultiChannel<int16_t>(loader_opts));
    }
    return convert(Loader::readBinaryFileMultiChannel<int16_t>(loader_opts));
}

/**
 * @brief Read a single-channel binary file and convert to float.
 */
std::vector<float> readSingleChannelAsFloat(
        Loader::BinaryAnalogOptions const & loader_opts,
        BinaryAnalogDataType data_type) {

    auto convert = [](auto const & raw) {
        std::vector<float> result(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            result[i] = static_cast<float>(raw[i]);
        }
        return result;
    };

    switch (data_type) {
        case BinaryAnalogDataType::float32:
            return convert(Loader::readBinaryFile<float>(loader_opts));
        case BinaryAnalogDataType::float64:
            return convert(Loader::readBinaryFile<double>(loader_opts));
        case BinaryAnalogDataType::int8:
            return convert(Loader::readBinaryFile<int8_t>(loader_opts));
        case BinaryAnalogDataType::uint16:
            return convert(Loader::readBinaryFile<uint16_t>(loader_opts));
        case BinaryAnalogDataType::int16:
            return convert(Loader::readBinaryFile<int16_t>(loader_opts));
    }
    return convert(Loader::readBinaryFile<int16_t>(loader_opts));
}

}// anonymous namespace

std::vector<std::shared_ptr<AnalogTimeSeries>> load(std::string const & filepath,
                                                    BinaryAnalogLoadFormat const & format) {

    std::vector<std::shared_ptr<AnalogTimeSeries>> analog_time_series;

    // Memory-mapped loading path
    if (format.use_memory_mapped) {
        std::filesystem::path const file_path(filepath);

        // Create one memory-mapped series per channel
        auto const num_channels = static_cast<size_t>(format.num_channels.value);
        for (size_t channel = 0; channel < num_channels; ++channel) {
            MmapStorageConfig config;
            config.file_path = file_path;
            config.header_size = static_cast<size_t>(format.header_size.value);
            config.offset = format.offset + channel;
            config.stride = static_cast<size_t>(format.stride.value) * static_cast<size_t>(format.num_channels.value);
            config.data_type = toMmapDataType(format.binary_data_type);
            config.scale_factor = format.scale_factor;
            config.offset_value = format.offset_value;
            config.num_samples = format.num_samples;

            // Create time vector for this channel
            auto temp_storage = MemoryMappedAnalogDataStorage(config);
            size_t const num_samples = temp_storage.size();

            std::vector<TimeFrameIndex> time_vector;
            time_vector.reserve(num_samples);
            for (size_t i = 0; i < num_samples; ++i) {
                time_vector.emplace_back(static_cast<int64_t>(i));
            }

            auto series = AnalogTimeSeries::createMemoryMapped(std::move(config), std::move(time_vector));
            analog_time_series.push_back(series);
        }

        std::cout << "Memory-mapped " << analog_time_series.size() << " channel(s)" << std::endl;
        return analog_time_series;
    }

    // Traditional in-memory loading path
    auto binary_loader_opts = Loader::BinaryAnalogOptions{.file_path = filepath,
                                                          .header_size_bytes = static_cast<size_t>(format.header_size.value),
                                                          .num_channels = static_cast<size_t>(format.num_channels.value)};

    if (format.num_channels.value > 1) {

        auto data = readMultiChannelAsFloat(binary_loader_opts, format.binary_data_type);

        std::cout << "Read " << data.size() << " channels" << std::endl;

        analog_time_series.reserve(data.size());

        for (auto & channel: data) {
            size_t const num_samples = channel.size();
            analog_time_series.push_back(std::make_shared<AnalogTimeSeries>(std::move(channel),
                                                                            num_samples));
        }

    } else {

        auto data_float = readSingleChannelAsFloat(binary_loader_opts, format.binary_data_type);

        size_t const num_samples = data_float.size();
        analog_time_series.push_back(std::make_shared<AnalogTimeSeries>(std::move(data_float), num_samples));
    }

    return analog_time_series;
}

BinaryAnalogLoadResult loadTensorBacked(std::string const & filepath,
                                        BinaryAnalogLoadFormat const & format) {

    // Tensor-backed applies to multi-channel loading (both in-memory and mmap)
    bool const should_use_tensor =
            format.use_tensor_backed &&
            format.num_channels.value > 1;

    if (!should_use_tensor) {
        auto channels = load(filepath, format);
        return BinaryAnalogLoadResult{.tensor = nullptr, .channels = std::move(channels)};
    }

    if (format.use_memory_mapped) {
        std::filesystem::path const file_path(filepath);
        auto const num_channels = static_cast<std::size_t>(format.num_channels.value);

        SharedMmapBlockCacheConfig cache_config;
        cache_config.file_path = file_path;
        cache_config.header_size = static_cast<std::size_t>(format.header_size.value);
        cache_config.num_channels = num_channels;
        cache_config.data_type = toMmapDataType(format.binary_data_type);
        cache_config.scale_factor = format.scale_factor;
        cache_config.offset_value = format.offset_value;

        auto cache = std::make_shared<SharedMmapBlockCache>(std::move(cache_config));
        auto const num_samples = cache->numSamplesPerChannel();

        auto time_storage = TimeIndexStorageFactory::createDenseFromZero(num_samples);

        std::vector<std::string> col_names;
        col_names.reserve(num_channels);
        for (std::size_t ch = 0; ch < num_channels; ++ch) {
            col_names.push_back(std::to_string(ch));
        }

        auto mmap_storage = MmapTensorStorage(cache);
        auto tensor = std::make_shared<TensorData>(
                TensorData::createTimeSeries2DFromStorage(
                        TensorStorageWrapper{mmap_storage},
                        time_storage,
                        nullptr,
                        std::move(col_names)));

        std::vector<std::shared_ptr<AnalogTimeSeries>> channels;
        channels.reserve(num_channels);

        auto const_cache = std::const_pointer_cast<SharedMmapBlockCache const>(cache);
        for (std::size_t ch = 0; ch < num_channels; ++ch) {
            auto block_storage = BlockCachedMmapAnalogStorage(const_cache, ch);
            AnalogDataStorageWrapper wrapper(block_storage);

            auto analog = AnalogTimeSeries::createFromStorage(
                    std::move(wrapper), time_storage);
            channels.push_back(std::move(analog));
        }

        std::cout << "Block-cached mmap tensor loading: " << num_channels
                  << " channels, " << num_samples << " samples" << std::endl;

        return BinaryAnalogLoadResult{.tensor = std::move(tensor), .channels = std::move(channels)};
    }

    // In-memory tensor path
    auto binary_loader_opts = Loader::BinaryAnalogOptions{
            .file_path = filepath,
            .header_size_bytes = static_cast<size_t>(format.header_size.value),
            .num_channels = static_cast<size_t>(format.num_channels.value)};

    auto channel_data = readMultiChannelAsFloat(binary_loader_opts, format.binary_data_type);

    if (channel_data.empty()) {
        return BinaryAnalogLoadResult{};
    }

    auto const num_channels = channel_data.size();
    auto const num_samples = channel_data[0].size();

    arma::fmat matrix(num_samples, num_channels);
    for (std::size_t ch = 0; ch < num_channels; ++ch) {
        float * col = matrix.colptr(ch);
        auto const & src = channel_data[ch];
        std::ranges::copy(src, col);
    }

    channel_data.clear();
    channel_data.shrink_to_fit();

    std::vector<std::string> col_names;
    col_names.reserve(num_channels);
    for (std::size_t ch = 0; ch < num_channels; ++ch) {
        col_names.push_back(std::to_string(ch));
    }

    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(num_samples);

    auto tensor = std::make_shared<TensorData>(
            TensorData::createTimeSeries2D(
                    std::move(matrix),
                    time_storage,
                    nullptr,
                    std::move(col_names)));

    std::vector<std::shared_ptr<AnalogTimeSeries>> channels;
    channels.reserve(num_channels);

    auto const_tensor = std::const_pointer_cast<TensorData const>(tensor);

    for (std::size_t ch = 0; ch < num_channels; ++ch) {
        auto col_storage = TensorColumnAnalogStorage(const_tensor, ch);
        AnalogDataStorageWrapper wrapper(col_storage);

        auto analog = AnalogTimeSeries::createFromStorage(
                std::move(wrapper), time_storage);

        channels.push_back(std::move(analog));
    }

    std::cout << "Tensor-backed loading: " << num_channels
              << " channels, " << num_samples << " samples" << std::endl;

    return BinaryAnalogLoadResult{.tensor = std::move(tensor), .channels = std::move(channels)};
}

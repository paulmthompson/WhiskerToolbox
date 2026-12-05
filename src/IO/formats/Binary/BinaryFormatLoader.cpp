#include "BinaryFormatLoader.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreUtilities/json_reflection.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "digitaltimeseries/Digital_Event_Series_Binary.hpp"
#include "digitaltimeseries/Digital_Interval_Series_Binary.hpp"

#include <rfl/DefaultIfMissing.hpp>

#include <filesystem>
#include <iostream>
#include <optional>

using namespace Neuralyzer::Reflection;

namespace {

void annotateBinaryAnalogLoaderSchema(ParameterSchema & schema) {
    if (auto * f = schema.field("filepath")) {
        f->tooltip = "Path to the binary file; if relative, it is resolved against parent_dir";
    }
    if (auto * f = schema.field("parent_dir")) {
        f->tooltip = "Base directory used when filepath is not absolute";
    }
    if (auto * f = schema.field("header_size")) {
        f->tooltip = "Number of bytes to skip at the start of the file before sample data";
        f->min_value = 0.0;
    }
    if (auto * f = schema.field("num_channels")) {
        f->tooltip = "Number of interleaved channels in the binary file";
        f->min_value = 1.0;
    }
    if (auto * f = schema.field("use_memory_mapped")) {
        f->tooltip =
                "Use memory-mapped I/O for large files (required for offset, stride, sample type, and scaling options)";
    }
    if (auto * f = schema.field("offset")) {
        f->tooltip =
                "Starting index in the interleaved stream; per-channel start is offset + channel index (memory-mapped path only)";
        f->min_value = 0.0;
    }
    if (auto * f = schema.field("stride")) {
        f->tooltip =
                "Stride between consecutive samples of the same channel in elements; combined with channel count for interleaved data (memory-mapped path)";
        f->min_value = 1.0;
    }
    if (auto * f = schema.field("binary_data_type")) {
        f->tooltip = "Binary encoding of each sample on disk";
        f->allowed_values = {"int8", "int16", "uint16", "float32", "float64"};
    }
    if (auto * f = schema.field("scale_factor")) {
        f->tooltip = "Multiply each sample by this value after loading (memory-mapped path)";
    }
    if (auto * f = schema.field("offset_value")) {
        f->tooltip = "Add this value to each sample after scaling (memory-mapped path)";
    }
    if (auto * f = schema.field("num_samples")) {
        f->tooltip = "Maximum samples per channel to expose; 0 means load all available (memory-mapped path)";
    }
    if (auto * f = schema.field("use_tensor_backed")) {
        f->tooltip =
                "Store multi-channel data in a shared TensorData matrix with zero-copy per-channel views (in-memory path, num_channels > 1)";
    }
}

void annotateBinaryEventLoaderSchema(ParameterSchema & schema) {
    if (auto * f = schema.field("filepath")) {
        f->tooltip = "Path to the binary file; each packed word holds one digital sample across bit channels";
    }
    if (auto * f = schema.field("header_size_bytes")) {
        f->tooltip = "Number of bytes to skip at the start of the file before packed sample data";
    }
    if (auto * f = schema.field("data_type_bytes")) {
        f->tooltip = "Width of each packed word in bytes: 1 (8 channels), 2 (16), 4 (32), or 8 (64)";
    }
    if (auto * f = schema.field("channel")) {
        f->tooltip = "Bit index (0-based) within each word to treat as the digital signal for event detection";
    }
    if (auto * f = schema.field("transition_type")) {
        f->tooltip = "Rising: low->high transition records an event. Falling: high->low transition records an event.";
        f->allowed_values = {"rising", "falling"};
    }
}

void annotateBinaryIntervalLoaderSchema(ParameterSchema & schema) {
    if (auto * f = schema.field("filepath")) {
        f->tooltip = "Path to the binary file; each packed word holds one digital sample across bit channels";
    }
    if (auto * f = schema.field("header_size_bytes")) {
        f->tooltip = "Number of bytes to skip at the start of the file before packed sample data";
    }
    if (auto * f = schema.field("data_type_bytes")) {
        f->tooltip = "Width of each packed word in bytes: 1 (8 channels), 2 (16), 4 (32), or 8 (64)";
    }
    if (auto * f = schema.field("channel")) {
        f->tooltip = "Bit index (0-based) within each word to treat as the digital signal for interval detection";
    }
    if (auto * f = schema.field("transition_type")) {
        f->tooltip = "Rising: low->high opens an interval, high->low closes it. Falling: the opposite.";
        f->allowed_values = {"rising", "falling"};
    }
}

std::optional<std::string> validateBinaryDigitalOptions(std::string const & filepath,
                                                        int data_type_bytes,
                                                        int channel,
                                                        std::string const & transition_type) {
    if (filepath.empty() || !std::filesystem::exists(filepath)) {
        return "Binary file does not exist: " + filepath;
    }

    int max_channels = 0;
    switch (data_type_bytes) {
        case 1:
            max_channels = 8;
            break;
        case 2:
            max_channels = 16;
            break;
        case 4:
            max_channels = 32;
            break;
        case 8:
            max_channels = 64;
            break;
        default:
            return "Invalid data_type_bytes '" + std::to_string(data_type_bytes) +
                   "'. Must be 1, 2, 4, or 8";
    }

    if (channel < 0 || channel >= max_channels) {
        return "Channel " + std::to_string(channel) + " is out of range for " +
               std::to_string(data_type_bytes) + "-byte data type (0.." +
               std::to_string(max_channels - 1) + ")";
    }

    if (transition_type != "rising" && transition_type != "falling") {
        return "Invalid transition_type '" + transition_type +
               "'. Must be 'rising' or 'falling'";
    }

    return std::nullopt;
}

}// namespace

LoadResult BinaryFormatLoader::load(std::string const & filepath,
                                    DM_DataType dataType,
                                    nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Analog: {
            // For single-object load, return first channel only
            auto batch = loadAnalogBatch(filepath, config);
            if (batch.success && !batch.results.empty()) {
                return std::move(batch.results[0]);
            }
            return LoadResult(batch.error_message);
        }
        case DM_DataType::DigitalEvent:
            return loadDigitalEvent(filepath, config);
        case DM_DataType::DigitalInterval:
            return loadDigitalInterval(filepath, config);
        default:
            return LoadResult("BinaryFormatLoader does not support data type: " +
                              std::to_string(static_cast<int>(dataType)));
    }
}

bool BinaryFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    // Support "binary" format for all supported types
    if (format == "binary") {
        return dataType == DM_DataType::Analog ||
               dataType == DM_DataType::DigitalEvent ||
               dataType == DM_DataType::DigitalInterval;
    }

    // Support "uint16" format for digital types (legacy compatibility)
    if (format == "uint16") {
        return dataType == DM_DataType::DigitalEvent ||
               dataType == DM_DataType::DigitalInterval;
    }

    return false;
}

bool BinaryFormatLoader::supportsBatchLoading(std::string const & format,
                                              DM_DataType dataType) const {
    // Batch loading is primarily useful for multi-channel analog binary files
    if (format == "binary" && dataType == DM_DataType::Analog) {
        return true;
    }
    return false;
}

BatchLoadResult BinaryFormatLoader::loadBatch(std::string const & filepath,
                                              DM_DataType dataType,
                                              nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Analog:
            return loadAnalogBatch(filepath, config);
        case DM_DataType::DigitalEvent: {
            // Wrap single load in batch result
            auto result = loadDigitalEvent(filepath, config);
            if (result.success) {
                return BatchLoadResult::fromVector({std::move(result)});
            }
            return BatchLoadResult::error(result.error_message);
        }
        case DM_DataType::DigitalInterval: {
            // Wrap single load in batch result
            auto result = loadDigitalInterval(filepath, config);
            if (result.success) {
                return BatchLoadResult::fromVector({std::move(result)});
            }
            return BatchLoadResult::error(result.error_message);
        }
        default:
            return BatchLoadResult::error("BinaryFormatLoader does not support batch loading for data type: " +
                                          std::to_string(static_cast<int>(dataType)));
    }
}

LoadResult BinaryFormatLoader::save(std::string const & /*filepath*/,
                                    DM_DataType /*dataType*/,
                                    nlohmann::json const & /*config*/,
                                    void const * /*data*/) const {
    return LoadResult("BinaryFormatLoader does not support saving");
}

std::string BinaryFormatLoader::getLoaderName() const {
    return "BinaryFormatLoader (Analog/DigitalEvent/DigitalInterval)";
}

std::vector<LoaderInfo> BinaryFormatLoader::getLoaderInfo() const {
    return {
            {"binary",
             DM_DataType::Analog,
             "Binary multi-channel analog time series",
             true,
             parameter_schema::detail::extractParameterSchema<BinaryAnalogLoaderOptions>(
                     annotateBinaryAnalogLoaderSchema)},
            {"binary",
             DM_DataType::DigitalEvent,
             "Binary packed digital events",
             false,
             parameter_schema::detail::extractParameterSchema<BinaryEventLoaderOptions>(
                     annotateBinaryEventLoaderSchema)},
            {"binary",
             DM_DataType::DigitalInterval,
             "Binary packed digital intervals",
             false,
             parameter_schema::detail::extractParameterSchema<BinaryIntervalLoaderOptions>(
                     annotateBinaryIntervalLoaderSchema)},
    };
}

BatchLoadResult BinaryFormatLoader::loadAnalogBatch(std::string const & filepath,
                                                    nlohmann::json const & config) {
    try {
        // Add filepath to config for reflection parsing
        nlohmann::json config_with_filepath = config;
        config_with_filepath["filepath"] = filepath;

        // Try reflected version with validation first
        auto opts_result = parseJson<BinaryAnalogLoaderOptions>(config_with_filepath);

        if (!opts_result) {
            return BatchLoadResult::error("BinaryAnalogLoader parsing failed: " +
                                          std::string(opts_result.error()->what()));
        }

        // Successfully parsed with reflect-cpp, validate range/enum constraints
        auto const & opts = opts_result.value();
        if (auto err = ::validate(opts)) {
            return BatchLoadResult::error("BinaryAnalogLoader validation failed: " + *err);
        }

        // Use tensor-backed loading (falls back to legacy when not applicable)
        auto load_result = ::loadTensorBacked(opts);

        if (load_result.channels.empty()) {
            return BatchLoadResult::error("No data loaded from binary file: " + filepath);
        }

        // Convert to BatchLoadResult with channel names
        std::vector<LoadResult> results;
        results.reserve(load_result.channels.size());

        // If tensor-backed, include the TensorData as the first result
        if (load_result.tensor) {
            LoadResult tensor_lr(std::move(load_result.tensor));
            tensor_lr.name = "__tensor__";
            results.push_back(std::move(tensor_lr));
        }

        for (size_t i = 0; i < load_result.channels.size(); ++i) {
            LoadResult lr(std::move(load_result.channels[i]));
            lr.name = std::to_string(i);// Channel index as name
            results.push_back(std::move(lr));
        }

        std::cout << "BinaryFormatLoader: Loaded " << results.size()
                  << " object(s) from " << filepath
                  << (load_result.tensor ? " (tensor-backed)" : "") << std::endl;

        return BatchLoadResult::fromVector(std::move(results));

    } catch (std::exception const & e) {
        return BatchLoadResult::error("Binary analog loading failed: " + std::string(e.what()));
    }
}

LoadResult BinaryFormatLoader::loadDigitalEvent(std::string const & filepath,
                                                nlohmann::json const & config) {
    try {
        nlohmann::json config_with_filepath = config;
        config_with_filepath["filepath"] = filepath;

        auto opts_result = rfl::json::read<BinaryEventLoaderOptions, rfl::DefaultIfMissing>(
                config_with_filepath.dump());
        if (!opts_result) {
            auto const err = opts_result.error();
            return {"BinaryEventLoader parsing failed: " +
                    std::string(err ? err->what() : "unknown error")};
        }

        auto const & opts = opts_result.value();
        if (auto err = validateBinaryDigitalOptions(
                    opts.filepath, opts.data_type_bytes, opts.channel, opts.transition_type)) {
            return {*err};
        }

        auto series = ::loadIntoDigitalEventSeries(opts);
        std::cout << "BinaryFormatLoader: Loaded " << series->size()
                  << " digital events from " << filepath << std::endl;

        return {std::move(series)};

    } catch (std::exception const & e) {
        return {"Digital event binary loading failed: " + std::string(e.what())};
    }
}

LoadResult BinaryFormatLoader::loadDigitalInterval(std::string const & filepath,
                                                   nlohmann::json const & config) {
    try {
        nlohmann::json config_with_filepath = config;
        config_with_filepath["filepath"] = filepath;

        auto opts_result = rfl::json::read<BinaryIntervalLoaderOptions, rfl::DefaultIfMissing>(
                config_with_filepath.dump());
        if (!opts_result) {
            auto const err = opts_result.error();
            return {"BinaryIntervalLoader parsing failed: " +
                    std::string(err ? err->what() : "unknown error")};
        }

        auto const & opts = opts_result.value();
        if (auto err = validateBinaryDigitalOptions(
                    opts.filepath, opts.data_type_bytes, opts.channel, opts.transition_type)) {
            return {*err};
        }

        auto series = ::loadIntoDigitalIntervalSeries(opts);
        std::cout << "BinaryFormatLoader: Loaded " << series->size()
                  << " digital intervals from " << filepath << std::endl;

        return {std::move(series)};

    } catch (std::exception const & e) {
        return {"Digital interval binary loading failed: " + std::string(e.what())};
    }
}

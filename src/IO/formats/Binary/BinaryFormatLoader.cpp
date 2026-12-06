#include "BinaryFormatLoader.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreUtilities/json_reflection.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "analogtimeseries/Analog_Time_Series_Binary_Schema.hpp"
#include "digitaltimeseries/Digital_Event_Series_Binary.hpp"
#include "digitaltimeseries/Digital_Event_Series_Binary_Schema.hpp"
#include "digitaltimeseries/Digital_Interval_Series_Binary.hpp"
#include "digitaltimeseries/Digital_Interval_Series_Binary_Schema.hpp"

#include <rfl/DefaultIfMissing.hpp>

#include <filesystem>
#include <iostream>
#include <optional>

using namespace Neuralyzer::Reflection;

namespace {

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
    static std::string const kBinaryFilter = "Binary Files (*.bin *.dat *.raw);;All Files (*)";
    return {
            {.format = "binary",
             .data_type = DM_DataType::Analog,
             .description = "Binary multi-channel analog time series",
             .supports_batch = true,
             .schema = getBinaryAnalogLoaderSchema(),
             .file_filter = kBinaryFilter,
             .is_directory = false},
            {.format = "binary",
             .data_type = DM_DataType::DigitalEvent,
             .description = "Binary packed digital events",
             .supports_batch = false,
             .schema = getBinaryEventLoaderSchema(),
             .file_filter = kBinaryFilter,
             .is_directory = false},
            {.format = "binary",
             .data_type = DM_DataType::DigitalInterval,
             .description = "Binary packed digital intervals",
             .supports_batch = false,
             .schema = getBinaryIntervalLoaderSchema(),
             .file_filter = kBinaryFilter,
             .is_directory = false},
    };
}

BatchLoadResult BinaryFormatLoader::loadAnalogBatch(std::string const & filepath,
                                                    nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<BinaryAnalogLoadFormat>(obj);

        if (!fmt_result) {
            auto const err = fmt_result.error();
            return BatchLoadResult::error("BinaryAnalogLoader parsing failed: " +
                                          std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return BatchLoadResult::error("BinaryAnalogLoader validation failed: " + *err);
        }

        // Preserve legacy relative-path resolution against parent_dir if present
        std::filesystem::path resolved_path(filepath);
        if (!resolved_path.is_absolute() && obj.contains("parent_dir") && obj["parent_dir"].is_string()) {
            resolved_path = std::filesystem::path(obj["parent_dir"].get<std::string>()) / resolved_path;
        }

        // Use tensor-backed loading (falls back to legacy when not applicable)
        auto load_result = ::loadTensorBacked(resolved_path.string(), fmt);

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

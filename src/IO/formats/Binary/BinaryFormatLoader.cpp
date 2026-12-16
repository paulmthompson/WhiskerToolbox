#include "BinaryFormatLoader.hpp"

#include "../../core/FormatConfigValidation.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreUtilities/json_reflection.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "analogtimeseries/Analog_Time_Series_Binary_Schema.hpp"
#include "digitaltimeseries/Digital_Event_Series_Binary.hpp"
#include "digitaltimeseries/Digital_Event_Series_Binary_Schema.hpp"
#include "digitaltimeseries/Digital_Interval_Series_Binary.hpp"
#include "digitaltimeseries/Digital_Interval_Series_Binary_Schema.hpp"
#include "timeframe/Time_Frame_Binary.hpp"
#include "timeframe/Time_Frame_Binary_Schema.hpp"

#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>

using namespace Neuralyzer::Reflection;

namespace {

std::optional<std::string> validateBinaryDigitalRequest(std::string const & filepath,
                                                        BinaryDigitalLoadFormat const & fmt) {
    if (filepath.empty() || !std::filesystem::exists(filepath)) {
        return "Binary file does not exist: " + filepath;
    }
    if (auto err = parameter_schema::detail::validateFields(fmt)) {
        return err;
    }
    return validateBinaryDigitalFormat(fmt);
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
        case DM_DataType::Time:
            return loadTimeFrameEvents(filepath, config);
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
               dataType == DM_DataType::DigitalInterval ||
               dataType == DM_DataType::Time;
    }

    // Support "uint16" format for digital and time types (legacy compatibility)
    if (format == "uint16") {
        return dataType == DM_DataType::DigitalEvent ||
               dataType == DM_DataType::DigitalInterval ||
               dataType == DM_DataType::Time;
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
            {.format = "binary",
             .data_type = DM_DataType::Time,
             .description = "Binary TTL edge timestamps TimeFrame",
             .supports_batch = false,
             .schema = getBinaryTimeFrameEventsLoaderSchema(),
             .file_filter = kBinaryFilter,
             .is_directory = false},
    };
}

std::optional<std::string> BinaryFormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();

    switch (dataType) {
        case DM_DataType::Analog:
            return io::validateLoadConfig<BinaryAnalogLoadFormat>(
                    *this, format, dataType, obj, "BinaryAnalogLoader");
        case DM_DataType::DigitalEvent:
            return io::validateLoadConfig<BinaryDigitalLoadFormat>(
                    *this, format, dataType, obj, "BinaryEventLoader", validateBinaryDigitalFormat);
        case DM_DataType::DigitalInterval:
            return io::validateLoadConfig<BinaryDigitalLoadFormat>(
                    *this, format, dataType, obj, "BinaryIntervalLoader", validateBinaryDigitalFormat);
        case DM_DataType::Time: {
            if (!obj.contains("header_size") && obj.contains("header_size_bytes")) {
                obj["header_size"] = obj["header_size_bytes"];
            }
            if (!obj.contains("transition") && obj.contains("transition_type")) {
                obj["transition"] = obj["transition_type"];
            }
            return io::validateLoadConfig<BinaryTimeFrameEventsLoadFormat>(
                    *this, format, dataType, obj, "BinaryTimeFrameEventsLoader",
                    validateBinaryTimeFrameEventsFormat);
        }
        default:
            return "BinaryFormatLoader does not support data type: " +
                   std::to_string(static_cast<int>(dataType));
    }
}

BatchLoadResult BinaryFormatLoader::loadAnalogBatch(std::string const & filepath,
                                                    nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<BinaryAnalogLoadFormat>(obj);

        if (!fmt_result) {
            return BatchLoadResult::error("BinaryAnalogLoader parsing failed: " +
                                          std::string(fmt_result.error().what()));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return BatchLoadResult::error("BinaryAnalogLoader validation failed: " + *err);
        }

        // Use tensor-backed loading when requested for multi-channel data
        auto load_result = ::loadTensorBacked(filepath, fmt);

        if (load_result.channels.empty()) {
            return BatchLoadResult::error("No data loaded from binary file: " + filepath);
        }

        // Convert to BatchLoadResult with channel names
        std::vector<LoadResult> results;
        results.reserve(load_result.channels.size());

        // If tensor-backed, include the TensorData as the first result
        bool const is_tensor_backed = (load_result.tensor != nullptr);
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
                  << (is_tensor_backed ? " (tensor-backed)" : "") << std::endl;

        return BatchLoadResult::fromVector(std::move(results));

    } catch (std::exception const & e) {
        return BatchLoadResult::error("Binary analog loading failed: " + std::string(e.what()));
    }
}

LoadResult BinaryFormatLoader::loadDigitalEvent(std::string const & filepath,
                                                nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<BinaryDigitalLoadFormat>(obj);
        if (!fmt_result) {
            return {"BinaryEventLoader parsing failed: " +
                    std::string(fmt_result.error().what())};
        }

        auto const & fmt = fmt_result.value();
        if (auto err = validateBinaryDigitalRequest(filepath, fmt)) {
            return {*err};
        }

        auto series = ::loadIntoDigitalEventSeries(filepath, fmt);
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
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<BinaryDigitalLoadFormat>(obj);
        if (!fmt_result) {
            return {"BinaryIntervalLoader parsing failed: " +
                    std::string(fmt_result.error().what())};
        }

        auto const & fmt = fmt_result.value();
        if (auto err = validateBinaryDigitalRequest(filepath, fmt)) {
            return {*err};
        }

        auto series = ::loadIntoDigitalIntervalSeries(filepath, fmt);
        std::cout << "BinaryFormatLoader: Loaded " << series->size()
                  << " digital intervals from " << filepath << std::endl;

        return {std::move(series)};

    } catch (std::exception const & e) {
        return {"Digital interval binary loading failed: " + std::string(e.what())};
    }
}

LoadResult BinaryFormatLoader::loadTimeFrameEvents(std::string const & filepath,
                                                   nlohmann::json const & config) {
    try {
        if (filepath.empty() || !std::filesystem::exists(filepath)) {
            return {"Binary file does not exist: " + filepath};
        }

        nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
        if (!obj.contains("header_size") && obj.contains("header_size_bytes")) {
            obj["header_size"] = obj["header_size_bytes"];
        }
        if (!obj.contains("transition") && obj.contains("transition_type")) {
            obj["transition"] = obj["transition_type"];
        }

        auto fmt_result = parseJson<BinaryTimeFrameEventsLoadFormat>(obj);
        if (!fmt_result) {
            return {"BinaryTimeFrameEventsLoader parsing failed: " +
                    std::string(fmt_result.error().what())};
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return {"BinaryTimeFrameEventsLoader validation failed: " + *err};
        }
        if (auto err = validateBinaryTimeFrameEventsFormat(fmt)) {
            return {*err};
        }

        auto timeframe = ::loadBinaryTimeFrameEvents(filepath, fmt);
        if (!timeframe) {
            return {"No data loaded from binary TimeFrame file: " + filepath};
        }

        std::cout << "BinaryFormatLoader: Loaded " << timeframe->getTotalFrameCount()
                  << " TimeFrame ticks from " << filepath << std::endl;
        return {std::move(timeframe)};

    } catch (std::exception const & e) {
        return {"Binary TimeFrame loading failed: " + std::string(e.what())};
    }
}

// ============================================================================
// BinaryLengthTimeFrameLoader
// ============================================================================

LoadResult BinaryLengthTimeFrameLoader::load(std::string const & filepath,
                                             DM_DataType dataType,
                                             nlohmann::json const & config) const {
    if (dataType != DM_DataType::Time) {
        return {"BinaryLengthTimeFrameLoader only supports DM_DataType::Time"};
    }
    if (filepath.empty() || !std::filesystem::exists(filepath)) {
        return {"Binary file does not exist: " + filepath};
    }

    try {
        nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
        if (!obj.contains("header_size") && obj.contains("header_size_bytes")) {
            obj["header_size"] = obj["header_size_bytes"];
        }

        auto fmt_result = parseJson<BinaryTimeFrameLengthLoadFormat>(obj);
        if (!fmt_result) {
            return {"BinaryTimeFrameLengthLoader parsing failed: " +
                    std::string(fmt_result.error().what())};
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return {"BinaryTimeFrameLengthLoader validation failed: " + *err};
        }
        if (auto err = validateBinaryTimeFrameLengthFormat(fmt)) {
            return {*err};
        }

        auto timeframe = ::loadBinaryTimeFrameLength(filepath, fmt);
        if (!timeframe) {
            return {"No samples found in binary TimeFrame file: " + filepath};
        }

        std::cout << "BinaryLengthTimeFrameLoader: Loaded " << timeframe->getTotalFrameCount()
                  << " identity TimeFrame ticks from " << filepath << std::endl;
        return {std::move(timeframe)};

    } catch (std::exception const & e) {
        return {"Binary length TimeFrame loading failed: " + std::string(e.what())};
    }
}

LoadResult BinaryLengthTimeFrameLoader::save(std::string const & /*filepath*/,
                                             DM_DataType /*dataType*/,
                                             nlohmann::json const & /*config*/,
                                             void const * /*data*/) const {
    return {"BinaryLengthTimeFrameLoader does not support saving"};
}

bool BinaryLengthTimeFrameLoader::supportsFormat(std::string const & format,
                                                 DM_DataType dataType) const {
    return dataType == DM_DataType::Time &&
           (format == "uint16_length" || format == "binary_length");
}

std::string BinaryLengthTimeFrameLoader::getLoaderName() const {
    return "BinaryLengthTimeFrameLoader";
}

std::vector<LoaderInfo> BinaryLengthTimeFrameLoader::getLoaderInfo() const {
    static std::string const kBinaryFilter = "Binary Files (*.bin *.dat *.raw);;All Files (*)";
    return {
            {.format = "uint16_length",
             .data_type = DM_DataType::Time,
             .description = "Binary file sample count identity TimeFrame",
             .supports_batch = false,
             .schema = getBinaryTimeFrameLengthLoaderSchema(),
             .file_filter = kBinaryFilter,
             .is_directory = false},
    };
}

std::optional<std::string> BinaryLengthTimeFrameLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
    if (!obj.contains("header_size") && obj.contains("header_size_bytes")) {
        obj["header_size"] = obj["header_size_bytes"];
    }
    return io::validateLoadConfig<BinaryTimeFrameLengthLoadFormat>(
            *this, format, dataType, obj, "BinaryTimeFrameLengthLoader",
            validateBinaryTimeFrameLengthFormat);
}

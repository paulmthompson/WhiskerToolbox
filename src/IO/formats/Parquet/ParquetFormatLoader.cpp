/**
 * @file ParquetFormatLoader.cpp
 * @brief Implementation of ParquetFormatLoader for AnalogTimeSeries and PointData.
 */
#include "ParquetFormatLoader.hpp"

#include "../../core/FormatConfigValidation.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "analogtimeseries/Analog_Time_Series_Parquet.hpp"
#include "analogtimeseries/Analog_Time_Series_Parquet_Schema.hpp"
#include "points/Point_Data_Parquet.hpp"
#include "points/Point_Data_Parquet_Schema.hpp"
#include "tensors/Tensor_Data_Parquet.hpp"
#include "tensors/Tensor_Data_Parquet_Schema.hpp"

#include <nlohmann/json.hpp>
#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <exception>
#include <optional>
#include <string>
#include <unordered_set>

namespace {

constexpr char const * kParquetFileFilter = "Parquet Files (*.parquet);;All Files (*)";

[[nodiscard]] std::optional<std::string> validateAnalogLoadFields(
        ParquetAnalogLoadFormat const & fmt) {
    if (fmt.time_column.empty()) {
        return "Parquet AnalogTimeSeries load config: time_column must not be empty";
    }
    if (fmt.value_column.empty()) {
        return "Parquet AnalogTimeSeries load config: value_column must not be empty";
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string> validateAnalogSaveFields(
        ParquetAnalogSaveFormat const & fmt) {
    if (fmt.time_column.empty()) {
        return "Parquet AnalogTimeSeries save config: time_column must not be empty";
    }
    if (fmt.value_column.empty()) {
        return "Parquet AnalogTimeSeries save config: value_column must not be empty";
    }
    if (fmt.time_column == fmt.value_column) {
        return "Parquet AnalogTimeSeries save config: time_column and value_column must be distinct";
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string> validatePointLoadFields(
        ParquetPointLoadFormat const & fmt) {
    if (fmt.time_column.empty()) {
        return "Parquet PointData load config: time_column must not be empty";
    }
    if (fmt.x_column.empty()) {
        return "Parquet PointData load config: x_column must not be empty";
    }
    if (fmt.y_column.empty()) {
        return "Parquet PointData load config: y_column must not be empty";
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string> validatePointSaveFields(
        ParquetPointSaveFormat const & fmt) {
    if (fmt.time_column.empty()) {
        return "Parquet PointData save config: time_column must not be empty";
    }
    if (fmt.x_column.empty()) {
        return "Parquet PointData save config: x_column must not be empty";
    }
    if (fmt.y_column.empty()) {
        return "Parquet PointData save config: y_column must not be empty";
    }
    if (fmt.include_entity_id && fmt.entity_id_column.empty()) {
        return "Parquet PointData save config: entity_id_column must not be empty when include_entity_id is true";
    }
    std::unordered_set<std::string> cols{fmt.time_column, fmt.x_column, fmt.y_column};
    std::size_t expected = 3;
    if (fmt.include_entity_id) {
        cols.insert(fmt.entity_id_column);
        expected = 4;
    }
    if (cols.size() != expected) {
        return "Parquet PointData save config: output column names must be distinct";
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string> validateTensorLoadFields(
        ParquetTensorLoadFormat const & fmt) {
    if (fmt.row_column.empty()) {
        return "Parquet TensorData load config: row_column must not be empty";
    }
    if (fmt.slice_column.empty()) {
        return "Parquet TensorData load config: slice_column must not be empty";
    }
    if (fmt.row_column == fmt.slice_column) {
        return "Parquet TensorData load config: row_column and slice_column must be distinct";
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string> validateTensorSaveFields(
        ParquetTensorSaveFormat const & fmt) {
    if (fmt.row_column.empty()) {
        return "Parquet TensorData save config: row_column must not be empty";
    }
    if (fmt.slice_column.empty()) {
        return "Parquet TensorData save config: slice_column must not be empty";
    }
    if (fmt.row_column == fmt.slice_column) {
        return "Parquet TensorData save config: row_column and slice_column must be distinct";
    }
    return std::nullopt;
}

template<typename FormatStruct>
[[nodiscard]] rfl::Result<FormatStruct> parseFormatConfig(nlohmann::json const & config) {
    nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
    return rfl::json::read<FormatStruct, rfl::DefaultIfMissing>(obj.dump());
}

}// namespace

LoadResult ParquetFormatLoader::load(std::string const & filepath,
                                     DM_DataType dataType,
                                     nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Analog:
            return loadAnalogParquet(filepath, config);
        case DM_DataType::Points:
            return loadPointParquet(filepath, config);
        case DM_DataType::Tensor:
            return loadTensorParquet(filepath, config);
        default:
            return LoadResult("Parquet loader does not support data type: " +
                              std::to_string(static_cast<int>(dataType)));
    }
}

LoadResult ParquetFormatLoader::save(std::string const & filepath,
                                     DM_DataType dataType,
                                     nlohmann::json const & config,
                                     void const * data) const {
    if (data == nullptr) {
        return LoadResult("Parquet save failed: data pointer is null");
    }

    switch (dataType) {
        case DM_DataType::Analog:
            return saveAnalogParquet(filepath, config, data);
        case DM_DataType::Points:
            return savePointParquet(filepath, config, data);
        case DM_DataType::Tensor:
            return saveTensorParquet(filepath, config, data);
        default:
            return LoadResult("Parquet loader does not support saving data type: " +
                              std::to_string(static_cast<int>(dataType)));
    }
}

bool ParquetFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    if (format != "parquet") {
        return false;
    }
    return dataType == DM_DataType::Analog || dataType == DM_DataType::Points ||
           dataType == DM_DataType::Tensor;
}

std::vector<LoaderInfo> ParquetFormatLoader::getLoaderInfo() const {
    return {
            {.format = "parquet",
             .data_type = DM_DataType::Analog,
             .description = "Apache Parquet (.parquet) analog time series",
             .supports_batch = false,
             .schema = getParquetAnalogLoaderSchema(),
             .file_filter = kParquetFileFilter,
             .is_directory = false},
            {.format = "parquet",
             .data_type = DM_DataType::Points,
             .description = "Apache Parquet (.parquet) 2D point data",
             .supports_batch = false,
             .schema = getParquetPointLoaderSchema(),
             .file_filter = kParquetFileFilter,
             .is_directory = false},
            {.format = "parquet",
             .data_type = DM_DataType::Tensor,
             .description = "Apache Parquet (.parquet) 2D/3D tensor data",
             .supports_batch = false,
             .schema = getParquetTensorLoaderSchema(),
             .file_filter = kParquetFileFilter,
             .is_directory = false},
    };
}

std::vector<SaverInfo> ParquetFormatLoader::getSaverInfo() const {
    return {
            {.format = "parquet",
             .data_type = DM_DataType::Analog,
             .description = "Apache Parquet (.parquet) analog time series",
             .schema = getParquetAnalogSaverSchema(),
             .file_filter = kParquetFileFilter,
             .is_directory = false},
            {.format = "parquet",
             .data_type = DM_DataType::Points,
             .description = "Apache Parquet (.parquet) 2D point data",
             .schema = getParquetPointSaverSchema(),
             .file_filter = kParquetFileFilter,
             .is_directory = false},
            {.format = "parquet",
             .data_type = DM_DataType::Tensor,
             .description = "Apache Parquet (.parquet) 2D/3D tensor data",
             .schema = getParquetTensorSaverSchema(),
             .file_filter = kParquetFileFilter,
             .is_directory = false},
    };
}

std::string ParquetFormatLoader::getLoaderName() const {
    return "ParquetFormatLoader";
}

std::optional<std::string> ParquetFormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Analog:
            return io::validateLoadConfig<ParquetAnalogLoadFormat>(
                    *this, format, dataType, config, "Parquet AnalogTimeSeries config",
                    validateAnalogLoadFields);
        case DM_DataType::Points:
            return io::validateLoadConfig<ParquetPointLoadFormat>(
                    *this, format, dataType, config, "Parquet PointData config",
                    validatePointLoadFields);
        case DM_DataType::Tensor:
            return io::validateLoadConfig<ParquetTensorLoadFormat>(
                    *this, format, dataType, config, "Parquet TensorData config",
                    validateTensorLoadFields);
        default:
            return getLoaderName() + " does not support loading format '" + format +
                   "' for data type " + std::to_string(static_cast<int>(dataType));
    }
}

std::optional<std::string> ParquetFormatLoader::validateSaveConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Analog:
            return io::validateSaveConfig<ParquetAnalogSaveFormat>(
                    *this, format, dataType, config, "Parquet AnalogTimeSeries save config",
                    validateAnalogSaveFields);
        case DM_DataType::Points:
            return io::validateSaveConfig<ParquetPointSaveFormat>(
                    *this, format, dataType, config, "Parquet PointData save config",
                    validatePointSaveFields);
        case DM_DataType::Tensor:
            return io::validateSaveConfig<ParquetTensorSaveFormat>(
                    *this, format, dataType, config, "Parquet TensorData save config",
                    validateTensorSaveFields);
        default:
            return getLoaderName() + " does not support saving format '" + format +
                   "' for data type " + std::to_string(static_cast<int>(dataType));
    }
}

LoadResult ParquetFormatLoader::loadAnalogParquet(std::string const & filepath,
                                                  nlohmann::json const & config) {
    try {
        auto parsed = parseFormatConfig<ParquetAnalogLoadFormat>(config);
        if (!parsed) {
            return LoadResult("Parquet AnalogTimeSeries config parsing failed: " +
                              std::string(parsed.error().what()));
        }
        if (auto err = validateAnalogLoadFields(parsed.value())) {
            return LoadResult(*err);
        }

        auto analog = ::load(filepath, parsed.value());
        return LoadResult(std::move(analog));
    } catch (std::exception const & e) {
        return LoadResult("Parquet AnalogTimeSeries loading failed: " + std::string(e.what()));
    }
}

LoadResult ParquetFormatLoader::loadPointParquet(std::string const & filepath,
                                                 nlohmann::json const & config) {
    try {
        auto parsed = parseFormatConfig<ParquetPointLoadFormat>(config);
        if (!parsed) {
            return LoadResult("Parquet PointData config parsing failed: " +
                              std::string(parsed.error().what()));
        }
        if (auto err = validatePointLoadFields(parsed.value())) {
            return LoadResult(*err);
        }

        auto points = ::load(filepath, parsed.value());
        return LoadResult(std::move(points));
    } catch (std::exception const & e) {
        return LoadResult("Parquet PointData loading failed: " + std::string(e.what()));
    }
}

LoadResult ParquetFormatLoader::saveAnalogParquet(std::string const & filepath,
                                                  nlohmann::json const & config,
                                                  void const * data) {
    try {
        auto parsed = parseFormatConfig<ParquetAnalogSaveFormat>(config);
        if (!parsed) {
            return LoadResult("Parquet AnalogTimeSeries save config parsing failed: " +
                              std::string(parsed.error().what()));
        }
        if (auto err = validateAnalogSaveFields(parsed.value())) {
            return LoadResult(*err);
        }

        auto const * analog = static_cast<AnalogTimeSeries const *>(data);
        std::string err_msg;
        if (!::save(filepath, analog, parsed.value(), &err_msg)) {
            return LoadResult(err_msg.empty() ? "Parquet AnalogTimeSeries save failed" : err_msg);
        }

        LoadResult result;
        result.success = true;
        return result;
    } catch (std::exception const & e) {
        return LoadResult("Parquet AnalogTimeSeries saving failed: " + std::string(e.what()));
    }
}

LoadResult ParquetFormatLoader::savePointParquet(std::string const & filepath,
                                                 nlohmann::json const & config,
                                                 void const * data) {
    try {
        auto parsed = parseFormatConfig<ParquetPointSaveFormat>(config);
        if (!parsed) {
            return LoadResult("Parquet PointData save config parsing failed: " +
                              std::string(parsed.error().what()));
        }
        if (auto err = validatePointSaveFields(parsed.value())) {
            return LoadResult(*err);
        }

        auto const * points = static_cast<PointData const *>(data);
        std::string err_msg;
        if (!::save(filepath, points, parsed.value(), &err_msg)) {
            return LoadResult(err_msg.empty() ? "Parquet PointData save failed" : err_msg);
        }

        LoadResult result;
        result.success = true;
        return result;
    } catch (std::exception const & e) {
        return LoadResult("Parquet PointData saving failed: " + std::string(e.what()));
    }
}

LoadResult ParquetFormatLoader::loadTensorParquet(std::string const & filepath,
                                                  nlohmann::json const & config) {
    auto parsed = parseFormatConfig<ParquetTensorLoadFormat>(config);
    if (!parsed) {
        return LoadResult("Parquet TensorData config parsing failed: " +
                          std::string(parsed.error().what()));
    }
    if (auto err = validateTensorLoadFields(parsed.value())) {
        return LoadResult(*err);
    }

    auto tensor_result = ::load(filepath, parsed.value());
    if (!tensor_result) {
        return LoadResult("Parquet TensorData loading failed: " + tensor_result.error());
    }
    return LoadResult(std::move(*tensor_result));
}

LoadResult ParquetFormatLoader::saveTensorParquet(std::string const & filepath,
                                                  nlohmann::json const & config,
                                                  void const * data) {
    try {
        auto parsed = parseFormatConfig<ParquetTensorSaveFormat>(config);
        if (!parsed) {
            return LoadResult("Parquet TensorData save config parsing failed: " +
                              std::string(parsed.error().what()));
        }
        if (auto err = validateTensorSaveFields(parsed.value())) {
            return LoadResult(*err);
        }

        auto const * tensor = static_cast<TensorData const *>(data);
        std::string err_msg;
        if (!::save(filepath, tensor, parsed.value(), &err_msg)) {
            return LoadResult(err_msg.empty() ? "Parquet TensorData save failed" : err_msg);
        }

        LoadResult result;
        result.success = true;
        return result;
    } catch (std::exception const & e) {
        return LoadResult("Parquet TensorData saving failed: " + std::string(e.what()));
    }
}

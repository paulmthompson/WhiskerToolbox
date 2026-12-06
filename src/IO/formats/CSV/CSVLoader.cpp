#include "CSVLoader.hpp"

#include "analogtimeseries/Analog_Time_Series_CSV.hpp"
#include "analogtimeseries/Analog_Time_Series_CSV_Schema.hpp"
#include "common/CSV_Loaders.hpp"
#include "digitaltimeseries/Digital_Event_Series_CSV.hpp"
#include "digitaltimeseries/Digital_Event_Series_CSV_Schema.hpp"
#include "digitaltimeseries/Digital_Interval_Series_CSV.hpp"
#include "digitaltimeseries/Digital_Interval_Series_CSV_Schema.hpp"
#include "digitaltimeseries/MultiColumnBinaryCSV.hpp"
#include "digitaltimeseries/MultiColumnBinaryCSV_Schema.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/formats/CSV/points/Point_Data_CSV.hpp"
#include "IO/formats/CSV/points/Point_Data_CSV_Schema.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "lines/Line_Data_CSV.hpp"
#include "lines/Line_Data_CSV_Schema.hpp"
#include "mask/Mask_Data_CSV.hpp"
#include "mask/Mask_Data_CSV_Schema.hpp"
#include "tensors/Tensor_Data_CSV.hpp"
#include "tensors/Tensor_Data_CSV_Schema.hpp"

#include "CoreUtilities/json_reflection.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <filesystem>
#include <iostream>

using namespace Neuralyzer::Reflection;

namespace {

/// Normalize save config JSON for Format structs (maps legacy "save_header" -> "has_header").
nlohmann::json normalizeSaveConfig(nlohmann::json const & config) {
    nlohmann::json normalized = config.is_object() ? config : nlohmann::json::object();
    if (normalized.contains("save_header") && !normalized.contains("has_header")) {
        normalized["has_header"] = normalized["save_header"];
    }
    return normalized;
}

/// Resolve save destination path, honoring legacy parent_dir/filename overrides when provided in config.
std::string resolveLegacySavePath(std::string const & filepath, nlohmann::json const & config) {
    if (!config.is_object() || (!config.contains("parent_dir") && !config.contains("filename"))) {
        return filepath;
    }
    std::filesystem::path const base(filepath);
    std::string parent_dir = base.parent_path().string();
    std::string filename = base.filename().string();
    if (config.contains("parent_dir")) {
        parent_dir = config["parent_dir"].get<std::string>();
    }
    if (config.contains("filename")) {
        filename = config["filename"].get<std::string>();
    }
    return (std::filesystem::path(parent_dir) / filename).string();
}

}// namespace

LoadResult CSVLoader::load(std::string const & filepath,
                           DM_DataType dataType,
                           nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Line:
            return loadLineDataCSV(filepath, config);
        case DM_DataType::Points: {
            // Check if DLC format
            std::string const csv_layout = config.value("csv_layout", "");
            std::string const format = config.value("format", "csv");
            if (csv_layout == "dlc" || format == "dlc_csv") {
                return loadPointDataDLC(filepath, config);
            }
            return loadPointDataCSV(filepath, config);
        }
        case DM_DataType::Mask:
            return loadMaskDataCSV(filepath, config);
        case DM_DataType::Analog:
            return loadAnalogCSV(filepath, config);
        case DM_DataType::DigitalEvent:
            return loadDigitalEventCSV(filepath, config);
        case DM_DataType::DigitalInterval: {
            // Check for binary_state layout
            std::string const csv_layout = config.value("csv_layout", "intervals");
            std::string const format = config.value("format", "csv");
            bool const has_binary_state_keys =
                    config.is_object() &&
                    (config.contains("header_lines_to_skip") ||
                     config.contains("binary_threshold") ||
                     config.contains("data_column"));
            if (csv_layout == "binary_state" || format == "csv_binary_state" || has_binary_state_keys) {
                return loadDigitalIntervalBinaryState(filepath, config);
            }
            return loadDigitalIntervalCSV(filepath, config);
        }
        case DM_DataType::Time:
            return loadTimeFrameBinaryStateCSV(filepath, config);
        case DM_DataType::Tensor:
            return loadTensorDataCSV(filepath, config);
        default:
            return LoadResult("CSVLoader does not support data type: " +
                              std::to_string(static_cast<int>(dataType)));
    }
}

bool CSVLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    // Support CSV format for all supported data types
    if (format == "csv") {
        return dataType == DM_DataType::Line ||
               dataType == DM_DataType::Points ||
               dataType == DM_DataType::Mask ||
               dataType == DM_DataType::Analog ||
               dataType == DM_DataType::DigitalEvent ||
               dataType == DM_DataType::DigitalInterval ||
               dataType == DM_DataType::Tensor;
    }

    // Support dlc_csv format for Points (legacy compatibility)
    if (format == "dlc_csv" && dataType == DM_DataType::Points) {
        return true;
    }

    // Support csv_multi directory format for DigitalEvent and Line
    if (format == "csv_multi" &&
        (dataType == DM_DataType::DigitalEvent || dataType == DM_DataType::Line)) {
        return true;
    }

    // Support csv_binary_state format for DigitalInterval and Time
    if (format == "csv_binary_state" &&
        (dataType == DM_DataType::DigitalInterval || dataType == DM_DataType::Time)) {
        return true;
    }

    return false;
}

bool CSVLoader::supportsBatchLoading(std::string const & format,
                                     DM_DataType dataType) const {
    if (format == "csv_multi") {
        return dataType == DM_DataType::DigitalEvent;
    }

    if (format == "csv_binary_state") {
        return dataType == DM_DataType::DigitalInterval;
    }

    if (format != "csv" && format != "dlc_csv") {
        return false;
    }

    // Batch loading supported for:
    // - DigitalEvent (multiple series per identifier)
    // - DigitalInterval (multiple columns with binary_state layout)
    // - Points with DLC format (multiple bodyparts)
    return dataType == DM_DataType::DigitalEvent ||
           dataType == DM_DataType::DigitalInterval ||
           dataType == DM_DataType::Points;
}

BatchLoadResult CSVLoader::loadBatch(std::string const & filepath,
                                     DM_DataType dataType,
                                     nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::DigitalEvent:
            return loadDigitalEventCSVBatch(filepath, config);
        case DM_DataType::DigitalInterval: {
            // Check for binary_state layout with all_columns (or explicit csv_binary_state format)
            std::string const csv_layout = config.value("csv_layout", "intervals");
            std::string const format = config.value("format", "csv");
            bool const all_columns = config.value("all_columns", false);

            if ((csv_layout == "binary_state" && all_columns) || format == "csv_binary_state") {
                return loadDigitalIntervalBinaryStateBatch(filepath, config);
            }
            // Fall through to single load
            auto result = load(filepath, dataType, config);
            if (result.success) {
                return BatchLoadResult::fromVector({std::move(result)});
            }
            return BatchLoadResult::error(result.error_message);
        }
        case DM_DataType::Points: {
            // Check if DLC format with all_bodyparts
            std::string const csv_layout = config.value("csv_layout", "");
            std::string const format = config.value("format", "csv");
            bool const all_bodyparts = config.value("all_bodyparts", false);

            if ((csv_layout == "dlc" || format == "dlc_csv") && all_bodyparts) {
                return loadPointDataDLCBatch(filepath, config);
            }
            // Fall through to single load
            auto result = load(filepath, dataType, config);
            if (result.success) {
                return BatchLoadResult::fromVector({std::move(result)});
            }
            return BatchLoadResult::error(result.error_message);
        }
        default: {
            // Fall back to single load for other types
            auto result = load(filepath, dataType, config);
            if (result.success) {
                return BatchLoadResult::fromVector({std::move(result)});
            }
            return BatchLoadResult::error(result.error_message);
        }
    }
}

LoadResult CSVLoader::save(std::string const & filepath,
                           DM_DataType dataType,
                           nlohmann::json const & config,
                           void const * data) const {
    if (!data) {
        return LoadResult("Data pointer is null");
    }

    switch (dataType) {
        case DM_DataType::Line:
            return saveLineDataCSV(filepath, config, data);
        case DM_DataType::Points:
            return savePointDataCSV(filepath, config, data);
        case DM_DataType::Analog:
            return saveAnalogCSV(filepath, config, data);
        case DM_DataType::DigitalEvent:
            return saveDigitalEventCSV(filepath, config, data);
        case DM_DataType::DigitalInterval:
            return saveDigitalIntervalCSV(filepath, config, data);
        case DM_DataType::Mask:
            return saveMaskDataCSV(filepath, config, data);
        case DM_DataType::Tensor:
            return saveTensorDataCSV(filepath, config, data);
        default:
            return LoadResult("CSVLoader does not support saving data type: " +
                              std::to_string(static_cast<int>(dataType)));
    }
}

std::string CSVLoader::getLoaderName() const {
    return "CSVFormatLoader (Line/Points/Mask/Analog/DigitalEvent/DigitalInterval)";
}

// ============================================================================
// LineData Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadLineDataCSV(std::string const & filepath,
                                      nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        std::vector<std::pair<TimeFrameIndex, Line2D>> line_map;
        std::optional<int> opt_width;
        std::optional<int> opt_height;

        bool const is_multi_file = obj.value("multi_file", false) ||
                                   obj.value("format", "") == "csv_multi" ||
                                   std::filesystem::is_directory(filepath);
        if (is_multi_file) {
            auto fmt_result = parseJson<CSVMultiFileLineLoadFormat>(obj);
            if (!fmt_result) {
                auto const err = fmt_result.error();
                return LoadResult("CSVMultiFileLineLoader parsing failed: " +
                                  std::string(err ? err->what() : "unknown error"));
            }

            auto const & fmt = fmt_result.value();
            if (auto err = parameter_schema::detail::validateFields(fmt)) {
                return LoadResult("CSVMultiFileLineLoader validation failed: " + *err);
            }

            if (fmt.width.has_value()) opt_width = fmt.width->value;
            if (fmt.height.has_value()) opt_height = fmt.height->value;
            line_map = ::load(filepath, fmt);
        } else {
            auto fmt_result = parseJson<CSVSingleFileLineLoadFormat>(obj);
            if (!fmt_result) {
                auto const err = fmt_result.error();
                return LoadResult("CSVSingleFileLineLoader parsing failed: " +
                                  std::string(err ? err->what() : "unknown error"));
            }

            auto const & fmt = fmt_result.value();
            if (auto err = parameter_schema::detail::validateFields(fmt)) {
                return LoadResult("CSVSingleFileLineLoader validation failed: " + *err);
            }

            if (fmt.width.has_value()) opt_width = fmt.width->value;
            if (fmt.height.has_value()) opt_height = fmt.height->value;
            line_map = ::load(filepath, fmt);
        }

        // Create LineData directly using the range constructor
        auto line_data = std::make_shared<LineData>(std::move(line_map));

        // Apply image size if specified (new-style height/width first, fall back to legacy image_width/image_height)
        if (opt_width.has_value() && opt_height.has_value()) {
            line_data->setImageSize(ImageSize{*opt_width, *opt_height});
        } else if (obj.contains("image_width") && obj.contains("image_height")) {
            int const width = obj["image_width"];
            int const height = obj["image_height"];
            line_data->setImageSize(ImageSize{width, height});
        }

        return LoadResult(std::move(line_data));

    } catch (std::exception const & e) {
        return LoadResult("CSV line loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::saveLineDataCSV(std::string const & filepath,
                                      nlohmann::json const & config,
                                      void const * data) {
    try {
        auto const * line_data = static_cast<LineData const *>(data);
        nlohmann::json const normalized = normalizeSaveConfig(config);

        bool const has_explicit_save_type = normalized.contains("save_type");
        std::string const save_type = normalized.value("save_type", "single");
        bool const is_multi =
                (save_type == "multi") ||
                (!has_explicit_save_type &&
                 (normalized.value("format", "") == "csv_multi" ||
                  normalized.contains("frame_id_padding") ||
                  normalized.contains("overwrite_existing") ||
                  std::filesystem::is_directory(filepath)));

        if (is_multi) {
            auto fmt_result = parseJson<CSVMultiFileLineSaveFormat>(normalized);
            if (!fmt_result) {
                auto const err = fmt_result.error();
                return LoadResult("CSV multi-file line save parsing failed: " +
                                  std::string(err ? err->what() : "unknown error"));
            }

            auto const & fmt = fmt_result.value();
            if (auto err = parameter_schema::detail::validateFields(fmt)) {
                return LoadResult("CSV multi-file line save validation failed: " + *err);
            }

            std::string const target_dir =
                    normalized.contains("parent_dir") ? normalized["parent_dir"].get<std::string>() : filepath;
            bool const ok = ::save(target_dir, line_data, fmt);
            if (!ok) {
                return LoadResult("CSV multi-file line save failed: I/O error writing files");
            }
        } else if (save_type == "single") {
            auto fmt_result = parseJson<CSVSingleFileLineSaveFormat>(normalized);
            if (!fmt_result) {
                auto const err = fmt_result.error();
                return LoadResult("CSV line save parsing failed: " +
                                  std::string(err ? err->what() : "unknown error"));
            }

            auto const & fmt = fmt_result.value();
            if (auto err = parameter_schema::detail::validateFields(fmt)) {
                return LoadResult("CSV line save validation failed: " + *err);
            }

            std::string const target_path = resolveLegacySavePath(filepath, config);
            bool const ok = ::save(target_path, line_data, fmt);
            if (!ok) {
                return LoadResult("CSV line save failed: I/O error writing file");
            }
        } else {
            return LoadResult("Unsupported CSV save_type: " + save_type);
        }

        LoadResult result;
        result.success = true;
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV line save failed: " + std::string(e.what()));
    }
}

// ============================================================================
// PointData Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadPointDataCSV(std::string const & filepath,
                                       nlohmann::json const & config) {
    try {
        auto opts_result = parseJson<CSVPointLoaderOptions>(config);

        if (!opts_result) {
            return LoadResult("CSVPointLoader parsing failed: " +
                              std::string(opts_result.error()->what()));
        }

        auto opts = opts_result.value();
        opts.filepath = filepath;

        if (auto err = ::validate(opts)) {
            return LoadResult("CSVPointLoader validation failed: " + *err);
        }

        auto point_map = ::load(opts);

        auto point_data = std::make_shared<PointData>(point_map);

        // Apply image size if specified in loader options
        if (opts.height.has_value() && opts.width.has_value()) {
            point_data->setImageSize(ImageSize{*opts.width, *opts.height});
        } else if (config.contains("image_width") && config.contains("image_height")) {
            int const width = config["image_width"];
            int const height = config["image_height"];
            point_data->setImageSize(ImageSize{width, height});
        }

        std::cout << "CSVLoader: Loaded " << point_map.size()
                  << " point frames from " << filepath << std::endl;

        return LoadResult(std::move(point_data));

    } catch (std::exception const & e) {
        return LoadResult("CSV point loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::loadPointDataDLC(std::string const & filepath,
                                       nlohmann::json const & config) {
    try {
        // Add filepath to config for reflection parsing
        nlohmann::json config_with_filepath = config;
        config_with_filepath["filepath"] = filepath;

        auto opts_result = parseJson<DLCPointLoaderOptions>(config_with_filepath);

        if (!opts_result) {
            return LoadResult("DLCPointLoader parsing failed: " +
                              std::string(opts_result.error()->what()));
        }

        auto opts = opts_result.value();
        if (auto err = ::validate(opts)) {
            return LoadResult("DLCPointLoader validation failed: " + *err);
        }

        // Check for specific bodypart
        std::string const bodypart = config.value("bodypart", "");

        auto all_bodyparts = load_dlc_csv(opts);

        if (all_bodyparts.empty()) {
            return LoadResult("No bodyparts found in DLC file: " + filepath);
        }

        if (!bodypart.empty()) {
            // Return specific bodypart
            auto it = all_bodyparts.find(bodypart);
            if (it == all_bodyparts.end()) {
                return LoadResult("Bodypart '" + bodypart + "' not found in DLC file");
            }
            auto point_data = std::make_shared<PointData>(it->second);
            if (opts.height.has_value() && opts.width.has_value()) {
                point_data->setImageSize(ImageSize{*opts.width, *opts.height});
            } else if (config.contains("image_width") && config.contains("image_height")) {
                point_data->setImageSize(ImageSize{config["image_width"].get<int>(), config["image_height"].get<int>()});
            }
            std::cout << "CSVLoader: Loaded DLC bodypart '" << bodypart
                      << "' with " << it->second.size() << " frames" << std::endl;
            return LoadResult(std::move(point_data));
        }

        // Return first bodypart
        auto const & first = all_bodyparts.begin();
        auto point_data = std::make_shared<PointData>(first->second);
        if (opts.height.has_value() && opts.width.has_value()) {
            point_data->setImageSize(ImageSize{*opts.width, *opts.height});
        } else if (config.contains("image_width") && config.contains("image_height")) {
            point_data->setImageSize(ImageSize{config["image_width"].get<int>(), config["image_height"].get<int>()});
        }
        std::cout << "CSVLoader: Loaded first DLC bodypart '" << first->first
                  << "' with " << first->second.size() << " frames" << std::endl;
        return LoadResult(std::move(point_data));

    } catch (std::exception const & e) {
        return LoadResult("DLC point loading failed: " + std::string(e.what()));
    }
}

BatchLoadResult CSVLoader::loadPointDataDLCBatch(std::string const & filepath,
                                                 nlohmann::json const & config) {
    try {
        // Add filepath to config for reflection parsing
        nlohmann::json config_with_filepath = config;
        config_with_filepath["filepath"] = filepath;

        auto opts_result = parseJson<DLCPointLoaderOptions>(config_with_filepath);

        if (!opts_result) {
            return BatchLoadResult::error("DLCPointLoader parsing failed: " +
                                          std::string(opts_result.error()->what()));
        }

        auto opts = opts_result.value();
        if (auto err = ::validate(opts)) {
            return BatchLoadResult::error("DLCPointLoader validation failed: " + *err);
        }

        auto all_bodyparts = load_dlc_csv(opts);

        if (all_bodyparts.empty()) {
            return BatchLoadResult::error("No bodyparts found in DLC file: " + filepath);
        }

        std::vector<LoadResult> results;
        results.reserve(all_bodyparts.size());

        for (auto & [name, point_map]: all_bodyparts) {
            auto point_data = std::make_shared<PointData>(point_map);
            LoadResult lr(std::move(point_data));
            lr.name = name;// Set bodypart name
            results.push_back(std::move(lr));
        }

        std::cout << "CSVLoader: Batch loaded " << results.size()
                  << " DLC bodyparts from " << filepath << std::endl;

        return BatchLoadResult::fromVector(std::move(results));

    } catch (std::exception const & e) {
        return BatchLoadResult::error("DLC batch loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::savePointDataCSV(std::string const & filepath,
                                       nlohmann::json const & config,
                                       void const * data) {
    try {
        auto const * point_data = static_cast<PointData const *>(data);

        CSVPointSaverOptions save_opts;

        std::filesystem::path const path(filepath);
        save_opts.parent_dir = path.parent_path().string();
        save_opts.filename = path.filename().string();

        if (config.contains("parent_dir")) save_opts.parent_dir = config["parent_dir"];
        if (config.contains("filename")) save_opts.filename = config["filename"];
        if (config.contains("delimiter")) save_opts.delimiter = config["delimiter"];
        if (config.contains("line_delim")) save_opts.line_delim = config["line_delim"];
        if (config.contains("save_header")) save_opts.save_header = config["save_header"];
        if (config.contains("header")) save_opts.header = config["header"];

        bool const ok = ::save(point_data, save_opts);
        if (!ok) {
            return LoadResult("CSV point save failed: I/O error writing file");
        }

        LoadResult result;
        result.success = true;
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV point save failed: " + std::string(e.what()));
    }
}

// ============================================================================
// AnalogTimeSeries Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadAnalogCSV(std::string const & filepath,
                                    nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<CSVAnalogLoadFormat>(obj);

        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSVAnalogLoader parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSVAnalogLoader validation failed: " + *err);
        }

        auto analog_series = ::load(filepath, fmt);

        if (!analog_series) {
            return LoadResult("No data loaded from CSV file: " + filepath);
        }

        std::cout << "CSVLoader: Loaded analog time series from " << filepath << std::endl;

        return LoadResult(std::move(analog_series));

    } catch (std::exception const & e) {
        return LoadResult("CSV analog loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::saveAnalogCSV(std::string const & filepath,
                                    nlohmann::json const & config,
                                    void const * data) {
    try {
        auto const * analog_data = static_cast<AnalogTimeSeries const *>(data);

        auto fmt_result = parseJson<CSVAnalogSaveFormat>(normalizeSaveConfig(config));
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV analog save parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV analog save validation failed: " + *err);
        }

        std::string const target_path = resolveLegacySavePath(filepath, config);
        bool const ok = ::save(target_path, analog_data, fmt);
        if (!ok) {
            return LoadResult("CSV analog save failed: I/O error writing file");
        }

        LoadResult result;
        result.success = true;
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV analog save failed: " + std::string(e.what()));
    }
}

// ============================================================================
// DigitalEventSeries Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadDigitalEventCSV(std::string const & filepath,
                                          nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<CSVEventLoadFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV digital event parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto fmt = fmt_result.value();
        // For single load, don't use identifier column
        fmt.identifier_column = -1;

        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV digital event validation failed: " + *err);
        }

        auto loaded_series = ::load(filepath, fmt);

        if (loaded_series.empty()) {
            return LoadResult("No data loaded from CSV file: " + filepath);
        }

        std::cout << "CSVLoader: Loaded digital event series from " << filepath << std::endl;

        return LoadResult(std::move(loaded_series[0]));

    } catch (std::exception const & e) {
        return LoadResult("CSV digital event loading failed: " + std::string(e.what()));
    }
}

BatchLoadResult CSVLoader::loadDigitalEventCSVBatch(std::string const & filepath,
                                                    nlohmann::json const & config) {
    try {
        nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
        bool const is_multi_file = obj.value("multi_file", false) ||
                                   obj.value("format", "") == "csv_multi" ||
                                   std::filesystem::is_directory(filepath);
        if (is_multi_file) {
            auto fmt_result = parseJson<CSVEventMultiFileLoadFormat>(obj);
            if (!fmt_result) {
                auto const err = fmt_result.error();
                return BatchLoadResult::error(
                        "CSV digital event multi-file parsing failed: " +
                        std::string(err ? err->what() : "unknown error"));
            }

            auto const & fmt = fmt_result.value();
            if (auto err = parameter_schema::detail::validateFields(fmt)) {
                return BatchLoadResult::error("CSV digital event multi-file validation failed: " + *err);
            }

            auto loaded_entries = ::load(filepath, fmt);

            if (loaded_entries.empty()) {
                return BatchLoadResult::error("No data loaded from directory: " + filepath);
            }

            bool const append_filename = obj.value("append_filename", false);

            std::vector<LoadResult> results;
            results.reserve(loaded_entries.size());

            for (auto & entry: loaded_entries) {
                LoadResult load_result(std::move(entry.series));
                if (append_filename) {
                    load_result.name = entry.file_stem;
                }
                results.emplace_back(std::move(load_result));
            }

            std::cout << "CSVLoader: Batch loaded " << results.size()
                      << " digital event series from directory " << filepath << std::endl;

            return BatchLoadResult::fromVector(std::move(results));
        }

        if (obj.contains("label_column") && !obj.contains("identifier_column")) {
            obj["identifier_column"] = obj["label_column"];// alias
        }

        auto fmt_result = parseJson<CSVEventLoadFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return BatchLoadResult::error("CSV digital event batch parsing failed: " +
                                          std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return BatchLoadResult::error("CSV digital event batch validation failed: " + *err);
        }

        auto loaded_series = ::load(filepath, fmt);

        if (loaded_series.empty()) {
            return BatchLoadResult::error("No data loaded from CSV file: " + filepath);
        }

        std::vector<LoadResult> results;
        results.reserve(loaded_series.size());

        for (auto & series: loaded_series) {
            results.emplace_back(std::move(series));
        }

        std::cout << "CSVLoader: Batch loaded " << results.size()
                  << " digital event series from " << filepath << std::endl;

        return BatchLoadResult::fromVector(std::move(results));

    } catch (std::exception const & e) {
        return BatchLoadResult::error("CSV digital event batch loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::saveDigitalEventCSV(std::string const & filepath,
                                          nlohmann::json const & config,
                                          void const * data) {
    try {
        auto const * event_data = static_cast<DigitalEventSeries const *>(data);

        auto fmt_result = parseJson<CSVEventSaveFormat>(normalizeSaveConfig(config));
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV digital event save parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV digital event save validation failed: " + *err);
        }

        std::string const target_path = resolveLegacySavePath(filepath, config);
        bool const ok = ::save(target_path, event_data, fmt);
        if (!ok) {
            return LoadResult("CSV digital event save failed: write error");
        }

        LoadResult result;
        result.success = true;
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV digital event save failed: " + std::string(e.what()));
    }
}

// ============================================================================
// DigitalIntervalSeries Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadDigitalIntervalCSV(std::string const & filepath,
                                             nlohmann::json const & config) {
    try {
        if (!std::filesystem::exists(filepath)) {
            return LoadResult("CSV digital interval loading failed: file not found: " + filepath);
        }

        nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
        // Legacy compatibility for CSVPairColumnOptions JSON keys
        if (obj.contains("skip_header") && !obj.contains("has_header")) {
            obj["has_header"] = obj["skip_header"];
        }
        if (obj.value("flip_column_order", false) &&
            !obj.contains("start_column") && !obj.contains("end_column")) {
            obj["start_column"] = 1;
            obj["end_column"] = 0;
        }

        auto fmt_result = parseJson<CSVIntervalLoadFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV digital interval parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV digital interval validation failed: " + *err);
        }

        auto intervals = ::load(filepath, fmt);

        std::cout << "CSVLoader: Loaded " << intervals.size()
                  << " intervals from " << filepath << std::endl;

        return LoadResult(std::make_shared<DigitalIntervalSeries>(intervals));

    } catch (std::exception const & e) {
        return LoadResult("CSV digital interval loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::saveDigitalIntervalCSV(std::string const & filepath,
                                             nlohmann::json const & config,
                                             void const * data) {
    try {
        auto const * interval_data = static_cast<DigitalIntervalSeries const *>(data);

        auto fmt_result = parseJson<CSVIntervalSaveFormat>(normalizeSaveConfig(config));
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV digital interval save parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV digital interval save validation failed: " + *err);
        }

        std::string const target_path = resolveLegacySavePath(filepath, config);
        bool const ok = ::save(target_path, interval_data, fmt);

        LoadResult result;
        result.success = ok;
        if (!ok) {
            result.error_message = "CSV digital interval save failed: write error";
        }
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV digital interval save failed: " + std::string(e.what()));
    }
}

// ============================================================================
// DigitalIntervalSeries & TimeFrame Binary State Layout Loading
// ============================================================================

LoadResult CSVLoader::loadDigitalIntervalBinaryState(std::string const & filepath,
                                                     nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<MultiColumnBinaryCSVLoadFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("MultiColumnBinaryCSVLoader parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("MultiColumnBinaryCSVLoader validation failed: " + *err);
        }

        auto interval_series = ::load(filepath, fmt);

        if (!interval_series) {
            return LoadResult("Failed to load binary state intervals from " + filepath);
        }

        std::cout << "CSVLoader: Loaded " << interval_series->size()
                  << " intervals from binary state column " << fmt.data_column.value
                  << " in " << filepath << std::endl;

        return LoadResult(interval_series);

    } catch (std::exception const & e) {
        return LoadResult("CSV binary state interval loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::loadTimeFrameBinaryStateCSV(std::string const & filepath,
                                                  nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<MultiColumnBinaryCSVTimeFrameFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("MultiColumnBinaryCSVTimeFrame parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("MultiColumnBinaryCSVTimeFrame validation failed: " + *err);
        }

        auto tf = ::load(filepath, fmt);
        if (!tf) {
            return LoadResult("Failed to load TimeFrame from binary state CSV: " + filepath);
        }

        return LoadResult(std::move(tf));

    } catch (std::exception const & e) {
        return LoadResult("CSV binary state TimeFrame loading failed: " + std::string(e.what()));
    }
}

BatchLoadResult CSVLoader::loadDigitalIntervalBinaryStateBatch(std::string const & filepath,
                                                               nlohmann::json const & config) {
    try {
        // Get column names to determine how many data columns exist
        int const header_lines = config.value("header_lines_to_skip", 5);
        std::string const delimiter = config.value("delimiter", "\t");
        int const time_column = config.value("time_column", 0);

        auto column_names = getColumnNames(filepath, header_lines, delimiter);

        if (column_names.empty()) {
            return BatchLoadResult::error("Failed to read column names from " + filepath);
        }

        std::cout << "CSVLoader: Found " << column_names.size()
                  << " columns in binary state file" << std::endl;

        std::vector<LoadResult> results;

        // Load each data column (skip time column)
        for (size_t col = 0; col < column_names.size(); ++col) {
            if (static_cast<int>(col) == time_column) {
                continue;// Skip the time column
            }

            // Create config for this column
            nlohmann::json col_config = config;
            col_config["data_column"] = static_cast<int>(col);

            auto result = loadDigitalIntervalBinaryState(filepath, col_config);

            if (result.success) {
                // Set the name from column header
                result.name = column_names[col];
                results.push_back(std::move(result));

                std::cout << "CSVLoader: Loaded column '" << column_names[col]
                          << "' (index " << col << ")" << std::endl;
            } else {
                std::cerr << "CSVLoader: Failed to load column '" << column_names[col]
                          << "': " << result.error_message << std::endl;
            }
        }

        if (results.empty()) {
            return BatchLoadResult::error("No data columns could be loaded from " + filepath);
        }

        std::cout << "CSVLoader: Batch loaded " << results.size()
                  << " interval series from " << filepath << std::endl;

        return BatchLoadResult::fromVector(std::move(results));

    } catch (std::exception const & e) {
        return BatchLoadResult::error("CSV binary state batch loading failed: " + std::string(e.what()));
    }
}

// ============================================================================
// MaskData Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadMaskDataCSV(std::string const & filepath,
                                      nlohmann::json const & config) {
    try {
        CSVMaskRLELoaderOptions opts;
        opts.filepath = filepath;

        if (config.contains("delimiter")) {
            opts.delimiter = config["delimiter"].get<std::string>();
        }
        if (config.contains("rle_delimiter")) {
            opts.rle_delimiter = config["rle_delimiter"].get<std::string>();
        }
        if (config.contains("has_header")) {
            opts.has_header = config["has_header"].get<bool>();
        }
        if (config.contains("header_identifier")) {
            opts.header_identifier = config["header_identifier"].get<std::string>();
        }
        if (config.contains("height")) {
            opts.height = config["height"].get<int>();
        }
        if (config.contains("width")) {
            opts.width = config["width"].get<int>();
        }

        if (auto err = ::validate(opts)) {
            return LoadResult("CSVMaskRLELoader validation failed: " + *err);
        }

        auto mask_map = ::load(opts);

        auto mask_data = std::make_shared<MaskData>();
        for (auto & [time, masks]: mask_map) {
            for (auto & mask: masks) {
                mask_data->addAtTime(time, std::move(mask), NotifyObservers::No);
            }
        }

        // Apply image size if specified in config
        // Check new-style height/width fields first, fall back to legacy image_width/image_height
        if (config.contains("height") && config.contains("width")) {
            int const width = config["width"];
            int const height = config["height"];
            mask_data->setImageSize(ImageSize{width, height});
        } else if (config.contains("image_width") && config.contains("image_height")) {
            int const width = config["image_width"];
            int const height = config["image_height"];
            mask_data->setImageSize(ImageSize{width, height});
        }

        std::cout << "CSVLoader: Loaded mask data (RLE) from " << filepath << std::endl;

        return LoadResult(std::move(mask_data));

    } catch (std::exception const & e) {
        return LoadResult("CSV mask RLE loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::saveMaskDataCSV(std::string const & filepath,
                                      nlohmann::json const & config,
                                      void const * data) {
    try {
        auto const * mask_data = static_cast<MaskData const *>(data);

        CSVMaskRLESaverOptions save_opts;

        std::filesystem::path const path(filepath);
        save_opts.parent_dir = path.parent_path().string();
        save_opts.filename = path.filename().string();

        if (config.contains("parent_dir")) save_opts.parent_dir = config["parent_dir"];
        if (config.contains("filename")) save_opts.filename = config["filename"];
        if (config.contains("delimiter")) save_opts.delimiter = config["delimiter"];
        if (config.contains("rle_delimiter")) save_opts.rle_delimiter = config["rle_delimiter"];
        if (config.contains("save_header")) save_opts.save_header = config["save_header"];
        if (config.contains("header")) save_opts.header = config["header"];

        bool const ok = ::save(mask_data, save_opts);
        if (!ok) {
            return LoadResult("CSV mask RLE save failed: write error");
        }

        LoadResult result;
        result.success = true;
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV mask RLE save failed: " + std::string(e.what()));
    }
}

// ============================================================================
// Saver Info
// ============================================================================

std::vector<SaverInfo> CSVLoader::getSaverInfo() const {
    static std::string const kCsvSaveFilter = "CSV Files (*.csv);;All Files (*)";
    return {
            {.format = "csv",
             .data_type = DM_DataType::Points,
             .description = "CSV point data (frame, x, y)",
             .schema = getCSVPointSaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::Analog,
             .description = "CSV analog time series",
             .schema = getCSVAnalogSaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::DigitalEvent,
             .description = "CSV digital event timestamps",
             .schema = getCSVEventSaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::DigitalInterval,
             .description = "CSV digital intervals (start/end)",
             .schema = getCSVIntervalSaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::Mask,
             .description = "CSV mask RLE data",
             .schema = getCSVMaskRLESaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::Line,
             .description = "CSV line data (single file)",
             .schema = getCSVSingleFileLineSaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
            {.format = "csv_multi",
             .data_type = DM_DataType::Line,
             .description = "CSV line data (per-frame files in directory)",
             .schema = getCSVMultiFileLineSaverSchema(),
             .file_filter = "",
             .is_directory = true},
            {.format = "csv",
             .data_type = DM_DataType::Tensor,
             .description = "CSV tensor data (2D matrix)",
             .schema = getCSVTensorSaverSchema(),
             .file_filter = kCsvSaveFilter,
             .is_directory = false},
    };
}

std::vector<LoaderInfo> CSVLoader::getLoaderInfo() const {
    static std::string const kCsvLoadFilter = "CSV Files (*.csv *.txt);;All Files (*)";
    return {
            {.format = "csv",
             .data_type = DM_DataType::Analog,
             .description = "CSV analog time series",
             .supports_batch = false,
             .schema = getCSVAnalogLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::DigitalEvent,
             .description = "CSV digital event timestamps",
             .supports_batch = true,
             .schema = getCSVEventLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv_multi",
             .data_type = DM_DataType::DigitalEvent,
             .description = "CSV digital event directory (one file per series)",
             .supports_batch = true,
             .schema = getCSVEventMultiFileLoaderSchema(),
             .file_filter = "",
             .is_directory = true},
            {.format = "csv",
             .data_type = DM_DataType::DigitalInterval,
             .description = "CSV digital intervals (start/end)",
             .supports_batch = true,
             .schema = getCSVIntervalLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv_binary_state",
             .data_type = DM_DataType::DigitalInterval,
             .description = "CSV multi-column binary state intervals",
             .supports_batch = true,
             .schema = getMultiColumnBinaryCSVLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv_binary_state",
             .data_type = DM_DataType::Time,
             .description = "CSV multi-column binary state TimeFrame",
             .supports_batch = false,
             .schema = getMultiColumnBinaryCSVTimeFrameSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::Line,
             .description = "CSV line data (single file)",
             .supports_batch = false,
             .schema = getCSVSingleFileLineLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv_multi",
             .data_type = DM_DataType::Line,
             .description = "CSV line data (per-frame files in directory)",
             .supports_batch = false,
             .schema = getCSVMultiFileLineLoaderSchema(),
             .file_filter = "",
             .is_directory = true},
            {.format = "csv",
             .data_type = DM_DataType::Mask,
             .description = "CSV mask RLE data",
             .supports_batch = false,
             .schema = getCSVMaskRLELoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::Points,
             .description = "CSV point data (frame, x, y)",
             .supports_batch = false,
             .schema = getCSVPointLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
            {.format = "dlc_csv",
             .data_type = DM_DataType::Points,
             .description = "DeepLabCut multi-bodypart CSV point data",
             .supports_batch = true,
             .schema = getDLCPointLoaderSchema(),
             .file_filter = "CSV Files (*.csv);;All Files (*)",
             .is_directory = false},
            {.format = "csv",
             .data_type = DM_DataType::Tensor,
             .description = "CSV tensor data (2D matrix)",
             .supports_batch = false,
             .schema = getCSVTensorLoaderSchema(),
             .file_filter = kCsvLoadFilter,
             .is_directory = false},
    };
}

// ============================================================================
// TensorData Loading/Saving
// ============================================================================

LoadResult CSVLoader::loadTensorDataCSV(std::string const & filepath,
                                        nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = parseJson<CSVTensorLoadFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV tensor loading parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV tensor loading validation failed: " + *err);
        }

        auto tensor = ::load(filepath, fmt);
        if (!tensor) {
            return LoadResult("No data loaded from CSV file: " + filepath);
        }

        std::cout << "CSVLoader: Loaded tensor data from " << filepath << std::endl;

        return LoadResult(std::move(tensor));

    } catch (std::exception const & e) {
        return LoadResult("CSV tensor loading failed: " + std::string(e.what()));
    }
}

LoadResult CSVLoader::saveTensorDataCSV(std::string const & filepath,
                                        nlohmann::json const & config,
                                        void const * data) {
    try {
        auto const * tensor = static_cast<TensorData const *>(data);

        auto fmt_result = parseJson<CSVTensorSaveFormat>(normalizeSaveConfig(config));
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("CSV tensor save parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("CSV tensor save validation failed: " + *err);
        }

        std::string const target_path = resolveLegacySavePath(filepath, config);
        bool const ok = ::save(target_path, tensor, fmt);
        if (!ok) {
            return LoadResult("CSV tensor save failed: I/O error writing file");
        }

        LoadResult result;
        result.success = true;
        return result;

    } catch (std::exception const & e) {
        return LoadResult("CSV tensor save failed: " + std::string(e.what()));
    }
}

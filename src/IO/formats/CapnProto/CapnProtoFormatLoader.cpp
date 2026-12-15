#include "CapnProtoFormatLoader.hpp"

#include "../../core/FormatConfigValidation.hpp"
#include "Lines/Line_Data.hpp"
#include "linedata/Line_Data_Binary.hpp"
#include "linedata/Line_Data_Binary_Schema.hpp"

#include <iostream>
#include <nlohmann/json.hpp>

LoadResult CapnProtoFormatLoader::load(std::string const & filepath,
                                       DM_DataType dataType,
                                       nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Line:
            return loadLineDataCapnProto(filepath, config);

        default:
            return LoadResult("CapnProto loader does not support data type: " + std::to_string(static_cast<int>(dataType)));
    }
}

bool CapnProtoFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    // Support capnp and binary formats for LineData
    if ((format == "capnp" || format == "binary") && dataType == DM_DataType::Line) {
        return true;
    }

    // Could add support for other data types in the future
    return false;
}

LoadResult CapnProtoFormatLoader::save(std::string const & filepath,
                                       DM_DataType dataType,
                                       nlohmann::json const & /*config*/,
                                       void const * data) const {
    if (dataType != DM_DataType::Line) {
        return LoadResult("CapnProtoFormatLoader only supports saving LineData");
    }

    if (!data) {
        return LoadResult("Data pointer is null");
    }

    try {
        // Cast void pointer back to LineData
        auto const * line_data = static_cast<LineData const *>(data);

        if (::save(filepath, *line_data, CapnProtoLineFormat{})) {
            LoadResult result;
            result.success = true;
            return result;
        } else {
            return LoadResult("CapnProto save operation failed");
        }

    } catch (std::exception const & e) {
        return LoadResult("CapnProtoFormatLoader save failed: " + std::string(e.what()));
    }
}

std::string CapnProtoFormatLoader::getLoaderName() const {
    return "CapnProtoLoader";
}

std::optional<std::string> CapnProtoFormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    return io::validateLoadConfig<CapnProtoLineFormat>(
            *this, format, dataType, config, "CapnProtoLoader",
            [&config](CapnProtoLineFormat const &) -> std::optional<std::string> {
                if (!config.is_object()) {
                    return std::nullopt;
                }
                if (config.contains("image_width") &&
                    (!config["image_width"].is_number_integer() || config["image_width"].get<int>() <= 0)) {
                    return "CapnProtoLoader validation failed: image_width must be a positive integer";
                }
                if (config.contains("image_height") &&
                    (!config["image_height"].is_number_integer() || config["image_height"].get<int>() <= 0)) {
                    return "CapnProtoLoader validation failed: image_height must be a positive integer";
                }
                return std::nullopt;
            });
}

std::optional<std::string> CapnProtoFormatLoader::validateSaveConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    return io::validateSaveConfig<CapnProtoLineFormat>(
            *this, format, dataType, config, "CapnProtoLoader save");
}

std::vector<LoaderInfo> CapnProtoFormatLoader::getLoaderInfo() const {
    return {
            {.format = "capnp",
             .data_type = DM_DataType::Line,
             .description = "CapnProto binary line data",
             .supports_batch = false,
             .schema = getBinaryLineLoaderSchema(),
             .file_filter = "CapnProto Files (*.capnp *.bin);;All Files (*)",
             .is_directory = false},
    };
}

std::vector<SaverInfo> CapnProtoFormatLoader::getSaverInfo() const {
    return {
            {.format = "capnp",
             .data_type = DM_DataType::Line,
             .description = "CapnProto binary line data",
             .schema = getBinaryLineSaverSchema(),
             .file_filter = "CapnProto Files (*.capnp *.bin);;All Files (*)",
             .is_directory = false},
    };
}

LoadResult CapnProtoFormatLoader::loadLineDataCapnProto(std::string const & filepath,
                                                        nlohmann::json const & config) {
    try {
        auto loaded_line_data = ::load(filepath, CapnProtoLineFormat{});
        if (!loaded_line_data) {
            return LoadResult("Failed to load CapnProto LineData from: " + filepath);
        }

        // Extract the data map from the loaded LineData
        std::map<TimeFrameIndex, std::vector<Line2D>> line_map;
        for (auto const & time: loaded_line_data->getTimesWithData()) {
            auto line_view = loaded_line_data->getAtTime(time);
            std::vector<Line2D> const line_copy(line_view.begin(), line_view.end());
            line_map[time] = line_copy;
        }

        // Create LineData directly
        auto line_data = std::make_shared<LineData>(line_map);

        // Apply image size from the loaded data
        ImageSize const image_size = loaded_line_data->getImageSize();
        if (image_size.width > 0 && image_size.height > 0) {
            line_data->setImageSize(image_size);
        }

        // Apply image size override from config if specified
        if (config.contains("image_width") && config.contains("image_height")) {
            int const width = config["image_width"];
            int const height = config["image_height"];
            line_data->setImageSize(ImageSize{.width = width, .height = height});
        }

        return LoadResult(std::move(line_data));

    } catch (std::exception const & e) {
        return LoadResult("CapnProto loading failed: " + std::string(e.what()));
    }
}

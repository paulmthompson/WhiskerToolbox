#include "OpenCVFormatLoader.hpp"

#include "../../core/FormatConfigValidation.hpp"
#include "CoreUtilities/json_reflection.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "maskdata/Mask_Data_Image.hpp"
#include "maskdata/Mask_Data_Image_Schema.hpp"
#include "mediadata/Media_Data_Image.hpp"
#include "mediadata/Media_Data_Image_Schema.hpp"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <nlohmann/json.hpp>

namespace {

[[nodiscard]] nlohmann::json normalizeImageSequenceMediaConfig(nlohmann::json const & config) {
    nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();

    // Accept legacy JSON array for file_extensions (e.g. [".png", ".jpg"])
    if (obj.contains("file_extensions") && obj["file_extensions"].is_array()) {
        std::string joined;
        for (auto const & ext: obj["file_extensions"]) {
            if (!ext.is_string()) {
                continue;
            }
            if (!joined.empty()) {
                joined.push_back(',');
            }
            joined += ext.get<std::string>();
        }
        obj["file_extensions"] = joined;
    }

    // Accept case-insensitive display_format strings ("gray" / "color")
    if (obj.contains("display_format") && obj["display_format"].is_string()) {
        std::string fmt_str = obj["display_format"].get<std::string>();
        std::string lower = fmt_str;
        std::ranges::transform(lower, lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower == "gray") {
            obj["display_format"] = "Gray";
        } else if (lower == "color") {
            obj["display_format"] = "Color";
        }
    }

    return obj;
}

}// namespace

LoadResult OpenCVFormatLoader::load(std::string const & filepath,
                                    DM_DataType dataType,
                                    nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Mask:
            return loadMaskDataImage(filepath, config);

        case DM_DataType::Media:
            return loadMediaDataImage(filepath, config);

        default:
            return LoadResult("OpenCV loader does not support data type: " + std::to_string(static_cast<int>(dataType)));
    }
}

bool OpenCVFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    // Support image format for MaskData
    if (format == "image" && dataType == DM_DataType::Mask) {
        return true;
    }

    // Support image-sequence format (and legacy "images" alias) for MediaData
    if ((format == "image_sequence" || format == "images") && dataType == DM_DataType::Media) {
        return true;
    }

    return false;
}

LoadResult OpenCVFormatLoader::save(std::string const & filepath,
                                    DM_DataType dataType,
                                    nlohmann::json const & config,
                                    void const * data) const {
    if (dataType != DM_DataType::Mask) {
        return LoadResult("OpenCVFormatLoader only supports saving MaskData");
    }

    if (!data) {
        return LoadResult("Data pointer is null");
    }

    try {
        // Cast void pointer back to MaskData
        auto const * mask_data = static_cast<MaskData const *>(data);

        nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
        // Accept case-insensitive image_format strings (e.g. "png" -> "PNG")
        if (obj.contains("image_format") && obj["image_format"].is_string()) {
            std::string fmt_str = obj["image_format"].get<std::string>();
            std::ranges::transform(fmt_str, fmt_str.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            obj["image_format"] = fmt_str;
        }

        auto fmt_result = Neuralyzer::Reflection::parseJson<ImageMaskSaveFormat>(obj);
        if (!fmt_result) {
            return LoadResult("OpenCV image mask save parsing failed: " +
                              std::string(fmt_result.error().what()));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("OpenCV image mask save validation failed: " + *err);
        }

        if (::save(filepath, mask_data, fmt)) {
            LoadResult result;
            result.success = true;
            return result;
        } else {
            return LoadResult("OpenCV image mask save failed");
        }

    } catch (std::exception const & e) {
        return LoadResult("OpenCVFormatLoader save failed: " + std::string(e.what()));
    }
}

std::string OpenCVFormatLoader::getLoaderName() const {
    return "OpenCVFormatLoader";
}

std::optional<std::string> OpenCVFormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    if (dataType == DM_DataType::Media) {
        return io::validateLoadConfig<ImageSequenceMediaLoadFormat>(
                *this, format, dataType, normalizeImageSequenceMediaConfig(config),
                "OpenCV image-sequence media load",
                [](ImageSequenceMediaLoadFormat const & fmt) -> std::optional<std::string> {
                    return validateImageSequenceMediaLoadFormat(fmt);
                });
    }
    return io::validateLoadConfig<ImageMaskLoadFormat>(
            *this, format, dataType, config, "OpenCV image mask load");
}

std::optional<std::string> OpenCVFormatLoader::validateSaveConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
    if (obj.contains("image_format") && obj["image_format"].is_string()) {
        std::string fmt_str = obj["image_format"].get<std::string>();
        std::ranges::transform(fmt_str, fmt_str.begin(),
                               [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        obj["image_format"] = fmt_str;
    }
    return io::validateSaveConfig<ImageMaskSaveFormat>(
            *this, format, dataType, obj, "OpenCV image mask save");
}

std::vector<LoaderInfo> OpenCVFormatLoader::getLoaderInfo() const {
    return {
            {.format = "image",
             .data_type = DM_DataType::Mask,
             .description = "OpenCV binary image masks (one file per frame)",
             .supports_batch = false,
             .schema = getImageMaskLoaderSchema(),
             .file_filter = {},
             .is_directory = true},
            {.format = "image_sequence",
             .data_type = DM_DataType::Media,
             .description = "OpenCV image sequence directory (PNG, JPG, TIFF)",
             .supports_batch = false,
             .schema = getImageSequenceMediaLoaderSchema(),
             .file_filter = {},
             .is_directory = true},
    };
}

std::vector<SaverInfo> OpenCVFormatLoader::getSaverInfo() const {
    return {
            {.format = "image",
             .data_type = DM_DataType::Mask,
             .description = "OpenCV binary image masks (one file per frame)",
             .schema = getImageMaskSaverSchema(),
             .file_filter = {},
             .is_directory = true},
    };
}

LoadResult OpenCVFormatLoader::loadMaskDataImage(std::string const & filepath,
                                                 nlohmann::json const & config) {
    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = Neuralyzer::Reflection::parseJson<ImageMaskLoadFormat>(obj);
        if (!fmt_result) {
            return LoadResult("OpenCV image mask load parsing failed: " +
                              std::string(fmt_result.error().what()));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("OpenCV image mask load validation failed: " + *err);
        }

        auto loaded_mask_data = ::load(filepath, fmt);
        if (!loaded_mask_data) {
            return LoadResult("Failed to load image MaskData from: " + filepath);
        }

        // Apply image size override from config if specified
        if (obj.contains("image_width") && obj.contains("image_height")) {
            int const width = obj["image_width"];
            int const height = obj["image_height"];
            loaded_mask_data->setImageSize(ImageSize(width, height));
        }

        return LoadResult(std::move(loaded_mask_data));

    } catch (std::exception const & e) {
        return LoadResult("OpenCV image loading failed: " + std::string(e.what()));
    }
}

LoadResult OpenCVFormatLoader::loadMediaDataImage(std::string const & filepath,
                                                  nlohmann::json const & config) {
    try {
        nlohmann::json const obj = normalizeImageSequenceMediaConfig(config);
        auto fmt_result = Neuralyzer::Reflection::parseJson<ImageSequenceMediaLoadFormat>(obj);
        if (!fmt_result) {
            return LoadResult("OpenCV image-sequence media load parsing failed: " +
                              std::string(fmt_result.error().what()));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("OpenCV image-sequence media load validation failed: " + *err);
        }
        if (auto err = validateImageSequenceMediaLoadFormat(fmt)) {
            return LoadResult("OpenCV image-sequence media load validation failed: " + *err);
        }

        std::string load_error;
        auto loaded_media = loadImageSequenceMedia(filepath, fmt, &load_error);
        if (!loaded_media) {
            return LoadResult(load_error.empty()
                                      ? "Failed to load image-sequence MediaData from: " + filepath
                                      : load_error);
        }

        return LoadResult(std::move(loaded_media));
    } catch (std::exception const & e) {
        return LoadResult("OpenCV image-sequence media loading failed: " + std::string(e.what()));
    }
}

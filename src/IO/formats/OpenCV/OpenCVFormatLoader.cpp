#include "OpenCVFormatLoader.hpp"

#include "CoreUtilities/json_reflection.hpp"
#include "Masks/Mask_Data.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "maskdata/Mask_Data_Image.hpp"
#include "maskdata/Mask_Data_Image_Schema.hpp"

#include <algorithm>
#include <cctype>
#include <iostream>

LoadResult OpenCVFormatLoader::load(std::string const & filepath,
                                    DM_DataType dataType,
                                    nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Mask:
            return loadMaskDataImage(filepath, config);

        default:
            return LoadResult("OpenCV loader does not support data type: " + std::to_string(static_cast<int>(dataType)));
    }
}

bool OpenCVFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    // Support image format for MaskData
    if (format == "image" && dataType == DM_DataType::Mask) {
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
            std::transform(fmt_str.begin(), fmt_str.end(), fmt_str.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            obj["image_format"] = fmt_str;
        }

        auto fmt_result = Neuralyzer::Reflection::parseJson<ImageMaskSaveFormat>(obj);
        if (!fmt_result) {
            auto const err = fmt_result.error();
            return LoadResult("OpenCV image mask save parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return LoadResult("OpenCV image mask save validation failed: " + *err);
        }

        // Honor filepath (directory) directly; preserve legacy parent_dir override if provided
        std::string const target_dir =
                (obj.contains("parent_dir") && obj["parent_dir"].is_string())
                        ? obj["parent_dir"].get<std::string>()
                        : filepath;

        if (::save(target_dir, mask_data, fmt)) {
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

std::vector<LoaderInfo> OpenCVFormatLoader::getLoaderInfo() const {
    return {
            {.format = "image",
             .data_type = DM_DataType::Mask,
             .description = "OpenCV binary image masks (one file per frame)",
             .supports_batch = false,
             .schema = getImageMaskLoaderSchema(),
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
            auto const err = fmt_result.error();
            return LoadResult("OpenCV image mask load parsing failed: " +
                              std::string(err ? err->what() : "unknown error"));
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

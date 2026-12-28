/**
 * @file FFmpegFormatLoader.cpp
 * @brief Implementation of the FFmpeg `IFormatLoader` plugin for `MediaData`.
 */

#include "FFmpegFormatLoader.hpp"

#include "Media/Media_Data.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "Media/storage/VideoMediaStorage.hpp"

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <system_error>
#include <utility>

LoadResult FFmpegFormatLoader::load(std::string const & filepath,
                                    DM_DataType dataType,
                                    nlohmann::json const & /*config*/) const {
    if (dataType != DM_DataType::Media) {
        return LoadResult("FFmpegFormatLoader only supports DM_DataType::Media");
    }

    std::error_code ec;
    if (filepath.empty() || !std::filesystem::exists(filepath, ec) ||
        std::filesystem::is_directory(filepath, ec)) {
        return LoadResult("FFmpegFormatLoader: video file does not exist: " + filepath);
    }

    auto media = std::make_shared<MediaData>(MediaStorageWrapper{VideoMediaStorage{}});
    media->LoadMedia(filepath);
    if (media->getTotalFrameCount() <= 0) {
        return LoadResult("FFmpegFormatLoader: failed to open video file or video has 0 frames: " +
                          filepath);
    }

    return LoadResult(std::move(media));
}

bool FFmpegFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    return format == "video" && dataType == DM_DataType::Media;
}

std::vector<LoaderInfo> FFmpegFormatLoader::getLoaderInfo() const {
    return {
            {.format = "video",
             .data_type = DM_DataType::Media,
             .description = "FFmpeg video stream (MP4, AVI, MOV)",
             .supports_batch = false,
             .schema = ParameterSchema{},
             .file_filter = "Video Files (*.mp4 *.avi *.mov);;All Files (*)",
             .is_directory = false},
    };
}

std::string FFmpegFormatLoader::getLoaderName() const {
    return "FFmpegFormatLoader";
}

std::optional<std::string> FFmpegFormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    if (!supportsFormat(format, dataType)) {
        return getLoaderName() + " does not support loading format '" + format +
               "' for data type " + std::to_string(static_cast<int>(dataType));
    }
    if (!config.is_null() && !config.is_object()) {
        return "FFmpeg video load config must be a JSON object";
    }
    return std::nullopt;
}

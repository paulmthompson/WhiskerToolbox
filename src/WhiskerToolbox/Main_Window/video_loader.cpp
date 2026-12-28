/**
 * @file video_loader.cpp
 * @brief MainWindow convenience helpers routing media loading through `LoaderRegistry`.
 */

#include "video_loader.hpp"

#include "DataManager.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>

namespace {

[[nodiscard]] std::string formatForMediaType(MediaData::MediaType media_type) {
    switch (media_type) {
        case MediaData::MediaType::Video:
            return "video";
        case MediaData::MediaType::Images:
            return "image_sequence";
        case MediaData::MediaType::HDF5:
            return "hdf5";
    }
    return "video";
}

[[nodiscard]] std::string featureFlagForMediaType(MediaData::MediaType media_type) {
    switch (media_type) {
        case MediaData::MediaType::Video:
            return "ENABLE_FFMPEG";
        case MediaData::MediaType::HDF5:
            return "ENABLE_HDF5";
        case MediaData::MediaType::Images:
            return "ENABLE_OPENCV";
    }
    return "ENABLE_FFMPEG";
}

}// namespace

MediaLoadResult loadMediaData(MediaData::MediaType media_type, std::string const & file_path) {
    MediaLoadResult result;
    result.success = false;

    registerAllLoaders();
    auto & registry = LoaderRegistry::getInstance();
    std::string const format = formatForMediaType(media_type);

    if (!registry.isFormatSupported(format, DM_DataType::Media)) {
        result.error_message = "Requested media format '" + format +
                               "' is not available (rebuild with " +
                               featureFlagForMediaType(media_type) + "=ON)";
        return result;
    }

    try {
        LoadResult load_res = registry.tryLoad(
                format, DM_DataType::Media, file_path, nlohmann::json::object());
        if (!load_res.success) {
            result.error_message = load_res.error_message;
            return result;
        }

        if (!std::holds_alternative<std::shared_ptr<MediaData>>(load_res.data)) {
            result.error_message = "Media loader did not return a MediaData object";
            return result;
        }

        result.media_data = std::get<std::shared_ptr<MediaData>>(std::move(load_res.data));
        result.success = (result.media_data != nullptr);
        if (!result.success) {
            result.error_message = "Media loader returned null MediaData";
        }
    } catch (std::exception const & e) {
        result.error_message = "Exception during media loading: " + std::string(e.what());
    } catch (...) {
        result.error_message = "Unknown exception during media loading";
    }

    return result;
}

std::optional<MediaData::MediaType> detectMediaTypeFromExtension(std::string const & file_path) {
    auto const vid_path = std::filesystem::path(file_path);
    std::string extension = vid_path.extension().string();

    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (extension == ".mp4" || extension == ".avi" || extension == ".mov") {
        return MediaData::MediaType::Video;
    }
    if (extension == ".h5" || extension == ".hdf5" || extension == ".mat") {
        return MediaData::MediaType::HDF5;
    }
    if (extension == ".jpg" || extension == ".jpeg" || extension == ".png" ||
        extension == ".tiff" || extension == ".tif" || extension == ".bmp") {
        return MediaData::MediaType::Images;
    }

    return std::nullopt;
}

bool loadVideoData(std::string const & file_path, DataManager * data_manager) {
    auto const detected_type = detectMediaTypeFromExtension(file_path);
    if (!detected_type) {
        auto const vid_path = std::filesystem::path(file_path);
        std::cout << "Media file with extension " << vid_path.extension()
                  << " not supported\n";
        return false;
    }

    auto result = loadMediaData(*detected_type, file_path);
    if (!result.success) {
        std::cout << "Failed to load media data: " << result.error_message << '\n';
        return false;
    }

    data_manager->setData<MediaData>("media", result.media_data, TimeKey("time"));
    return true;
}

/**
 * @file VideoDataRegistration.cpp
 * @brief Static factory registration for FFmpeg-backed video `MediaData`.
 */

#include "Media/MediaDataFactory.hpp"
#include "Media/Media_Data.hpp"
#include "Media/Video_Data_Loader.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "Media/storage/VideoMediaStorage.hpp"

#include <nlohmann/json.hpp>

namespace {
// Register video media creator
REGISTER_MEDIA_TYPE(Video, []() -> std::shared_ptr<MediaData> {
    return std::make_shared<MediaData>(MediaStorageWrapper{VideoMediaStorage{}});
});

// Register video media loader
REGISTER_MEDIA_LOADER(Video, [](std::string const & file_path, nlohmann::json const & config) -> std::shared_ptr<MediaData> {
    static_cast<void>(config);// Suppress unused parameter warning for now
    return load_video_into_VideoData(file_path);
});
}// namespace

/**
 * @file ImageDataRegistration.cpp
 * @brief Static factory registration for OpenCV-backed image-sequence `MediaData`.
 */

#include "Media/IO/JSON/Image_Data_JSON.hpp"
#include "Media/MediaDataFactory.hpp"
#include "Media/Media_Data.hpp"
#include "Media/storage/ImageSequenceMediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

#include <nlohmann/json.hpp>

namespace {
// Register image-sequence media creator
REGISTER_MEDIA_TYPE(Images, []() -> std::shared_ptr<MediaData> {
    return std::make_shared<MediaData>(MediaStorageWrapper{ImageSequenceMediaStorage{}});
});

// Register image-sequence media loader
REGISTER_MEDIA_LOADER(Images, [](std::string const & file_path, nlohmann::json const & config) -> std::shared_ptr<MediaData> {
    return load_into_ImageData(file_path, config);
});
}// namespace

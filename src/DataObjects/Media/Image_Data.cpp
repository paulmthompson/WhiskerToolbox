/**
 * @file Image_Data.cpp
 * @brief Compatibility wrapper delegating `ImageData` to `ImageSequenceMediaStorage`.
 */

#include "Media/Image_Data.hpp"

#include "Media/storage/ImageSequenceMediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

ImageData::ImageData()
    : MediaData(MediaStorageWrapper{ImageSequenceMediaStorage{}}) {}

void ImageData::setImagePaths(std::vector<std::filesystem::path> const & image_paths) {
    if (auto * seq = mutableStorage().tryGetMutableAs<ImageSequenceMediaStorage>()) {
        seq->setImagePaths(image_paths);
    }
    setTotalFrameCount(static_cast<int>(image_paths.size()));
}

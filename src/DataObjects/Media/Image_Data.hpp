/**
 * @file Image_Data.hpp
 * @brief Compatibility wrapper constructing `MediaData` with `ImageSequenceMediaStorage`.
 *
 * Delegates all image-sequence indexing and frame decoding through `MediaData`'s
 * `MediaStorageWrapper` while preserving existing `ImageData` construction and
 * `setImagePaths()` call sites.
 *
 * @note Owns no frame storage of its own; state lives inside `ImageSequenceMediaStorage`.
 */

#ifndef NEURALYZER_IMAGE_DATA_HPP
#define NEURALYZER_IMAGE_DATA_HPP

#include "Media/Media_Data.hpp"

#include <filesystem>
#include <vector>

class ImageData : public MediaData {
public:
    ImageData();

    /**
     * @brief Set the image file paths directly without scanning a directory.
     */
    void setImagePaths(std::vector<std::filesystem::path> const & image_paths);
};

#endif// NEURALYZER_IMAGE_DATA_HPP

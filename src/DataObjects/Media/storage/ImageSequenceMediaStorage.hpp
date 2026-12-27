/**
 * @file ImageSequenceMediaStorage.hpp
 * @brief Image-sequence media storage backend backed by OpenCV image decoding.
 *
 * Indexes an ordered list of image file paths (either provided explicitly or discovered
 * from a directory) and decodes individual frames on demand into 8-bit or normalized
 * 32-bit float pixel buffers matching the requested `MediaDisplayFormat`.
 *
 * @note Owns only the ordered image path list and per-frame OpenCV decoding logic; does
 *       not own frame caching, observer notifications, container identity, or downstream
 *       image-processing chains.
 */

#ifndef NEURALYZER_IMAGE_SEQUENCE_MEDIA_STORAGE_HPP
#define NEURALYZER_IMAGE_SEQUENCE_MEDIA_STORAGE_HPP

#include "Media/storage/MediaStorageBase.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief Media storage backend reading individual frames from image files via OpenCV.
 */
class ImageSequenceMediaStorage : public MediaStorageBase<ImageSequenceMediaStorage> {
public:
    ImageSequenceMediaStorage() = default;

    /**
     * @brief Construct directly from an ordered list of image file paths.
     */
    explicit ImageSequenceMediaStorage(std::vector<std::filesystem::path> image_paths);

    /**
     * @brief Replace the ordered list of image file paths.
     */
    void setImagePaths(std::vector<std::filesystem::path> image_paths);

    /**
     * @brief Access the currently indexed image file paths.
     */
    [[nodiscard]] std::vector<std::filesystem::path> const & imagePaths() const noexcept {
        return _image_paths;
    }

    // ========== MediaStorageBase CRTP Implementation ==========

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::Images;
    }

    [[nodiscard]] int getTotalFrameCountImpl() const noexcept {
        return static_cast<int>(_image_paths.size());
    }

    [[nodiscard]] std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & path,
            MediaDisplayFormat format);

    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(
            int frame_id,
            MediaDisplayFormat format) const;

    [[nodiscard]] std::string getFrameIDImpl(int frame_id) const;

    [[nodiscard]] int getFrameIndexFromNumberImpl(int frame_id) const;

private:
    std::vector<std::filesystem::path> _image_paths;
};

#endif// NEURALYZER_IMAGE_SEQUENCE_MEDIA_STORAGE_HPP

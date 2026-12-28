/**
 * @file InMemoryMediaStorage.hpp
 * @brief Multi-frame in-memory media storage backend holding 8-bit or 32-bit float frames.
 *
 * Stores an ordered sequence of decoded frames directly in RAM without external file I/O
 * or third-party codec dependencies. Supports constructing synthetic or pre-decoded frame
 * stacks at either 8-bit unsigned integer or 32-bit float precision and serving individual
 * frames on demand through `MediaStorageBase`.
 *
 * @note Owns raw frame pixel vectors and their uniform `ImageSize` and `BitDepth`; does not
 *       perform file-system loading, display-format color conversion, or image processing.
 */

#ifndef NEURALYZER_IN_MEMORY_MEDIA_STORAGE_HPP
#define NEURALYZER_IN_MEMORY_MEDIA_STORAGE_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "Media/MediaStorage.hpp"
#include "Media/storage/MediaStorageBase.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

/**
 * @brief In-memory multi-frame media backend storing 8-bit or 32-bit pixel buffers.
 */
class InMemoryMediaStorage : public MediaStorageBase<InMemoryMediaStorage> {
public:
    explicit InMemoryMediaStorage(
            MediaStorage::BitDepth bit_depth = MediaStorage::BitDepth::Bit8) noexcept;

    /**
     * @brief Append an 8-bit frame.
     *
     * Switching from 32-bit to 8-bit clears any previously stored 32-bit frames and
     * updates the active bit depth and image dimensions.
     *
     * @note `_image_size` is latched from the first frame appended for the active bit depth;
     *       subsequent frames of the same bit depth are expected to share that uniform `ImageSize`.
     */
    void addImage8(MediaStorage::ImageData8 image_data, ImageSize image_size);

    /**
     * @brief Append a 32-bit float frame.
     *
     * Switching from 8-bit to 32-bit clears any previously stored 8-bit frames and
     * updates the active bit depth and image dimensions.
     *
     * @note `_image_size` is latched from the first frame appended for the active bit depth;
     *       subsequent frames of the same bit depth are expected to share that uniform `ImageSize`.
     */
    void addImage32(MediaStorage::ImageData32 image_data, ImageSize image_size);

    /**
     * @brief Append a frame of pixel type `std::uint8_t` or `float`.
     */
    template<typename PixelT>
        requires(std::is_same_v<PixelT, std::uint8_t> || std::is_same_v<PixelT, float>)
    void addImage(std::vector<PixelT> image_data, ImageSize image_size) {
        if constexpr (std::is_same_v<PixelT, std::uint8_t>) {
            addImage8(std::move(image_data), image_size);
        } else {
            addImage32(std::move(image_data), image_size);
        }
    }

    /**
     * @brief Remove all stored frames while preserving the active bit depth.
     */
    void clear() noexcept;

    [[nodiscard]] bool empty() const noexcept {
        return getTotalFrameCountImpl() == 0;
    }

    [[nodiscard]] ImageSize imageSize() const noexcept {
        return _image_size;
    }

    [[nodiscard]] MediaStorage::BitDepth bitDepth() const noexcept {
        return _bit_depth;
    }

    // ========== MediaStorageBase CRTP Implementation ==========

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::InMemory;
    }

    [[nodiscard]] int getTotalFrameCountImpl() const noexcept;

    [[nodiscard]] static std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & /*path*/,
            MediaDisplayFormat /*format*/) {
        return std::nullopt;
    }

    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(
            int frame_id,
            MediaDisplayFormat format);

    [[nodiscard]] std::string getFrameIDImpl(int frame_id) const;

    [[nodiscard]] int getFrameIndexFromNumberImpl(int frame_id) const;

private:
    MediaStorage::BitDepth _bit_depth{MediaStorage::BitDepth::Bit8};
    ImageSize _image_size{.width = 0, .height = 0};
    std::vector<MediaStorage::ImageData8> _frames_8bit;
    std::vector<MediaStorage::ImageData32> _frames_32bit;
};

#endif// NEURALYZER_IN_MEMORY_MEDIA_STORAGE_HPP

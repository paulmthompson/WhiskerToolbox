/**
 * @file HDF5MediaStorage.hpp
 * @brief HDF5 3D-volume media storage backend for `MediaData`.
 *
 * Loads a 3D `uint16_t` dataset (`[frames, height, width]`) from an HDF5 file into an
 * immutable shared pixel buffer and normalizes requested frames into 8-bit buffers on
 * demand. Sharing the read-only volume buffer allows worker clones to decode frames
 * independently without duplicating memory or re-reading the HDF5 file from disk.
 *
 * @note Owns only the HDF5 volume buffer and per-frame normalization; does not expose
 *       HDF5 headers in its public header, nor own frame caching or image processing.
 */

#ifndef NEURALYZER_HDF5_MEDIA_STORAGE_HPP
#define NEURALYZER_HDF5_MEDIA_STORAGE_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "Media/storage/MediaStorageBase.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief Media storage backend reading 3D `uint16_t` image stacks from HDF5 files.
 */
class HDF5MediaStorage : public MediaStorageBase<HDF5MediaStorage> {
public:
    HDF5MediaStorage() = default;

    /**
     * @brief Construct with a specific HDF5 3D dataset path (default: `"Data"`).
     */
    explicit HDF5MediaStorage(std::string dataset_key)
        : _dataset_key(std::move(dataset_key)) {}

    // ========== MediaStorageBase CRTP Implementation ==========

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::HDF5;
    }

    [[nodiscard]] int getTotalFrameCountImpl() const noexcept {
        return _total_frame_count;
    }

    [[nodiscard]] std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & path,
            MediaDisplayFormat format);

    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(
            int frame_id,
            MediaDisplayFormat format) const;

    [[nodiscard]] static std::string getFrameIDImpl(int frame_id);

    [[nodiscard]] static int getFrameIndexFromNumberImpl(int frame_id);

private:
    std::string _dataset_key{"Data"};
    std::shared_ptr<std::vector<std::uint16_t> const> _data;
    ImageSize _image_size{.width = 0, .height = 0};
    int _total_frame_count{0};
    std::uint16_t _max_val{65535};
};

#endif// NEURALYZER_HDF5_MEDIA_STORAGE_HPP

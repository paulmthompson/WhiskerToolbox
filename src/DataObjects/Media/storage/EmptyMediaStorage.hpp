/**
 * @file EmptyMediaStorage.hpp
 * @brief Zero-frame no-op media storage backend for default-constructed media containers.
 *
 * Provides a concrete `MediaStorageBase` implementation representing an unloaded or
 * placeholder media source so `MediaStorageWrapper` can default-construct into a valid,
 * non-null state without heap-allocating codec or image buffers.
 *
 * @note Owns no frame data or file handles; all load/decode operations return `std::nullopt`.
 */

#ifndef NEURALYZER_EMPTY_MEDIA_STORAGE_HPP
#define NEURALYZER_EMPTY_MEDIA_STORAGE_HPP

#include "Media/storage/MediaStorageBase.hpp"

#include <optional>
#include <string>

/**
 * @brief No-op media storage backend holding zero frames.
 */
class EmptyMediaStorage : public MediaStorageBase<EmptyMediaStorage> {
public:
    EmptyMediaStorage() = default;

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::Empty;
    }

    [[nodiscard]] static int getTotalFrameCountImpl() noexcept {
        return 0;
    }

    [[nodiscard]] static std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & /*path*/,
            MediaDisplayFormat /*format*/) {
        return std::nullopt;
    }

    [[nodiscard]] static std::optional<DecodedMediaFrame> loadFrameImpl(
            int /*frame_id*/,
            MediaDisplayFormat /*format*/) {
        return std::nullopt;
    }
};

#endif// NEURALYZER_EMPTY_MEDIA_STORAGE_HPP

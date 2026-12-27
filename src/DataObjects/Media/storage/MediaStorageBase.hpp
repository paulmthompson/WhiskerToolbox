/**
 * @file MediaStorageBase.hpp
 * @brief CRTP base class and value-result structs for `MediaData` storage backends.
 *
 * Defines the compile-time storage interface shared by all concrete media backends
 * (empty placeholder, in-memory frame buffers, image sequences, video decoders, and
 * HDF5 volumes). Backends return decoded pixel buffers and load metadata by value so
 * callers control caching and revision tracking without protected subclass callbacks.
 *
 * @note Owns only the CRTP storage contract and plain value structs (`MediaStorageType`,
 *       `MediaDisplayFormat`, `MediaLoadMetadata`, `DecodedMediaFrame`); does not own
 *       image-processing pipelines, observer notifications, container identity, or any
 *       codec or file-format library.
 */

#ifndef NEURALYZER_MEDIA_STORAGE_BASE_HPP
#define NEURALYZER_MEDIA_STORAGE_BASE_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "Media/MediaStorage.hpp"

#include <optional>
#include <string>

/**
 * @brief Identifies the concrete storage backend held by a `MediaStorageWrapper`.
 */
enum class MediaStorageType {
    Empty,   ///< No-op empty placeholder with zero frames
    InMemory,///< Multi-frame in-memory pixel buffers (8-bit or 32-bit float)
    Images,  ///< Directory or explicit list of image files
    Video,   ///< Decoded video stream
    HDF5     ///< HDF5 3D image stack volume
};

/**
 * @brief Pixel display layout requested when loading or decoding media frames.
 */
enum class MediaDisplayFormat {
    Gray,///< Single-channel grayscale (1 byte/pixel for 8-bit, 1 float/pixel for 32-bit)
    Color///< Four-channel color (BGRA/ARGB, 4 bytes/pixel)
};

/**
 * @brief Container-level metadata produced when a backend opens a media source.
 */
struct MediaLoadMetadata {
    int total_frame_count{0};
    ImageSize image_size{.width = 640, .height = 480};
    MediaStorage::BitDepth bit_depth{MediaStorage::BitDepth::Bit8};
    bool has_dimensions{false};///< True when @c image_size reflects dimensions read from the source
};

/**
 * @brief Decoded pixel payload and per-frame metadata returned by a storage backend.
 */
struct DecodedMediaFrame {
    MediaStorage::ImageDataVariant pixels;
    ImageSize image_size{.width = 0, .height = 0};///< Non-positive width/height preserves current dimensions
    MediaStorage::BitDepth bit_depth{MediaStorage::BitDepth::Bit8};
};

/**
 * @brief CRTP base class for concrete media storage backends.
 *
 * Eliminates virtual dispatch on backend implementations while enforcing a uniform
 * contract for `MediaStorageWrapper` type erasure. Backends must implement
 * `getStorageTypeImpl()`, `getTotalFrameCountImpl()`, `loadMediaImpl()`, and
 * `loadFrameImpl()`; optional hooks provide safe defaults.
 *
 * @tparam Derived Concrete storage backend type inheriting from `MediaStorageBase<Derived>`.
 */
template<typename Derived>
class MediaStorageBase {
public:
    /**
     * @brief Identify the concrete storage backend category.
     */
    [[nodiscard]] MediaStorageType getStorageType() const noexcept {
        return static_cast<Derived const *>(this)->getStorageTypeImpl();
    }

    /**
     * @brief Return the total number of frames currently indexed by this backend.
     */
    [[nodiscard]] int getTotalFrameCount() const noexcept {
        return static_cast<Derived const *>(this)->getTotalFrameCountImpl();
    }

    /**
     * @brief Open or index media located at @p path for the requested @p format.
     *
     * @return Populated `MediaLoadMetadata` on success, or `std::nullopt` if the backend
     *         cannot open @p path or does not support file-based loading.
     */
    [[nodiscard]] std::optional<MediaLoadMetadata> loadMedia(
            std::string const & path,
            MediaDisplayFormat format) {
        return static_cast<Derived *>(this)->loadMediaImpl(path, format);
    }

    /**
     * @brief Decode a single frame at 0-based @p frame_id using @p format.
     *
     * Backends may update internal sequential-decode state; callers must not invoke
     * `loadFrame()` concurrently on the same backend instance.
     *
     * @return Decoded frame data, or `std::nullopt` if @p frame_id is out of bounds or
     *         cannot be decoded.
     */
    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrame(
            int frame_id,
            MediaDisplayFormat format) {
        return static_cast<Derived *>(this)->loadFrameImpl(frame_id, format);
    }

    /**
     * @brief Notify the backend that the desired display format changed.
     */
    void onDisplayFormatChanged(MediaDisplayFormat format) {
        static_cast<Derived *>(this)->onDisplayFormatChangedImpl(format);
    }

    /**
     * @brief Return a human-readable identifier (e.g., frame number or filename) for @p frame_id.
     */
    [[nodiscard]] std::string getFrameID(int frame_id) const {
        return static_cast<Derived const *>(this)->getFrameIDImpl(frame_id);
    }

    /**
     * @brief Map an external numeric frame label to a 0-based storage frame index.
     */
    [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const {
        return static_cast<Derived const *>(this)->getFrameIndexFromNumberImpl(frame_id);
    }

    /**
     * @brief Return the nearest fast-seek (e.g., keyframe) index to @p frame_id.
     *
     * Non-keyframed backends default to returning @p frame_id unchanged.
     */
    [[nodiscard]] int findNearestSnapFrame(int frame_id) const {
        return static_cast<Derived const *>(this)->findNearestSnapFrameImpl(frame_id);
    }

    // Default implementations for optional backend hooks.
    void onDisplayFormatChangedImpl(MediaDisplayFormat /*format*/) {}
    [[nodiscard]] std::string getFrameIDImpl(int /*frame_id*/) const { return {}; }
    [[nodiscard]] int getFrameIndexFromNumberImpl(int /*frame_id*/) const { return 0; }
    [[nodiscard]] int findNearestSnapFrameImpl(int frame_id) const { return frame_id; }

private:
    friend Derived;
    MediaStorageBase() = default;
    ~MediaStorageBase() = default;
    MediaStorageBase(MediaStorageBase const &) = default;
    MediaStorageBase & operator=(MediaStorageBase const &) = default;
    MediaStorageBase(MediaStorageBase &&) noexcept = default;
    MediaStorageBase & operator=(MediaStorageBase &&) noexcept = default;
};

#endif// NEURALYZER_MEDIA_STORAGE_BASE_HPP

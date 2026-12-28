/**
 * @file VideoMediaStorage.hpp
 * @brief FFmpeg-backed video stream storage backend for `MediaData`.
 *
 * Encapsulates an opaque `ffmpeg_wrapper::VideoDecoder` behind a move-only CRTP storage
 * backend, managing initial I-frame priming, forward vs. keyframe-seek decoding heuristics,
 * keyframe snap queries, and independent decoder instantiation for worker threads via
 * `cloneForWorkerImpl()`.
 *
 * @note Owns only the video decoder handle and sequential-decode state; does not expose
 *       FFmpeg headers in its public header, nor own frame caching or image processing.
 */

#ifndef NEURALYZER_VIDEO_MEDIA_STORAGE_HPP
#define NEURALYZER_VIDEO_MEDIA_STORAGE_HPP

#include "Media/storage/MediaStorageBase.hpp"

#include <memory>
#include <optional>
#include <string>

class MediaStorageWrapper;

namespace ffmpeg_wrapper {
class VideoDecoder;
}// namespace ffmpeg_wrapper

/**
 * @brief Move-only media storage backend decoding video frames via `ffmpeg_wrapper::VideoDecoder`.
 */
class VideoMediaStorage : public MediaStorageBase<VideoMediaStorage> {
public:
    VideoMediaStorage();
    ~VideoMediaStorage();

    VideoMediaStorage(VideoMediaStorage const &) = delete;
    VideoMediaStorage & operator=(VideoMediaStorage const &) = delete;
    VideoMediaStorage(VideoMediaStorage &&) noexcept;
    VideoMediaStorage & operator=(VideoMediaStorage &&) noexcept;

    // ========== MediaStorageBase CRTP Implementation ==========

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::Video;
    }

    [[nodiscard]] int getTotalFrameCountImpl() const noexcept {
        return _total_frame_count;
    }

    [[nodiscard]] std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & path,
            MediaDisplayFormat format);

    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(
            int frame_id,
            MediaDisplayFormat format);

    void onDisplayFormatChangedImpl(MediaDisplayFormat format);

    [[nodiscard]] static std::string getFrameIDImpl(int frame_id);

    [[nodiscard]] static int getFrameIndexFromNumberImpl(int frame_id);

    /**
     * @brief Return the nearest keyframe index for responsive video timeline scrubbing.
     */
    [[nodiscard]] int findNearestSnapFrameImpl(int frame_id) const;

    /**
     * @brief Open a fresh, independent `VideoDecoder` for worker-thread decoding.
     */
    [[nodiscard]] std::optional<MediaStorageWrapper> cloneForWorkerImpl(
            std::string const & source_filename,
            MediaDisplayFormat format) const;

private:
    std::string _loaded_path;
    MediaDisplayFormat _format{MediaDisplayFormat::Gray};
    int _total_frame_count{0};
    int _last_decoded_frame{-1};
    bool _decoder_primed{false};
    std::unique_ptr<ffmpeg_wrapper::VideoDecoder> _vd;
};

#endif// NEURALYZER_VIDEO_MEDIA_STORAGE_HPP

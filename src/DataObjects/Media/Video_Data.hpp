/**
 * @file Video_Data.hpp
 * @brief Compatibility wrapper constructing `MediaData` with `VideoMediaStorage`.
 *
 * Delegates all FFmpeg decoding, keyframe snapping, and worker cloning through
 * `MediaData`'s `MediaStorageWrapper` while preserving existing `VideoData` call sites.
 *
 * @note Owns no decoder handle directly; state lives inside `VideoMediaStorage`.
 */

#ifndef NEURALYZER_VIDEO_DATA_HPP
#define NEURALYZER_VIDEO_DATA_HPP

#include "Media/Media_Data.hpp"

class VideoData : public MediaData {
public:
    VideoData();
    ~VideoData() override;

    /**
     * @brief Return the nearest keyframe to @p frame_id for responsive scrubbing.
     */
    [[nodiscard]] int FindNearestSnapFrame(int frame_id) const;
};

#endif// NEURALYZER_VIDEO_DATA_HPP

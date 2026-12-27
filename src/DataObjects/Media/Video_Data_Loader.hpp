/**
 * @file Video_Data_Loader.hpp
 * @brief Convenience loader constructing a `VideoMediaStorage`-backed `MediaData` from a video file.
 *
 * Wraps the two-step construction (`MediaData(MediaStorageWrapper{VideoMediaStorage{}})`)
 * and `LoadMedia(file_path)` call behind a single helper used by the video media factory
 * registration. Keeps FFmpeg decoder construction isolated inside `VideoMediaStorage`.
 *
 * @note Owns only video `MediaData` construction and initial `LoadMedia` dispatch; does not
 *       parse JSON config keys, decode individual frames, or register media factories.
 */

#ifndef NEURALYZER_VIDEO_DATA_LOADER_HPP
#define NEURALYZER_VIDEO_DATA_LOADER_HPP

#include "Media/Media_Data.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "Media/storage/VideoMediaStorage.hpp"

#include <iostream>
#include <memory>
#include <string>

/**
 * @brief Load a video file into a `MediaData` object backed by `VideoMediaStorage`.
 *
 * @param file_path Filesystem path to the video file to open.
 * @return Non-null `std::shared_ptr<MediaData>` backed by `VideoMediaStorage`. If opening
 *         the file fails, the returned object has zero frames.
 */
inline std::shared_ptr<MediaData> load_video_into_VideoData(std::string const & file_path) {
    auto video_data = std::make_shared<MediaData>(MediaStorageWrapper{VideoMediaStorage{}});

    video_data->LoadMedia(file_path);

    std::cout << "Video has " << video_data->getTotalFrameCount() << " frames\n";

    return video_data;
}

#endif// NEURALYZER_VIDEO_DATA_LOADER_HPP

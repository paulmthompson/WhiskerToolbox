/**
 * @file Video_Data.cpp
 * @brief Compatibility wrapper delegating `VideoData` to `VideoMediaStorage`.
 */

#include "Media/Video_Data.hpp"

#include "Media/storage/MediaStorageWrapper.hpp"
#include "Media/storage/VideoMediaStorage.hpp"

VideoData::VideoData()
    : MediaData(MediaStorageWrapper{VideoMediaStorage{}}) {}

VideoData::~VideoData() = default;

int VideoData::FindNearestSnapFrame(int frame_id) const {
    return findNearestSnapFrame(frame_id);
}

/**
 * @file HDF5DataRegistration.cpp
 * @brief Static factory registration for HDF5-backed `MediaData`.
 */

#include "Media/MediaDataFactory.hpp"
#include "Media/Media_Data.hpp"
#include "Media/storage/HDF5MediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

namespace {
// Register HDF5 media creator
REGISTER_MEDIA_TYPE(HDF5, []() -> std::shared_ptr<MediaData> {
    return std::make_shared<MediaData>(MediaStorageWrapper{HDF5MediaStorage{}});
});

// Note: HDF5 doesn't have a DM_DataType loader yet since it's typically
// handled differently. This can be added when needed.
}// namespace

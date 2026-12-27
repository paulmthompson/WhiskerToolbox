/**
 * @file HDF5_Data.cpp
 * @brief Compatibility wrapper delegating `HDF5Data` to `HDF5MediaStorage`.
 */

#include "Media/HDF5_Data.hpp"

#include "Media/storage/HDF5MediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

HDF5Data::HDF5Data()
    : MediaData(MediaStorageWrapper{HDF5MediaStorage{}}) {}

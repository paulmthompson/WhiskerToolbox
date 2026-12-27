/**
 * @file HDF5_Data.hpp
 * @brief Compatibility wrapper constructing `MediaData` with `HDF5MediaStorage`.
 *
 * Delegates HDF5 3D-volume loading and frame normalization through `MediaData`'s
 * `MediaStorageWrapper` while preserving existing `HDF5Data` call sites.
 *
 * @note Owns no volume buffer directly; state lives inside `HDF5MediaStorage`.
 */

#ifndef HDF5_DATA_HPP
#define HDF5_DATA_HPP

#include "Media/Media_Data.hpp"

class HDF5Data : public MediaData {
public:
    HDF5Data();
};

#endif// HDF5_DATA_HPP

/**
 * @file Mask_Data_HDF5.hpp
 * @brief HDF5 loading options for MaskData.
 */
#ifndef MASK_DATA_HDF5_HPP
#define MASK_DATA_HDF5_HPP

#include "ParameterSchema/FieldTypes.hpp"

#include <memory>
#include <optional>
#include <string>

class MaskData;

/**
 * @brief Path-free format options for loading ragged MaskData from HDF5 files.
 */
struct HDF5MaskLoadFormat {
    std::string frame_key = "frames";
    std::string x_key = "widths";
    std::string y_key = "heights";
    std::optional<parameter_schema::PositiveInt> width;
    std::optional<parameter_schema::PositiveInt> height;
};

/**
 * @brief Load MaskData from an HDF5 file using path-free format options.
 */
std::shared_ptr<MaskData> load(std::string const & filepath, HDF5MaskLoadFormat const & format = {});

/**
 * @brief Legacy options struct for loading MaskData from HDF5 files (bundles filename).
 */
struct HDF5MaskLoaderOptions {
    std::string filename;
    std::string frame_key = "frames";
    std::string x_key = "widths";
    std::string y_key = "heights";
};

std::shared_ptr<MaskData> load(HDF5MaskLoaderOptions & opts);

#endif// MASK_DATA_HDF5_HPP

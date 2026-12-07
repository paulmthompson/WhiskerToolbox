/**
 * @file Mask_Data_Image.hpp
 * @brief OpenCV binary image loading and saving options for MaskData.
 */
#ifndef MASK_DATA_IMAGE_HPP
#define MASK_DATA_IMAGE_HPP

#include "datamanagerio_opencv_export.h"

#include "ParameterSchema/FieldTypes.hpp"

#include <memory>
#include <string>

class MaskData;

/**
 * @brief Supported output image formats for saving binary mask images.
 */
enum class MaskImageFormat {
    PNG,
    BMP,
    TIFF,
    JPG,
};

/**
 * @brief Path-free format options for loading 2D MaskData from a directory of binary image files.
 */
struct ImageMaskLoadFormat {
    std::string file_pattern = "*.png";                         ///< Glob pattern (e.g. "*.png", "*.bmp")
    std::string filename_prefix;                                ///< Optional prefix before frame number
    parameter_schema::BoundedInt<0, 12> frame_number_padding{0};///< Expected digit count (0 = unpadded)
    parameter_schema::BoundedInt<0, 255> threshold_value{128};  ///< Grayscale threshold (0-255)
    bool invert_mask = false;                                   ///< Swap foreground and background intensities
};

/**
 * @brief Path-free format options for saving 2D MaskData to a directory of binary image files.
 */
struct ImageMaskSaveFormat {
    MaskImageFormat image_format = MaskImageFormat::PNG;        ///< Output image format
    std::string filename_prefix;                                ///< Optional prefix before frame number
    parameter_schema::BoundedInt<0, 12> frame_number_padding{4};///< Zero-padding width for frame numbers
    parameter_schema::PositiveInt image_width{640};             ///< Output image width in pixels
    parameter_schema::PositiveInt image_height{480};            ///< Output image height in pixels
    parameter_schema::BoundedInt<0, 255> background_value{0};   ///< Pixel value for background (0-255)
    parameter_schema::BoundedInt<0, 255> mask_value{255};       ///< Pixel value for mask (0-255)
    bool overwrite_existing = false;                            ///< Overwrite existing files if true
};

/**
 * @brief Load MaskData from a directory of binary image files using path-free format options.
 */
DATAMANAGERIO_OPENCV_EXPORT std::shared_ptr<MaskData> load(
        std::string const & directory_path,
        ImageMaskLoadFormat const & format = {});

/**
 * @brief Save MaskData to a directory of binary image files using path-free format options.
 */
DATAMANAGERIO_OPENCV_EXPORT bool save(
        std::string const & parent_dir,
        MaskData const * mask_data,
        ImageMaskSaveFormat const & format = {});

#endif// MASK_DATA_IMAGE_HPP

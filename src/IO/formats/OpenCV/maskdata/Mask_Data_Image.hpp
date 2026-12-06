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

/**
 * @struct ImageMaskLoaderOptions
 *
 * @brief Legacy options for loading 2D MaskData from binary image files (bundles directory_path).
 */
struct ImageMaskLoaderOptions {
    std::string directory_path = ".";
    std::string file_pattern = "*.png";
    std::string filename_prefix = "";
    int frame_number_padding = 0;
    int threshold_value = 128;
    bool invert_mask = false;
};

/**
 * @struct ImageMaskSaverOptions
 *
 * @brief Options for saving 2D MaskData to binary image files.
 *
 * This saver creates a directory containing binary (black and white) image files
 * where each file represents a mask for a specific frame. The filename will
 * contain the frame number, optionally with a prefix.
 *
 * @var ImageMaskSaverOptions::parent_dir
 * The directory where binary image files will be saved.
 *
 * @var ImageMaskSaverOptions::image_format
 * Image format to save (e.g., "PNG", "BMP", "TIFF").
 *
 * @var ImageMaskSaverOptions::filename_prefix
 * Optional prefix before the frame number in filenames (e.g., "mask_" for "mask_0001.png").
 *
 * @var ImageMaskSaverOptions::frame_number_padding
 * Number of digits for zero-padding frame numbers (e.g., 4 for "0001").
 *
 * @var ImageMaskSaverOptions::image_width
 * Width of the output images in pixels.
 *
 * @var ImageMaskSaverOptions::image_height
 * Height of the output images in pixels.
 *
 * @var ImageMaskSaverOptions::background_value
 * Pixel value for background (non-mask) pixels (0-255).
 *
 * @var ImageMaskSaverOptions::mask_value
 * Pixel value for mask pixels (0-255).
 *
 * @var ImageMaskSaverOptions::overwrite_existing
 * If true, overwrite existing files. If false, skip existing files and continue with next file.
 */
struct ImageMaskSaverOptions {
    std::string parent_dir = ".";
    std::string image_format = "PNG";
    std::string filename_prefix = "";
    int frame_number_padding = 4;
    int image_width = 640;
    int image_height = 480;
    int background_value = 0;
    int mask_value = 255;
    bool overwrite_existing = false;
};

/**
 * @brief Load MaskData from binary image files
 *
 * Loads mask data from a directory of binary image files where each file
 * represents a mask for a specific frame. The filename should contain the
 * frame number, optionally with a prefix.
 *
 * Supported image formats: PNG, JPG, BMP, TIFF (any format supported by Qt's QImage)
 *
 * @param opts Options controlling the load behavior
 * @return A shared pointer to the loaded MaskData object
 */
DATAMANAGERIO_OPENCV_EXPORT std::shared_ptr<MaskData> load(ImageMaskLoaderOptions const & opts);

/**
 * @brief Save MaskData to binary image files
 *
 * Saves mask data to a directory of binary image files where each file
 * represents a mask for a specific frame. The filename will contain the
 * frame number, optionally with a prefix.
 *
 * @param mask_data The MaskData object to save
 * @param opts Options controlling the save behavior
 * @return true on success, false on error
 */
DATAMANAGERIO_OPENCV_EXPORT bool save(MaskData const * mask_data, ImageMaskSaverOptions const & opts);

#endif// MASK_DATA_IMAGE_HPP

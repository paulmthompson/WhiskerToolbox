/**
 * @file Mask_Data_Image_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for OpenCV binary image MaskData options.
 */
#include "Mask_Data_Image_Schema.hpp"

#include "Mask_Data_Image.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getImageMaskLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ImageMaskLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "directory_path").tooltip =
                "Directory containing one image per frame; filenames encode the frame index";
        requireField(schema, "file_pattern").tooltip =
                "Glob to match files under directory_path (e.g. *.png, *.jpg; formats supported by Qt QImage)";
        requireField(schema, "filename_prefix").tooltip =
                "Optional text before the frame number in each filename (e.g. mask_ for mask_0001.png)";

        auto & padding = requireField(schema, "frame_number_padding");
        padding.tooltip =
                "Expected digit count for frame numbers in filenames; 0 allows unpadded numbers";
        padding.min_value = 0.0;
        padding.max_value = 12.0;

        auto & threshold = requireField(schema, "threshold_value");
        threshold.tooltip =
                "Grayscale threshold (0-255); pixels at or above this value count as mask";
        threshold.min_value = 0.0;
        threshold.max_value = 255.0;

        requireField(schema, "invert_mask").tooltip =
                "If true, swap which intensities are treated as foreground mask";
    });
}

ParameterSchema getImageMaskSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ImageMaskSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "parent_dir").tooltip =
                "Directory where binary image files will be saved";
        requireField(schema, "image_format").tooltip = "Image format (e.g., PNG, BMP, TIFF)";
        requireField(schema, "filename_prefix").tooltip =
                "Optional prefix before the frame number in filenames";
        requireField(schema, "frame_number_padding").tooltip =
                "Number of digits for zero-padding frame numbers";
        requireField(schema, "image_width").tooltip = "Width of the output images in pixels";
        requireField(schema, "image_height").tooltip = "Height of the output images in pixels";
        requireField(schema, "background_value").tooltip =
                "Pixel value for background (non-mask) pixels (0-255)";
        requireField(schema, "mask_value").tooltip = "Pixel value for mask pixels (0-255)";
        requireField(schema, "overwrite_existing").tooltip =
                "If true, overwrite existing files; if false, skip them";
    });
}

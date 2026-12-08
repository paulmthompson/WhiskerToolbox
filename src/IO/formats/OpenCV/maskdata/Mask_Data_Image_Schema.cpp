/**
 * @file Mask_Data_Image_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for OpenCV binary image MaskData formats.
 */
#include "Mask_Data_Image_Schema.hpp"

#include "Mask_Data_Image.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getImageMaskLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ImageMaskLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "file_pattern").tooltip =
                "Glob to match image files in the directory (e.g. *.png, *.bmp, *.tiff)";
        requireField(schema, "filename_prefix").tooltip =
                "Optional text before the frame number in each filename (e.g. mask_ for mask_0001.png)";
        requireField(schema, "frame_number_padding").tooltip =
                "Expected digit count for frame numbers in filenames; 0 allows unpadded numbers";
        requireField(schema, "threshold_value").tooltip =
                "Grayscale threshold (0-255); pixels at or above this value count as mask";
        requireField(schema, "invert_mask").tooltip =
                "If true, swap which intensities are treated as foreground mask";
    });
}

ParameterSchema getImageMaskSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ImageMaskSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "image_format").tooltip = "Output image format (PNG, BMP, TIFF, JPG)";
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

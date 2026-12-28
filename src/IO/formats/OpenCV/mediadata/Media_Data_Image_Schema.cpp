/**
 * @file Media_Data_Image_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for OpenCV image-sequence `MediaData`.
 */

#include "Media_Data_Image_Schema.hpp"

#include "Media_Data_Image.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getImageSequenceMediaLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ImageSequenceMediaLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "file_extensions").tooltip =
                "Comma-separated image file extensions to include (e.g. .png,.jpg,.jpeg)";
        requireField(schema, "filename_pattern").tooltip =
                "Optional regular expression searched within filenames; leave empty to include all matching files";
        requireField(schema, "sort_by_name").tooltip =
                "If true, sort discovered image files lexicographically by path";
        requireField(schema, "display_format").tooltip =
                "Pixel decode display format for frames (Color or Gray)";
        requireField(schema, "recursive_search").tooltip =
                "If true, search subdirectories recursively for matching image files";
    });
}

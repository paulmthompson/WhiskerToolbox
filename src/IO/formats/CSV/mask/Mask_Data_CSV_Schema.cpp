/**
 * @file Mask_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV MaskData RLE formats.
 */
#include "Mask_Data_CSV_Schema.hpp"

#include "Mask_Data_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVMaskRLELoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMaskRLELoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip =
                "Character separating the frame column from the RLE column";
        requireField(schema, "rle_delimiter").tooltip =
                "Separator between numbers inside the quoted RLE triplet list";
        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";
        requireField(schema, "header_identifier").tooltip =
                "Expected name of the frame column in the header row (default Frame)";
        requireField(schema, "height").tooltip =
                "Image height in pixels (used for coordinate normalization)";
        requireField(schema, "width").tooltip =
                "Image width in pixels (used for coordinate normalization)";
    });
}

ParameterSchema getCSVMaskRLESaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMaskRLESaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip =
                "Delimiter between columns (frame and RLE data)";
        requireField(schema, "rle_delimiter").tooltip =
                "Delimiter between values within RLE triplet data";
        requireField(schema, "has_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when has_header is true";
    });
}

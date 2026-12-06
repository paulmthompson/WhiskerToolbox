/**
 * @file Mask_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV MaskData RLE options.
 */
#include "Mask_Data_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "Mask_Data_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVMaskRLELoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMaskRLELoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to CSV with a frame column and quoted RLE strings (y, x_start, length triplets)";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating the frame column from the RLE column";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & rle_delimiter = requireField(schema, "rle_delimiter");
        rle_delimiter.tooltip = "Separator between numbers inside the quoted RLE triplet list";
        csv_schema::annotateColumnDelimiter(rle_delimiter);

        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";
        requireField(schema, "header_identifier").tooltip =
                "Expected name of the frame column in the header row (default Frame)";

        auto & height = requireField(schema, "height");
        height.tooltip = "Image height in pixels (used for coordinate normalization)";
        height.min_value = 1.0;

        auto & width = requireField(schema, "width");
        width.tooltip = "Image width in pixels (used for coordinate normalization)";
        width.min_value = 1.0;
    });
}

ParameterSchema getCSVMaskRLESaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMaskRLESaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between columns (frame and RLE data)";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & rle_delimiter = requireField(schema, "rle_delimiter");
        rle_delimiter.tooltip = "Delimiter between values within RLE triplet data";
        csv_schema::annotateColumnDelimiter(rle_delimiter);
        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when save_header is true";
    });
}

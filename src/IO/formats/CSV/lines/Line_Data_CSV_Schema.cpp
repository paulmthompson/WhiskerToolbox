/**
 * @file Line_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV LineData formats.
 */
#include "Line_Data_CSV_Schema.hpp"

#include "Line_Data_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVSingleFileLineLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVSingleFileLineLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Character separating columns in each row";
        requireField(schema, "coordinate_delimiter").tooltip =
                "Separator between values inside the X and Y coordinate lists";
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

ParameterSchema getCSVMultiFileLineLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMultiFileLineLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip =
                "Character separating the X and Y columns in each file";
        requireField(schema, "x_column").tooltip = "0-based column index for X coordinates";
        requireField(schema, "y_column").tooltip = "0-based column index for Y coordinates";
        requireField(schema, "has_header").tooltip =
                "Whether each file begins with a header row to skip";
        requireField(schema, "file_pattern").tooltip =
                "Glob pattern to select CSV files under the directory (default *.csv)";
        requireField(schema, "height").tooltip =
                "Image height in pixels (used for coordinate normalization)";
        requireField(schema, "width").tooltip =
                "Image width in pixels (used for coordinate normalization)";
    });
}

ParameterSchema getCSVSingleFileLineSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVSingleFileLineSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip =
                "Delimiter between coordinate values within X/Y lists";
        requireField(schema, "line_delim").tooltip = "Line delimiter (newline character)";
        requireField(schema, "has_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when has_header is true";
        requireField(schema, "precision").tooltip =
                "Number of decimal places for floating-point coordinates";
    });
}

ParameterSchema getCSVMultiFileLineSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMultiFileLineSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Delimiter between X and Y columns";
        requireField(schema, "line_delim").tooltip = "Line delimiter (newline character)";
        requireField(schema, "has_header").tooltip =
                "Whether to include a header row in each CSV file";
        requireField(schema, "header").tooltip = "Header text for each file when has_header is true";
        requireField(schema, "precision").tooltip =
                "Number of decimal places for floating-point coordinates";
        requireField(schema, "frame_id_padding").tooltip =
                "Number of digits for zero-padding frame numbers in filenames";
        requireField(schema, "overwrite_existing").tooltip =
                "If true, overwrite existing files; otherwise skip them";
    });
}

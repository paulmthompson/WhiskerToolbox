/**
 * @file Point_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV and DLC PointData formats.
 */
#include "Point_Data_CSV_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Point_Data_CSV.hpp"

ParameterSchema getCSVPointLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVPointLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "frame_column").tooltip = "0-based column index for frame number";
        requireField(schema, "x_column").tooltip = "0-based column index for x coordinate";
        requireField(schema, "y_column").tooltip = "0-based column index for y coordinate";
        requireField(schema, "delimiter").tooltip =
                "Column separator; only the first character is used if the string is non-empty";
        requireField(schema, "nan_handling").tooltip =
                "Whether to skip rows with NaN coordinates (Skip) or preserve them (Include)";
        requireField(schema, "height").tooltip =
                "Image height in pixels (used for coordinate normalization)";
        requireField(schema, "width").tooltip =
                "Image width in pixels (used for coordinate normalization)";
    });
}

ParameterSchema getDLCPointLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<DLCPointLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "frame_column").tooltip =
                "0-based column index for the frame number column";
        requireField(schema, "likelihood_threshold").tooltip =
                "Minimum likelihood to keep a sample when likelihood columns exist; bodyparts without likelihood are still loaded";
        requireField(schema, "all_bodyparts").tooltip =
                "When true (and bodypart is empty), import all bodyparts in the file as separate PointData series";
        requireField(schema, "bodypart").tooltip =
                "Specific bodypart name to import; leave empty to import all bodyparts (or the first bodypart when all_bodyparts is unchecked)";
        requireField(schema, "height").tooltip =
                "Image height in pixels (used for coordinate normalization)";
        requireField(schema, "width").tooltip =
                "Image width in pixels (used for coordinate normalization)";
    });
}

ParameterSchema getCSVPointSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVPointSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Delimiter between frame, x, and y columns";
        requireField(schema, "line_delim").tooltip = "Line delimiter (newline character)";
        requireField(schema, "has_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when has_header is true";
        requireField(schema, "nan_handling").tooltip =
                "Whether to skip rows with NaN coordinates (Skip) or write them as 'nan' (Include)";
    });
}

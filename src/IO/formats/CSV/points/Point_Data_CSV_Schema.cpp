/**
 * @file Point_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV and DLC PointData options.
 */
#include "Point_Data_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Point_Data_CSV.hpp"

ParameterSchema getCSVPointLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVPointLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the CSV file with frame, x, and y columns";

        auto & frame_column = requireField(schema, "frame_column");
        frame_column.tooltip = "0-based column index for frame number";
        frame_column.min_value = 0.0;

        auto & x_column = requireField(schema, "x_column");
        x_column.tooltip = "0-based column index for x coordinate";
        x_column.min_value = 0.0;

        auto & y_column = requireField(schema, "y_column");
        y_column.tooltip = "0-based column index for y coordinate";
        y_column.min_value = 0.0;

        auto & column_delim = requireField(schema, "column_delim");
        column_delim.tooltip =
                "Column separator; only the first character is used if the string is non-empty";
        csv_schema::annotateColumnDelimiter(column_delim);

        requireField(schema, "nan_handling").tooltip =
                "Whether to skip rows with NaN coordinates (Skip) or preserve them (Include)";

        auto & height = requireField(schema, "height");
        height.tooltip = "Image height in pixels (used for coordinate normalization)";
        height.min_value = 1.0;

        auto & width = requireField(schema, "width");
        width.tooltip = "Image width in pixels (used for coordinate normalization)";
        width.min_value = 1.0;
    });
}

ParameterSchema getDLCPointLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<DLCPointLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the DeepLabCut-style CSV with multi-bodypart coordinates";

        auto & frame_column = requireField(schema, "frame_column");
        frame_column.tooltip = "0-based column index for the frame number column";
        frame_column.min_value = 0.0;

        auto & likelihood = requireField(schema, "likelihood_threshold");
        likelihood.tooltip =
                "Minimum likelihood to keep a sample when likelihood columns exist; bodyparts without likelihood are still loaded";
        likelihood.min_value = 0.0;

        auto & height = requireField(schema, "height");
        height.tooltip = "Image height in pixels (used for coordinate normalization)";
        height.min_value = 1.0;

        auto & width = requireField(schema, "width");
        width.tooltip = "Image width in pixels (used for coordinate normalization)";
        width.min_value = 1.0;
    });
}

ParameterSchema getCSVPointSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVPointSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between frame, x, and y columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & line_delim = requireField(schema, "line_delim");
        line_delim.tooltip = "Line delimiter (newline character)";
        csv_schema::annotateLineDelimiter(line_delim);
        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when save_header is true";
        requireField(schema, "nan_handling").tooltip =
                "Whether to skip rows with NaN coordinates (Skip) or write them as 'nan' (Include)";
    });
}

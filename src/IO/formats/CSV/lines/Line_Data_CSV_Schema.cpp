/**
 * @file Line_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV LineData options.
 */
#include "Line_Data_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "Line_Data_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVSingleFileLineLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVSingleFileLineLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to one CSV with a frame column and quoted/comma-separated X and Y coordinate lists";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns in each row";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & coord_delim = requireField(schema, "coordinate_delimiter");
        coord_delim.tooltip = "Separator between values inside the X and Y coordinate lists";
        csv_schema::annotateColumnDelimiter(coord_delim);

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

ParameterSchema getCSVMultiFileLineLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMultiFileLineLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "parent_dir").tooltip =
                "Directory of per-frame CSV files (filenames encode frame index, e.g. zero-padded numbers)";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating the X and Y columns in each file";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & x_column = requireField(schema, "x_column");
        x_column.tooltip = "0-based column index for X coordinates";
        x_column.min_value = 0.0;

        auto & y_column = requireField(schema, "y_column");
        y_column.tooltip = "0-based column index for Y coordinates";
        y_column.min_value = 0.0;

        requireField(schema, "has_header").tooltip =
                "Whether each file begins with a header row to skip";
        requireField(schema, "file_pattern").tooltip =
                "Glob pattern to select CSV files under parent_dir (default *.csv)";

        auto & height = requireField(schema, "height");
        height.tooltip = "Image height in pixels (used for coordinate normalization)";
        height.min_value = 1.0;

        auto & width = requireField(schema, "width");
        width.tooltip = "Image width in pixels (used for coordinate normalization)";
        width.min_value = 1.0;
    });
}

ParameterSchema getCSVSingleFileLineSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVSingleFileLineSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between coordinate values within X/Y lists";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & line_delim = requireField(schema, "line_delim");
        line_delim.tooltip = "Line delimiter (newline character)";
        csv_schema::annotateLineDelimiter(line_delim);
        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when save_header is true";

        auto & precision = requireField(schema, "precision");
        precision.tooltip = "Number of decimal places for floating-point coordinates";
        precision.min_value = 0.0;
        precision.max_value = 15.0;
    });
}

ParameterSchema getCSVMultiFileLineSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVMultiFileLineSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "parent_dir").tooltip =
                "Directory where per-frame CSV files will be saved";
        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between X and Y columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & line_delim = requireField(schema, "line_delim");
        line_delim.tooltip = "Line delimiter (newline character)";
        csv_schema::annotateLineDelimiter(line_delim);
        requireField(schema, "save_header").tooltip =
                "Whether to include a header row in each CSV file";
        requireField(schema, "header").tooltip = "Header text for each file when save_header is true";

        auto & precision = requireField(schema, "precision");
        precision.tooltip = "Number of decimal places for floating-point coordinates";
        precision.min_value = 0.0;
        precision.max_value = 15.0;

        auto & padding = requireField(schema, "frame_id_padding");
        padding.tooltip = "Number of digits for zero-padding frame numbers in filenames";
        padding.min_value = 1.0;
        padding.max_value = 10.0;

        requireField(schema, "overwrite_existing").tooltip =
                "If true, overwrite existing files; otherwise skip them";
    });
}

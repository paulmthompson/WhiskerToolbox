/**
 * @file Digital_Interval_Series_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV DigitalIntervalSeries options.
 */
#include "Digital_Interval_Series_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "Digital_Interval_Series_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVIntervalLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVIntervalLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the CSV file with start and end columns for each interval";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";

        auto & start_column = requireField(schema, "start_column");
        start_column.tooltip = "0-based column index for interval start values";
        start_column.min_value = 0.0;

        auto & end_column = requireField(schema, "end_column");
        end_column.tooltip = "0-based column index for interval end values";
        end_column.min_value = 0.0;
    });
}

ParameterSchema getCSVIntervalSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVIntervalSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between start and end columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & line_delim = requireField(schema, "line_delim");
        line_delim.tooltip = "Line delimiter (newline character)";
        csv_schema::annotateLineDelimiter(line_delim);
        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when save_header is true";
    });
}

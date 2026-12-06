/**
 * @file Analog_Time_Series_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV analog loader/saver options.
 */
#include "Analog_Time_Series_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "Analog_Time_Series_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVAnalogLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVAnalogLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the CSV file containing analog samples";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";
        requireField(schema, "single_column_format").tooltip =
                "If true, values are read from one column and time is the row index; if false, use time_column and data_column";

        auto & time_column = requireField(schema, "time_column");
        time_column.tooltip = "0-based column index for time values when single_column_format is false";
        time_column.min_value = 0.0;

        auto & data_column = requireField(schema, "data_column");
        data_column.tooltip = "0-based column index for analog values when single_column_format is false";
        data_column.min_value = 0.0;
    });
}

ParameterSchema getCSVAnalogSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVAnalogSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between time and data columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & line_delim = requireField(schema, "line_delim");
        line_delim.tooltip = "Line delimiter (newline character)";
        csv_schema::annotateLineDelimiter(line_delim);
        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when save_header is true";

        auto & precision = requireField(schema, "precision");
        precision.tooltip = "Number of decimal places for floating-point data values";
        precision.min_value = 0.0;
        precision.max_value = 15.0;
    });
}

/**
 * @file Digital_Event_Series_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV DigitalEventSeries options.
 */
#include "Digital_Event_Series_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "Digital_Event_Series_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVEventLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVEventLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the CSV file with event timestamps (and optional identifier column)";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";
        requireField(schema, "event_column").tooltip =
                "0-based column index for event time values";
        requireField(schema, "identifier_column").tooltip =
                "0-based column index for event identifiers; use -1 if there is no identifier column";
        requireField(schema, "base_name").tooltip =
                "Prefix for series names; with an identifier column, each series is base_name + '_' + identifier";
        requireField(schema, "scale").tooltip =
                "Factor applied to timestamps before conversion to integer indices (multiply unless scale_divide is true)";
        requireField(schema, "scale_divide").tooltip =
                "If true, divide timestamps by scale instead of multiplying";
    });
}

ParameterSchema getCSVEventMultiFileLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVEventMultiFileLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "parent_dir").tooltip =
                "Directory containing per-channel event timestamp files (.csv or .txt)";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns within each file";
        csv_schema::annotateColumnDelimiter(delimiter);

        requireField(schema, "has_header").tooltip =
                "Whether each file's first row is a header line to skip";
        requireField(schema, "event_column").tooltip =
                "0-based column index for event time values in each file";
        requireField(schema, "base_name").tooltip =
                "Prefix used in loader log messages for each series";
        requireField(schema, "scale").tooltip =
                "Factor applied to timestamps before conversion to integer indices (multiply unless scale_divide is true)";
        requireField(schema, "scale_divide").tooltip =
                "If true, divide timestamps by scale instead of multiplying";
        requireField(schema, "file_pattern").tooltip =
                "Optional glob pattern (e.g. *.txt); when empty, loads .csv and .txt files";
    });
}

ParameterSchema getCSVEventSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVEventSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Delimiter between columns (if multiple columns)";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & line_delim = requireField(schema, "line_delim");
        line_delim.tooltip = "Line delimiter (newline character)";
        csv_schema::annotateLineDelimiter(line_delim);
        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when save_header is true";

        auto & precision = requireField(schema, "precision");
        precision.tooltip = "Number of decimal places for floating-point event times";
        precision.min_value = 0.0;
        precision.max_value = 15.0;
    });
}

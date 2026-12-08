/**
 * @file Digital_Interval_Series_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV DigitalIntervalSeries formats.
 */
#include "Digital_Interval_Series_CSV_Schema.hpp"

#include "Digital_Interval_Series_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVIntervalLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVIntervalLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Character separating columns";
        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";
        requireField(schema, "start_column").tooltip =
                "0-based column index for interval start values";
        requireField(schema, "end_column").tooltip =
                "0-based column index for interval end values";
    });
}

ParameterSchema getCSVIntervalSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVIntervalSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Delimiter between start and end columns";
        requireField(schema, "line_delim").tooltip = "Line delimiter (newline character)";
        requireField(schema, "has_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when has_header is true";
    });
}

/**
 * @file Analog_Time_Series_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV analog formats.
 */
#include "Analog_Time_Series_CSV_Schema.hpp"

#include "Analog_Time_Series_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getCSVAnalogLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVAnalogLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Character separating columns";
        requireField(schema, "has_header").tooltip =
                "Whether the first row is a header line to skip when parsing";
        requireField(schema, "single_column_format").tooltip =
                "If true, values are read from one column and time is the row index; if false, use time_column and data_column";
        requireField(schema, "time_column").tooltip =
                "0-based column index for time values when single_column_format is false";
        requireField(schema, "data_column").tooltip =
                "0-based column index for analog values when single_column_format is false";
    });
}

ParameterSchema getCSVAnalogSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVAnalogSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Delimiter between time and data columns";
        requireField(schema, "line_delim").tooltip = "Line delimiter (newline character)";
        requireField(schema, "has_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "header").tooltip = "Header text to write when has_header is true";
        requireField(schema, "precision").tooltip =
                "Number of decimal places for floating-point data values";
    });
}

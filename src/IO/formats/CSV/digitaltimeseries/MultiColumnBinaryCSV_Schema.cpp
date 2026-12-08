/**
 * @file MultiColumnBinaryCSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for multi-column binary CSV formats.
 */
#include "MultiColumnBinaryCSV_Schema.hpp"

#include "MultiColumnBinaryCSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getMultiColumnBinaryCSVLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<MultiColumnBinaryCSVLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "header_lines_to_skip").tooltip =
                "Lines to skip before the column header row (e.g. date, time, blank lines)";
        requireField(schema, "time_column").tooltip =
                "0-based column index for fractional time values used with sampling_rate";
        requireField(schema, "data_column").tooltip =
                "0-based column index for the binary trace converted to on/off intervals (used when all_columns is unchecked)";
        requireField(schema, "all_columns").tooltip =
                "When true, import every non-time column as a separate DigitalIntervalSeries named after its column header";
        requireField(schema, "delimiter").tooltip = "Character separating columns";
        requireField(schema, "sampling_rate").tooltip =
                "Hz: time column is multiplied by this to get integer indices; 0 or omitted uses row index as time";
        requireField(schema, "binary_threshold").tooltip =
                "Values greater than or equal to this are treated as on; below as off (default 0.5)";
    });
}

ParameterSchema getMultiColumnBinaryCSVTimeFrameSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<MultiColumnBinaryCSVTimeFrameFormat>([](ParameterSchema & schema) {
        requireField(schema, "header_lines_to_skip").tooltip =
                "Lines to skip before the column header row (e.g. date, time, blank lines)";
        requireField(schema, "time_column").tooltip =
                "0-based column index for fractional time values";
        requireField(schema, "delimiter").tooltip = "Character separating columns";
        requireField(schema, "sampling_rate").tooltip =
                "Hz: time values are multiplied by this rate to produce integer time indices";
    });
}

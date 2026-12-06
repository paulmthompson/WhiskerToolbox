/**
 * @file MultiColumnBinaryCSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for multi-column binary CSV options.
 */
#include "MultiColumnBinaryCSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "MultiColumnBinaryCSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getMultiColumnBinaryCSVLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<MultiColumnBinaryCSVLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the file with preamble lines, a column header row, then time and binary columns";

        auto & header_lines = requireField(schema, "header_lines_to_skip");
        header_lines.tooltip =
                "Lines to skip before the column header row (e.g. date, time, blank lines)";
        header_lines.min_value = 0.0;

        auto & time_column = requireField(schema, "time_column");
        time_column.tooltip =
                "0-based column index for fractional time values used with sampling_rate";
        time_column.min_value = 0.0;

        auto & data_column = requireField(schema, "data_column");
        data_column.tooltip =
                "0-based column index for the binary trace converted to on/off intervals";
        data_column.min_value = 0.0;

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & sampling_rate = requireField(schema, "sampling_rate");
        sampling_rate.tooltip =
                "Hz: time column is multiplied by this to get integer indices; 0 or omitted uses row index as time";
        sampling_rate.min_value = 0.0;

        requireField(schema, "binary_threshold").tooltip =
                "Values greater than or equal to this are treated as on; below as off (default 0.5)";
    });
}

ParameterSchema getMultiColumnBinaryCSVTimeFrameSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<MultiColumnBinaryCSVTimeFrameOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the file with preamble lines, a column header row, then numeric rows";

        auto & header_lines = requireField(schema, "header_lines_to_skip");
        header_lines.tooltip =
                "Lines to skip before the column header row (e.g. date, time, blank lines)";
        header_lines.min_value = 0.0;

        auto & time_column = requireField(schema, "time_column");
        time_column.tooltip = "0-based column index for fractional time values";
        time_column.min_value = 0.0;

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        auto & sampling_rate = requireField(schema, "sampling_rate");
        sampling_rate.tooltip =
                "Hz: time values are multiplied by this rate to produce integer time indices";
        sampling_rate.min_value = 0.0;
    });
}

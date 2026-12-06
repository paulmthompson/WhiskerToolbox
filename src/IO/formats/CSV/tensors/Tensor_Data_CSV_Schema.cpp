/**
 * @file Tensor_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV TensorData options.
 */
#include "Tensor_Data_CSV_Schema.hpp"

#include "../common/CSVDelimiterSchema.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Tensor_Data_CSV.hpp"

ParameterSchema getCSVTensorLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVTensorLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to CSV with a row-label column and one column per tensor dimension";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        requireField(schema, "has_header").tooltip =
                "Whether the first row lists column names (including the row-label column)";
    });
}

ParameterSchema getCSVTensorSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVTensorSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";

        auto & delimiter = requireField(schema, "delimiter");
        delimiter.tooltip = "Character separating columns";
        csv_schema::annotateColumnDelimiter(delimiter);

        requireField(schema, "save_header").tooltip =
                "Whether to write a header row as the first line";

        auto & precision = requireField(schema, "precision");
        precision.tooltip = "Number of decimal places for floating-point tensor values";
        precision.min_value = 0.0;
        precision.max_value = 15.0;
    });
}

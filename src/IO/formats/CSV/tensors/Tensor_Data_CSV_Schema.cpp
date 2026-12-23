/**
 * @file Tensor_Data_CSV_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CSV TensorData formats.
 */
#include "Tensor_Data_CSV_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Tensor_Data_CSV.hpp"

ParameterSchema getCSVTensorLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVTensorLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Character separating columns";
        requireField(schema, "has_header").tooltip =
                "Whether the first row lists column names (including the row-label column)";
    });
}

ParameterSchema getCSVTensorSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<CSVTensorSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "delimiter").tooltip = "Character separating columns";
        requireField(schema, "has_header").tooltip =
                "Whether to write a header row as the first line";
        requireField(schema, "precision").tooltip =
                "Number of decimal places for floating-point tensor values";
        requireField(schema, "flatten_3d_long_form").tooltip =
                "When enabled, export 3D [slice, row, col] tensors as tidy long-form rows (slice, row, col_0, ...)";
    });
}

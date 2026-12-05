/**
 * @file Tensor_Data_numpy_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for Numpy (.npy) TensorData options.
 */
#include "Tensor_Data_numpy_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Tensor_Data_numpy.hpp"

ParameterSchema getNpyTensorLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<NpyTensorLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip = "Path to .npy file containing a numeric array";

        auto & row_type = requireField(schema, "row_type");
        row_type.tooltip =
                "How to interpret rows: ordinal (plain indices), time (TimeFrameIndex), or interval";
        row_type.allowed_values = {"ordinal", "time", "interval"};
    });
}

ParameterSchema getNpyTensorSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<NpyTensorSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output .npy filename (combined with parent_dir)";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
    });
}

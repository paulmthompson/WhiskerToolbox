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

    return extractParameterSchema<NpyTensorLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "row_type").tooltip =
                "How to interpret rows when no _rows.npy sidecar exists";
    });
}

ParameterSchema getNpyTensorSaverSchema() {
    return parameter_schema::detail::extractRawParameterSchema<NpyTensorSaveFormat>();
}

/**
 * @file Tensor_Data_Parquet_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for Parquet TensorData formats.
 */
#include "Tensor_Data_Parquet_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Tensor_Data_Parquet.hpp"

ParameterSchema getParquetTensorLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ParquetTensorLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "row_column").tooltip =
                "Name of the integer row-label column in the Parquet file (default: 'row')";
        requireField(schema, "slice_column").tooltip =
                "Name of the 3D slice index column; when present, reconstructs a 3D [slice, row, col] tensor";
    });
}

ParameterSchema getParquetTensorSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ParquetTensorSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "row_column").tooltip =
                "Name of the output int64 row-label column for Ordinal/TimeFrameIndex 2D and tidy 3D tables";
        requireField(schema, "slice_column").tooltip =
                "Name of the output int64 slice-index column written for 3D [slice, row, col] tensors";
        requireField(schema, "compression").tooltip =
                "Lossless Parquet page compression codec (Snappy, Zstd, or Uncompressed)";
        requireField(schema, "use_float64").tooltip =
                "Write feature values as 64-bit doubles instead of 32-bit floats matching internal storage";
    });
}

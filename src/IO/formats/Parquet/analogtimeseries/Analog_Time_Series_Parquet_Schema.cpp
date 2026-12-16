/**
 * @file Analog_Time_Series_Parquet_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for Parquet AnalogTimeSeries formats.
 */
#include "Analog_Time_Series_Parquet_Schema.hpp"

#include "Analog_Time_Series_Parquet.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getParquetAnalogLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ParquetAnalogLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "time_column").tooltip =
                "Name of the integer timestamp column in the Parquet file (default: 'Time')";
        requireField(schema, "value_column").tooltip =
                "Name of the floating-point analog value column in the Parquet file (default: 'Data')";
    });
}

ParameterSchema getParquetAnalogSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ParquetAnalogSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "time_column").tooltip =
                "Name of the int64 timestamp column written to the Parquet file";
        requireField(schema, "value_column").tooltip =
                "Name of the floating-point analog value column written to the Parquet file";
        requireField(schema, "compression").tooltip =
                "Lossless Parquet page compression codec (Snappy, Zstd, or Uncompressed)";
        requireField(schema, "use_float64").tooltip =
                "Write values as 64-bit doubles instead of 32-bit floats matching internal storage";
    });
}

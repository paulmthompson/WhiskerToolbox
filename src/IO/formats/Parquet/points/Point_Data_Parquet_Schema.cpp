/**
 * @file Point_Data_Parquet_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for Parquet PointData formats.
 */
#include "Point_Data_Parquet_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Point_Data_Parquet.hpp"

ParameterSchema getParquetPointLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ParquetPointLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "time_column").tooltip =
                "Name of the integer timestamp column in the Parquet file (default: 'Time')";
        requireField(schema, "x_column").tooltip =
                "Name of the floating-point X coordinate column in the Parquet file (default: 'X')";
        requireField(schema, "y_column").tooltip =
                "Name of the floating-point Y coordinate column in the Parquet file (default: 'Y')";
        requireField(schema, "entity_id_column").tooltip =
                "Optional integer EntityId column name; leave unset to assign default entity IDs";
    });
}

ParameterSchema getParquetPointSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<ParquetPointSaveFormat>([](ParameterSchema & schema) {
        requireField(schema, "time_column").tooltip =
                "Name of the int64 timestamp column written to the Parquet file";
        requireField(schema, "x_column").tooltip =
                "Name of the floating-point X coordinate column written to the Parquet file";
        requireField(schema, "y_column").tooltip =
                "Name of the floating-point Y coordinate column written to the Parquet file";
        requireField(schema, "include_entity_id").tooltip =
                "Include an int64 EntityId column alongside Time, X, and Y";
        requireField(schema, "entity_id_column").tooltip =
                "Column name for EntityId values when include_entity_id is enabled";
        requireField(schema, "compression").tooltip =
                "Lossless Parquet page compression codec (Snappy, Zstd, or Uncompressed)";
        requireField(schema, "use_float64").tooltip =
                "Write X and Y coordinates as 64-bit doubles instead of 32-bit floats";
    });
}

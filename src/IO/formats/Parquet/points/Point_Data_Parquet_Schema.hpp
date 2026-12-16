/**
 * @file Point_Data_Parquet_Schema.hpp
 * @brief ParameterSchema factories for ParquetPointLoadFormat and ParquetPointSaveFormat.
 */
#ifndef POINT_DATA_PARQUET_SCHEMA_HPP
#define POINT_DATA_PARQUET_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for ParquetPointLoadFormat.
 */
[[nodiscard]] ParameterSchema getParquetPointLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for ParquetPointSaveFormat.
 */
[[nodiscard]] ParameterSchema getParquetPointSaverSchema();

#endif// POINT_DATA_PARQUET_SCHEMA_HPP

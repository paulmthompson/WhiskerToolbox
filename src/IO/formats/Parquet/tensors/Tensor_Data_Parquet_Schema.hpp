/**
 * @file Tensor_Data_Parquet_Schema.hpp
 * @brief ParameterSchema factories for Apache Parquet TensorData loader and saver formats.
 *
 * Provides reflected `ParameterSchema` descriptors with user-facing tooltips for
 * `ParquetTensorLoadFormat` and `ParquetTensorSaveFormat`.
 *
 * @note Owns only schema metadata annotations; Parquet file I/O lives in `Tensor_Data_Parquet.hpp`.
 */
#ifndef TENSOR_DATA_PARQUET_SCHEMA_HPP
#define TENSOR_DATA_PARQUET_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for ParquetTensorLoadFormat.
 */
[[nodiscard]] ParameterSchema getParquetTensorLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for ParquetTensorSaveFormat.
 */
[[nodiscard]] ParameterSchema getParquetTensorSaverSchema();

#endif// TENSOR_DATA_PARQUET_SCHEMA_HPP

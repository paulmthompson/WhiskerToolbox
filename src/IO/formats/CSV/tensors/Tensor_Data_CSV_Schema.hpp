/**
 * @file Tensor_Data_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV TensorData loader/saver options.
 */
#ifndef TENSOR_DATA_CSV_SCHEMA_HPP
#define TENSOR_DATA_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVTensorLoadFormat.
 */
[[nodiscard]] ParameterSchema getCSVTensorLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVTensorSaveFormat.
 */
[[nodiscard]] ParameterSchema getCSVTensorSaverSchema();

#endif// TENSOR_DATA_CSV_SCHEMA_HPP

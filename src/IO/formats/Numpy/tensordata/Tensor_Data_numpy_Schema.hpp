/**
 * @file Tensor_Data_numpy_Schema.hpp
 * @brief ParameterSchema factories for Numpy (.npy) TensorData loader/saver options.
 */
#ifndef NEURALYZER_TENSOR_DATA_NUMPY_SCHEMA_HPP
#define NEURALYZER_TENSOR_DATA_NUMPY_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for NpyTensorLoadFormat.
 */
[[nodiscard]] ParameterSchema getNpyTensorLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for NpyTensorSaveFormat.
 */
[[nodiscard]] ParameterSchema getNpyTensorSaverSchema();

#endif// NEURALYZER_TENSOR_DATA_NUMPY_SCHEMA_HPP

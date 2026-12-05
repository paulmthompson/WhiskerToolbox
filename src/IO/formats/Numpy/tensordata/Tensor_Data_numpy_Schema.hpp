/**
 * @file Tensor_Data_numpy_Schema.hpp
 * @brief ParameterSchema factories for Numpy (.npy) TensorData loader/saver options.
 */
#ifndef NEURALYZER_TENSOR_DATA_NUMPY_SCHEMA_HPP
#define NEURALYZER_TENSOR_DATA_NUMPY_SCHEMA_HPP

#include "datamanagerio_numpy_export.h"

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for NpyTensorLoaderOptions.
 */
[[nodiscard]] DATAMANAGERIO_NUMPY_EXPORT ParameterSchema getNpyTensorLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for NpyTensorSaverOptions.
 */
[[nodiscard]] DATAMANAGERIO_NUMPY_EXPORT ParameterSchema getNpyTensorSaverSchema();

#endif// NEURALYZER_TENSOR_DATA_NUMPY_SCHEMA_HPP

/**
 * @file Mask_Data_HDF5_Schema.hpp
 * @brief ParameterSchema factory for HDF5 MaskData loader options.
 */
#ifndef MASK_DATA_HDF5_SCHEMA_HPP
#define MASK_DATA_HDF5_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for HDF5MaskLoaderOptions.
 */
[[nodiscard]] ParameterSchema getHDF5MaskLoaderSchema();

#endif// MASK_DATA_HDF5_SCHEMA_HPP

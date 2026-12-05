/**
 * @file Mask_Data_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV MaskData RLE loader and saver options.
 */
#ifndef MASK_DATA_CSV_SCHEMA_HPP
#define MASK_DATA_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVMaskRLELoaderOptions.
 */
[[nodiscard]] ParameterSchema getCSVMaskRLELoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVMaskRLESaverOptions.
 */
[[nodiscard]] ParameterSchema getCSVMaskRLESaverSchema();

#endif// MASK_DATA_CSV_SCHEMA_HPP

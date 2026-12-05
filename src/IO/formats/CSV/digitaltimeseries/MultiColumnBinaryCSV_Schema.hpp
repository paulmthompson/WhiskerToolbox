/**
 * @file MultiColumnBinaryCSV_Schema.hpp
 * @brief ParameterSchema factories for multi-column binary CSV loader options.
 */
#ifndef MULTI_COLUMN_BINARY_CSV_SCHEMA_HPP
#define MULTI_COLUMN_BINARY_CSV_SCHEMA_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for MultiColumnBinaryCSVLoaderOptions.
 */
[[nodiscard]] DATAMANAGERIO_EXPORT ParameterSchema getMultiColumnBinaryCSVLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for MultiColumnBinaryCSVTimeFrameOptions.
 */
[[nodiscard]] DATAMANAGERIO_EXPORT ParameterSchema getMultiColumnBinaryCSVTimeFrameSchema();

#endif// MULTI_COLUMN_BINARY_CSV_SCHEMA_HPP

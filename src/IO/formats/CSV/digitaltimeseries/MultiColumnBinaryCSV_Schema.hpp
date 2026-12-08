/**
 * @file MultiColumnBinaryCSV_Schema.hpp
 * @brief ParameterSchema factories for multi-column binary CSV loader options.
 */
#ifndef MULTI_COLUMN_BINARY_CSV_SCHEMA_HPP
#define MULTI_COLUMN_BINARY_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for MultiColumnBinaryCSVLoadFormat.
 */
[[nodiscard]] ParameterSchema getMultiColumnBinaryCSVLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for MultiColumnBinaryCSVTimeFrameFormat.
 */
[[nodiscard]] ParameterSchema getMultiColumnBinaryCSVTimeFrameSchema();

#endif// MULTI_COLUMN_BINARY_CSV_SCHEMA_HPP

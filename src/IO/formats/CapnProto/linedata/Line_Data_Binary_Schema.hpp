/**
 * @file Line_Data_Binary_Schema.hpp
 * @brief ParameterSchema factories for CapnProto binary LineData loader/saver options.
 */
#ifndef LINE_DATA_BINARY_SCHEMA_HPP
#define LINE_DATA_BINARY_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CapnProtoLineFormat (load).
 */
[[nodiscard]] ParameterSchema getBinaryLineLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CapnProtoLineFormat (save).
 */
[[nodiscard]] ParameterSchema getBinaryLineSaverSchema();

#endif// LINE_DATA_BINARY_SCHEMA_HPP

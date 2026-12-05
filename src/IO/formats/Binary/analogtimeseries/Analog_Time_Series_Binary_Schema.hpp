/**
 * @file Analog_Time_Series_Binary_Schema.hpp
 * @brief ParameterSchema factory for BinaryAnalogLoaderOptions.
 */
#ifndef ANALOG_TIME_SERIES_BINARY_SCHEMA_HPP
#define ANALOG_TIME_SERIES_BINARY_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for BinaryAnalogLoaderOptions.
 */
[[nodiscard]] ParameterSchema getBinaryAnalogLoaderSchema();

#endif// ANALOG_TIME_SERIES_BINARY_SCHEMA_HPP

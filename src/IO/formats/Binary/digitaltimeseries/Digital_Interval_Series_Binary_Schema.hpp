/**
 * @file Digital_Interval_Series_Binary_Schema.hpp
 * @brief ParameterSchema factory for BinaryDigitalLoadFormat (intervals).
 */
#ifndef DIGITAL_INTERVAL_SERIES_BINARY_SCHEMA_HPP
#define DIGITAL_INTERVAL_SERIES_BINARY_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for BinaryDigitalLoadFormat (intervals).
 */
[[nodiscard]] ParameterSchema getBinaryIntervalLoaderSchema();

#endif// DIGITAL_INTERVAL_SERIES_BINARY_SCHEMA_HPP

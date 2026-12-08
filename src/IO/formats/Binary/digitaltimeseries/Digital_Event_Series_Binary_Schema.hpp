/**
 * @file Digital_Event_Series_Binary_Schema.hpp
 * @brief ParameterSchema factory for BinaryDigitalLoadFormat (events).
 */
#ifndef DIGITAL_EVENT_SERIES_BINARY_SCHEMA_HPP
#define DIGITAL_EVENT_SERIES_BINARY_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for BinaryDigitalLoadFormat (events).
 */
[[nodiscard]] ParameterSchema getBinaryEventLoaderSchema();

#endif// DIGITAL_EVENT_SERIES_BINARY_SCHEMA_HPP

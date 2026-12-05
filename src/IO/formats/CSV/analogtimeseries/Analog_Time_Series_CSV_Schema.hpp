/**
 * @file Analog_Time_Series_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSVAnalogLoaderOptions and CSVAnalogSaverOptions.
 */
#ifndef ANALOG_TIME_SERIES_CSV_SCHEMA_HPP
#define ANALOG_TIME_SERIES_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVAnalogLoaderOptions.
 */
[[nodiscard]] ParameterSchema getCSVAnalogLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVAnalogSaverOptions.
 */
[[nodiscard]] ParameterSchema getCSVAnalogSaverSchema();

#endif// ANALOG_TIME_SERIES_CSV_SCHEMA_HPP

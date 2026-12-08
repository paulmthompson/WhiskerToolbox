/**
 * @file Analog_Time_Series_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSVAnalogLoadFormat and CSVAnalogSaveFormat.
 */
#ifndef ANALOG_TIME_SERIES_CSV_SCHEMA_HPP
#define ANALOG_TIME_SERIES_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVAnalogLoadFormat.
 */
[[nodiscard]] ParameterSchema getCSVAnalogLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVAnalogSaveFormat.
 */
[[nodiscard]] ParameterSchema getCSVAnalogSaverSchema();

#endif// ANALOG_TIME_SERIES_CSV_SCHEMA_HPP

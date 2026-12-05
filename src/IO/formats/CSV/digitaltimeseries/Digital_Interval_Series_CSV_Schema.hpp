/**
 * @file Digital_Interval_Series_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV DigitalIntervalSeries loader/saver options.
 */
#ifndef DIGITAL_INTERVAL_SERIES_CSV_SCHEMA_HPP
#define DIGITAL_INTERVAL_SERIES_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVIntervalLoaderOptions.
 */
[[nodiscard]] ParameterSchema getCSVIntervalLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVIntervalSaverOptions.
 */
[[nodiscard]] ParameterSchema getCSVIntervalSaverSchema();

#endif// DIGITAL_INTERVAL_SERIES_CSV_SCHEMA_HPP

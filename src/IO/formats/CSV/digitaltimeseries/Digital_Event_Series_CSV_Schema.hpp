/**
 * @file Digital_Event_Series_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV DigitalEventSeries loader/saver options.
 */
#ifndef DIGITAL_EVENT_SERIES_CSV_SCHEMA_HPP
#define DIGITAL_EVENT_SERIES_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVEventLoadFormat.
 */
[[nodiscard]] ParameterSchema getCSVEventLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVEventMultiFileLoadFormat.
 */
[[nodiscard]] ParameterSchema getCSVEventMultiFileLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVEventSaveFormat.
 */
[[nodiscard]] ParameterSchema getCSVEventSaverSchema();

#endif// DIGITAL_EVENT_SERIES_CSV_SCHEMA_HPP

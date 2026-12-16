/**
 * @file Analog_Time_Series_Parquet_Schema.hpp
 * @brief ParameterSchema factories for ParquetAnalogLoadFormat and ParquetAnalogSaveFormat.
 */
#ifndef ANALOG_TIME_SERIES_PARQUET_SCHEMA_HPP
#define ANALOG_TIME_SERIES_PARQUET_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for ParquetAnalogLoadFormat.
 */
[[nodiscard]] ParameterSchema getParquetAnalogLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for ParquetAnalogSaveFormat.
 */
[[nodiscard]] ParameterSchema getParquetAnalogSaverSchema();

#endif// ANALOG_TIME_SERIES_PARQUET_SCHEMA_HPP

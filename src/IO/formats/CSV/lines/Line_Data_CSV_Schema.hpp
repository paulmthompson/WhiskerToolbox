/**
 * @file Line_Data_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV LineData loader and saver options.
 */
#ifndef LINE_DATA_CSV_SCHEMA_HPP
#define LINE_DATA_CSV_SCHEMA_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVSingleFileLineLoadFormat.
 */
[[nodiscard]] DATAMANAGERIO_EXPORT ParameterSchema getCSVSingleFileLineLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVMultiFileLineLoadFormat.
 */
[[nodiscard]] DATAMANAGERIO_EXPORT ParameterSchema getCSVMultiFileLineLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVSingleFileLineSaveFormat.
 */
[[nodiscard]] DATAMANAGERIO_EXPORT ParameterSchema getCSVSingleFileLineSaverSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVMultiFileLineSaveFormat.
 */
[[nodiscard]] DATAMANAGERIO_EXPORT ParameterSchema getCSVMultiFileLineSaverSchema();

#endif// LINE_DATA_CSV_SCHEMA_HPP

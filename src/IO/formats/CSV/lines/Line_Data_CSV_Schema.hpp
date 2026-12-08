/**
 * @file Line_Data_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV LineData loader and saver options.
 */
#ifndef LINE_DATA_CSV_SCHEMA_HPP
#define LINE_DATA_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVSingleFileLineLoadFormat.
 */
[[nodiscard]] ParameterSchema getCSVSingleFileLineLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVMultiFileLineLoadFormat.
 */
[[nodiscard]] ParameterSchema getCSVMultiFileLineLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVSingleFileLineSaveFormat.
 */
[[nodiscard]] ParameterSchema getCSVSingleFileLineSaverSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVMultiFileLineSaveFormat.
 */
[[nodiscard]] ParameterSchema getCSVMultiFileLineSaverSchema();

#endif// LINE_DATA_CSV_SCHEMA_HPP

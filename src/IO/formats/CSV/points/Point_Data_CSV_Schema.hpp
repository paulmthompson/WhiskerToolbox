/**
 * @file Point_Data_CSV_Schema.hpp
 * @brief ParameterSchema factories for CSV and DLC PointData loader/saver options.
 */
#ifndef POINT_DATA_CSV_SCHEMA_HPP
#define POINT_DATA_CSV_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for CSVPointLoaderOptions.
 */
[[nodiscard]] ParameterSchema getCSVPointLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for DLCPointLoaderOptions.
 */
[[nodiscard]] ParameterSchema getDLCPointLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for CSVPointSaverOptions.
 */
[[nodiscard]] ParameterSchema getCSVPointSaverSchema();

#endif// POINT_DATA_CSV_SCHEMA_HPP

/**
 * @file HDF5_Load_Formats_Schema.hpp
 * @brief ParameterSchema factories for HDF5 Line, DigitalEvent, DigitalInterval, Analog, Time, and Media loaders.
 *
 * Provides annotated `ParameterSchema` builders for each HDF5 load format struct so
 * `HDF5FormatLoader::getLoaderInfo()` can expose field metadata without pulling `reflect-cpp`
 * reflection templates into format-loader headers.
 *
 * @note Owns only schema factory declarations; option struct definitions live in `HDF5_Load_Formats.hpp`.
 */
#ifndef HDF5_LOAD_FORMATS_SCHEMA_HPP
#define HDF5_LOAD_FORMATS_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

[[nodiscard]] ParameterSchema getHDF5LineLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5DigitalEventLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5DigitalIntervalLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5AnalogLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5TimeFrameLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5MediaLoaderSchema();

#endif// HDF5_LOAD_FORMATS_SCHEMA_HPP

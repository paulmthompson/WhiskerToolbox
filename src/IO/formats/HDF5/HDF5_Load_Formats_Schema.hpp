/**
 * @file HDF5_Load_Formats_Schema.hpp
 * @brief ParameterSchema factories for HDF5 Line, DigitalEvent, DigitalInterval, Analog, and Time loaders.
 */
#ifndef HDF5_LOAD_FORMATS_SCHEMA_HPP
#define HDF5_LOAD_FORMATS_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

[[nodiscard]] ParameterSchema getHDF5LineLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5DigitalEventLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5DigitalIntervalLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5AnalogLoaderSchema();
[[nodiscard]] ParameterSchema getHDF5TimeFrameLoaderSchema();

#endif// HDF5_LOAD_FORMATS_SCHEMA_HPP

/**
 * @file Spike2PythonFormatLoader_Schema.hpp
 * @brief ParameterSchema factories for Spike2/SonPy loader options.
 */
#ifndef SPIKE2_PYTHON_FORMAT_LOADER_SCHEMA_HPP
#define SPIKE2_PYTHON_FORMAT_LOADER_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for Spike2ProcessingOptions.
 */
[[nodiscard]] ParameterSchema getSpike2ProcessingOptionsSchema();

/**
 * @brief Build the annotated ParameterSchema for Spike2SonPyLoaderOptions.
 */
[[nodiscard]] ParameterSchema getSpike2SonPyLoaderSchema();

#endif// SPIKE2_PYTHON_FORMAT_LOADER_SCHEMA_HPP

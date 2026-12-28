/**
 * @file Media_Data_Image_Schema.hpp
 * @brief ParameterSchema factory for OpenCV image-sequence `MediaData` load options.
 *
 * Exposes an annotated `ParameterSchema` built from `ImageSequenceMediaLoadFormat` for
 * `LoaderInfo` metadata and schema-driven import forms without leaking `reflect-cpp`
 * template instantiation into callers.
 *
 * @note Owns only schema extraction and field tooltips; option parsing and directory
 *       scanning live in `Media_Data_Image.hpp/.cpp`.
 */

#ifndef MEDIA_DATA_IMAGE_SCHEMA_HPP
#define MEDIA_DATA_IMAGE_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated `ParameterSchema` for `ImageSequenceMediaLoadFormat`.
 */
[[nodiscard]] ParameterSchema getImageSequenceMediaLoaderSchema();

#endif// MEDIA_DATA_IMAGE_SCHEMA_HPP

/**
 * @file Mask_Data_Image_Schema.hpp
 * @brief ParameterSchema factories for OpenCV binary image MaskData loader/saver options.
 */
#ifndef MASK_DATA_IMAGE_SCHEMA_HPP
#define MASK_DATA_IMAGE_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

/**
 * @brief Build the annotated ParameterSchema for ImageMaskLoaderOptions.
 */
[[nodiscard]] ParameterSchema getImageMaskLoaderSchema();

/**
 * @brief Build the annotated ParameterSchema for ImageMaskSaverOptions.
 */
[[nodiscard]] ParameterSchema getImageMaskSaverSchema();

#endif// MASK_DATA_IMAGE_SCHEMA_HPP

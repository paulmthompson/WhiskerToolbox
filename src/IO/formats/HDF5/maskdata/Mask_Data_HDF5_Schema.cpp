/**
 * @file Mask_Data_HDF5_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for HDF5MaskLoadFormat.
 */
#include "Mask_Data_HDF5_Schema.hpp"

#include "Mask_Data_HDF5.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getHDF5MaskLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5MaskLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "frame_key").tooltip =
                "Dataset name for frame indices aligned with each mask (default: frames)";
        requireField(schema, "x_key").tooltip =
                "Dataset name for ragged x pixel coordinates per frame (default dataset name: widths)";
        requireField(schema, "y_key").tooltip =
                "Dataset name for ragged y pixel coordinates per frame (default dataset name: heights)";
        requireField(schema, "width").tooltip =
                "Optional image width in pixels associated with the loaded mask coordinates";
        requireField(schema, "height").tooltip =
                "Optional image height in pixels associated with the loaded mask coordinates";
    });
}

/**
 * @file Mask_Data_HDF5_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for HDF5 MaskData loader options.
 */
#include "Mask_Data_HDF5_Schema.hpp"

#include "Mask_Data_HDF5.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getHDF5MaskLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5MaskLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip =
                "Path to the HDF5 file containing frame indices and per-frame mask coordinate datasets";
        requireField(schema, "frame_key").tooltip =
                "Dataset name for frame indices aligned with each mask (default: frames)";
        requireField(schema, "x_key").tooltip =
                "Dataset name for ragged x pixel coordinates per frame (default dataset name: widths)";
        requireField(schema, "y_key").tooltip =
                "Dataset name for ragged y pixel coordinates per frame (default dataset name: heights)";
    });
}

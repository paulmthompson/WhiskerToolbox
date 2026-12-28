/**
 * @file HDF5_Load_Formats_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for HDF5 load format structs.
 */
#include "HDF5_Load_Formats_Schema.hpp"

#include "HDF5_Load_Formats.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getHDF5LineLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5LineLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "frame_key").tooltip =
                "Dataset path for frame indices aligned with each line (default: frames)";
        requireField(schema, "x_key").tooltip =
                "Dataset path for ragged x coordinates per frame (legacy default: y)";
        requireField(schema, "y_key").tooltip =
                "Dataset path for ragged y coordinates per frame (legacy default: x)";
        requireField(schema, "width").tooltip =
                "Optional image width in pixels associated with the loaded line coordinates";
        requireField(schema, "height").tooltip =
                "Optional image height in pixels associated with the loaded line coordinates";
    });
}

ParameterSchema getHDF5DigitalEventLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5DigitalEventLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "data_key").tooltip =
                "Dataset path for bit-packed unsigned TTL samples (Wavesurfer layout)";
        requireField(schema, "channel").tooltip =
                "Bit index (0-15) to extract from bit-packed TTL words";
        requireField(schema, "transition").tooltip =
                "Edge transition triggering events in bit-packed layout (rising or falling)";
        requireField(schema, "sweep_row").tooltip =
                "Row index to read from 2D bit-packed datasets (default: 0)";
        requireField(schema, "time_key").tooltip =
                "Dataset path for timestamps in parallel-array layout (alternative to data_key)";
        requireField(schema, "event_key").tooltip =
                "Dataset path for binary event indicators (> 0.5) in parallel-array layout";
        requireField(schema, "scale").tooltip =
                "Timestamp scale factor for parallel-array layout (e.g. sampling rate in Hz)";
        requireField(schema, "scale_divide").tooltip =
                "If true, divide timestamps by scale instead of multiplying (parallel-array layout)";
    });
}

ParameterSchema getHDF5DigitalIntervalLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5DigitalIntervalLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "data_key").tooltip =
                "Dataset path for bit-packed unsigned TTL samples";
        requireField(schema, "channel").tooltip =
                "Bit index (0-15) to extract from bit-packed TTL words";
        requireField(schema, "transition").tooltip =
                "Rising: low->high opens an interval, high->low closes it. Falling: the opposite.";
        requireField(schema, "sweep_row").tooltip =
                "Row index to read from 2D bit-packed datasets (default: 0)";
    });
}

ParameterSchema getHDF5AnalogLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5AnalogLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "time_key").tooltip =
                "Dataset path for floating-point sample timestamps";
        requireField(schema, "value_key").tooltip =
                "Dataset path for analog signal values aligned with time_key";
        requireField(schema, "scale").tooltip =
                "Timestamp scale factor converting timestamps to integer frame indices";
        requireField(schema, "scale_divide").tooltip =
                "If true, divide timestamps by scale instead of multiplying";
    });
}

ParameterSchema getHDF5TimeFrameLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5TimeFrameLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "data_key").tooltip =
                "Dataset path whose sample count determines the identity TimeFrame length";
        requireField(schema, "time_layout").tooltip =
                "Time layout mode (currently only 'identity' is supported)";
        requireField(schema, "sweep_row").tooltip =
                "Row index for 2D datasets (default: 0)";
    });
}

ParameterSchema getHDF5MediaLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<HDF5MediaLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "data_key").tooltip =
                "HDF5 3D uint16 dataset path [frames, height, width] (default: Data)";
    });
}

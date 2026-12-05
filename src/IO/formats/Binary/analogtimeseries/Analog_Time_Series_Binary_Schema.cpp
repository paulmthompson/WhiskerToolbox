/**
 * @file Analog_Time_Series_Binary_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for BinaryAnalogLoaderOptions.
 */
#include "Analog_Time_Series_Binary_Schema.hpp"

#include "Analog_Time_Series_Binary.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getBinaryAnalogLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryAnalogLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip =
                "Path to the binary file; if relative, it is resolved against parent_dir";
        requireField(schema, "parent_dir").tooltip =
                "Base directory used when filepath is not absolute";

        auto & header_size = requireField(schema, "header_size");
        header_size.tooltip = "Number of bytes to skip at the start of the file before sample data";
        header_size.min_value = 0.0;

        auto & num_channels = requireField(schema, "num_channels");
        num_channels.tooltip = "Number of interleaved channels in the binary file";
        num_channels.min_value = 1.0;

        requireField(schema, "use_memory_mapped").tooltip =
                "Use memory-mapped I/O for large files (required for offset, stride, sample type, and scaling options)";

        auto & offset = requireField(schema, "offset");
        offset.tooltip =
                "Starting index in the interleaved stream; per-channel start is offset + channel index (memory-mapped path only)";
        offset.min_value = 0.0;

        auto & stride = requireField(schema, "stride");
        stride.tooltip =
                "Stride between consecutive samples of the same channel in elements; combined with channel count for interleaved data (memory-mapped path)";
        stride.min_value = 1.0;

        auto & binary_data_type = requireField(schema, "binary_data_type");
        binary_data_type.tooltip = "Binary encoding of each sample on disk";
        binary_data_type.allowed_values = {"int8", "int16", "uint16", "float32", "float64"};

        requireField(schema, "scale_factor").tooltip =
                "Multiply each sample by this value after loading (memory-mapped path)";
        requireField(schema, "offset_value").tooltip =
                "Add this value to each sample after scaling (memory-mapped path)";
        requireField(schema, "num_samples").tooltip =
                "Maximum samples per channel to expose; 0 means load all available (memory-mapped path)";
        requireField(schema, "use_tensor_backed").tooltip =
                "Store multi-channel data in a shared TensorData matrix with zero-copy per-channel views (in-memory path, num_channels > 1)";
    });
}

/**
 * @file Analog_Time_Series_Binary_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for BinaryAnalogLoadFormat.
 */
#include "Analog_Time_Series_Binary_Schema.hpp"

#include "Analog_Time_Series_Binary.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getBinaryAnalogLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryAnalogLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "header_size").tooltip =
                "Number of bytes to skip at the start of the file before sample data";
        requireField(schema, "num_channels").tooltip =
                "Number of interleaved channels in the binary file";
        requireField(schema, "use_memory_mapped").tooltip =
                "Use memory-mapped I/O for large files (required for offset, stride, sample type, and scaling options)";
        requireField(schema, "offset").tooltip =
                "Starting index in the interleaved stream; per-channel start is offset + channel index (memory-mapped path only)";
        requireField(schema, "stride").tooltip =
                "Stride between consecutive samples of the same channel in elements; combined with channel count for interleaved data (memory-mapped path)";
        requireField(schema, "binary_data_type").tooltip =
                "Binary encoding of each sample on disk";
        requireField(schema, "scale_factor").tooltip =
                "Multiply each sample by this value after loading (memory-mapped path)";
        requireField(schema, "offset_value").tooltip =
                "Add this value to each sample after scaling (memory-mapped path)";
        requireField(schema, "num_samples").tooltip =
                "Maximum samples per channel to expose; 0 means load all available (memory-mapped path)";
        requireField(schema, "use_tensor_backed").tooltip =
                "Store multi-channel data in a shared TensorData matrix with zero-copy per-channel views (num_channels > 1)";
    });
}

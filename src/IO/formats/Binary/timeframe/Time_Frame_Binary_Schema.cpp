/**
 * @file Time_Frame_Binary_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for binary TimeFrame formats.
 */
#include "Time_Frame_Binary_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Time_Frame_Binary.hpp"

ParameterSchema getBinaryTimeFrameEventsLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryTimeFrameEventsLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "header_size").tooltip =
                "Number of bytes to skip at the start of the file before packed sample data";
        requireField(schema, "data_type_bytes").tooltip =
                "Width of each packed word in bytes: 1 (8 channels), 2 (16), 4 (32), or 8 (64)";
        requireField(schema, "channel").tooltip =
                "Bit index (0-based) within each word whose transitions define TimeFrame timestamps";
        requireField(schema, "transition").tooltip =
                "Rising: low->high transition records a timestamp. Falling: high->low transition records a timestamp.";
    });
}

ParameterSchema getBinaryTimeFrameLengthLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryTimeFrameLengthLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "header_size").tooltip =
                "Number of bytes to skip at the start of the file before sample data";
        requireField(schema, "data_type_bytes").tooltip =
                "Width of each sample word in bytes (1, 2, 4, or 8) used to compute sample count";
    });
}

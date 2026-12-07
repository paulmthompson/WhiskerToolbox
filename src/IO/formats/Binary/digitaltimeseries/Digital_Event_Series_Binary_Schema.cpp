/**
 * @file Digital_Event_Series_Binary_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for BinaryDigitalLoadFormat (events).
 */
#include "Digital_Event_Series_Binary_Schema.hpp"

#include "Binary_Digital_Load_Format.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getBinaryEventLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryDigitalLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "header_size_bytes").tooltip =
                "Number of bytes to skip at the start of the file before packed sample data";
        requireField(schema, "data_type_bytes").tooltip =
                "Width of each packed word in bytes: 1 (8 channels), 2 (16), 4 (32), or 8 (64)";
        requireField(schema, "channel").tooltip =
                "Bit index (0-based) within each word to treat as the digital signal for event detection";
        requireField(schema, "transition_type").tooltip =
                "Rising: low->high transition records an event. Falling: high->low transition records an event.";
    });
}

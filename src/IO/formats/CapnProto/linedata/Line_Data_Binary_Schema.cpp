/**
 * @file Line_Data_Binary_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for CapnProto binary LineData options.
 */
#include "Line_Data_Binary_Schema.hpp"

#include "Line_Data_Binary.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getBinaryLineLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryLineLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "file_path").tooltip =
                "Path to the CapnProto-encoded binary line data file";
    });
}

ParameterSchema getBinaryLineSaverSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<BinaryLineSaverOptions>([](ParameterSchema & schema) {
        requireField(schema, "filename").tooltip = "Output filename for the binary CapnProto file";
        requireField(schema, "parent_dir").tooltip = "Directory in which to create the output file";
    });
}

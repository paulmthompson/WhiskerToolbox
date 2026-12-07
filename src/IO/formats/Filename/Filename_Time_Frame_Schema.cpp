/**
 * @file Filename_Time_Frame_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for FilenameTimeFrameLoadFormat.
 */
#include "Filename_Time_Frame_Schema.hpp"

#include "FilenameTimeFrameLoader.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getFilenameTimeFrameLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<FilenameTimeFrameLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "file_extension").tooltip =
                "Optional file extension filter (e.g. .jpg, .png); leave empty to match all files";
        requireField(schema, "regex_pattern").tooltip =
                "Regular expression with one capture group extracting the integer frame number from each filename";
        requireField(schema, "mode").tooltip =
                "found_values: sparse extracted numbers; zero_to_max: dense [0..max]; min_to_max: dense [min..max]";
        requireField(schema, "sort_ascending").tooltip =
                "Sort extracted timestamps in ascending order when true";
    });
}

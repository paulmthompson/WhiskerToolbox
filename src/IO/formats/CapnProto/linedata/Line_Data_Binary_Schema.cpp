/**
 * @file Line_Data_Binary_Schema.cpp
 * @brief ParameterSchema extraction for CapnProto binary LineData format.
 */
#include "Line_Data_Binary_Schema.hpp"

#include "Line_Data_Binary.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

ParameterSchema getBinaryLineLoaderSchema() {
    return parameter_schema::detail::extractRawParameterSchema<CapnProtoLineFormat>();
}

ParameterSchema getBinaryLineSaverSchema() {
    return parameter_schema::detail::extractRawParameterSchema<CapnProtoLineFormat>();
}

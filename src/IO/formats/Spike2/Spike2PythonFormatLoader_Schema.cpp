/**
 * @file Spike2PythonFormatLoader_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for Spike2/SonPy loader options.
 */
#include "Spike2PythonFormatLoader_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Spike2PythonFormatLoader.hpp"

namespace {

void annotateProcessingSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;
    requireField(schema, "invert").tooltip =
            "Multiply waveform samples by -1 before output or thresholding";
    requireField(schema, "subtract_mean").tooltip =
            "Subtract the channel mean from each waveform sample before output or thresholding";
}

}// namespace

ParameterSchema getSpike2ProcessingOptionsSchema() {
    using parameter_schema::detail::extractParameterSchema;
    return extractParameterSchema<Spike2ProcessingOptions>(annotateProcessingSchema);
}

ParameterSchema getSpike2SonPyLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<Spike2SonPyLoadFormat>([](ParameterSchema & schema) {
        requireField(schema, "channel").tooltip =
                "SonPy channel index to read for this data entry";

        auto & processing = requireField(schema, "processing");
        processing.tooltip =
                "Optional invert and subtract-mean preprocessing applied to ADC waveforms";
        if (processing.nested_schema) {
            annotateProcessingSchema(*processing.nested_schema);
        }

        requireField(schema, "threshold").tooltip =
                "Threshold for deriving digital events or intervals from an ADC waveform";
    });
}

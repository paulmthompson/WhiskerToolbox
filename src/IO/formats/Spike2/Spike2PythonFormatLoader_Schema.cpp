/**
 * @file Spike2PythonFormatLoader_Schema.cpp
 * @brief ParameterSchema extraction and UI annotations for Spike2/SonPy loader options.
 */
#include "Spike2PythonFormatLoader_Schema.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Spike2PythonFormatLoader.hpp"

ParameterSchema getSpike2ProcessingOptionsSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<Spike2ProcessingOptions>([](ParameterSchema & schema) {
        requireField(schema, "invert").tooltip =
                "Multiply waveform samples by -1 before output or thresholding";
        requireField(schema, "subtract_mean").tooltip =
                "Subtract the channel mean from each waveform sample before output or thresholding";
    });
}

ParameterSchema getSpike2SonPyLoaderSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<Spike2SonPyLoaderOptions>([](ParameterSchema & schema) {
        requireField(schema, "filepath").tooltip = "Path to a CED Spike2 .smr or .smrx file";
        requireField(schema, "channel").tooltip =
                "SonPy channel index to read for this data entry";
        requireField(schema, "processing").tooltip =
                "Optional invert and subtract-mean preprocessing applied to ADC waveforms";
        requireField(schema, "threshold").tooltip =
                "Threshold for deriving digital events or intervals from an ADC waveform";
    });
}

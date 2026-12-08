/// @file GeneralEncoderParamSchemas.hpp
/// @brief ParameterSchema UI-hint annotator for GeneralEncoderModelParams.

#ifndef NEURALYZER_GENERAL_ENCODER_PARAM_SCHEMAS_HPP
#define NEURALYZER_GENERAL_ENCODER_PARAM_SCHEMAS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace dl {

inline void annotateGeneralEncoderModelSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & input_height = requireField(schema, "input_height");
    input_height.display_name = "Input Height";
    input_height.tooltip =
            "Input image height in pixels (resized to this before encoding)";
    input_height.min_value = 1.0;
    input_height.max_value = 4096.0;

    auto & input_width = requireField(schema, "input_width");
    input_width.display_name = "Input Width";
    input_width.tooltip =
            "Input image width in pixels (resized to this before encoding)";
    input_width.min_value = 1.0;
    input_width.max_value = 4096.0;

    auto & output_shape = requireField(schema, "output_shape");
    output_shape.display_name = "Output Shape";
    output_shape.tooltip =
            "Comma-separated output dimensions (excluding batch), e.g.:\n"
            "  384,7,7   — spatial feature map\n"
            "  768,16,16 — larger backbone\n"
            "  512       — 1D feature vector";
}

}// namespace dl

#endif// NEURALYZER_GENERAL_ENCODER_PARAM_SCHEMAS_HPP

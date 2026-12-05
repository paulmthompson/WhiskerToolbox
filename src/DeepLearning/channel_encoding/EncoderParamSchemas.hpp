/// @file EncoderParamSchemas.hpp
/// @brief ParameterSchema UI-hint annotators for per-encoder parameter structs.

#ifndef NEURALYZER_ENCODER_PARAM_SCHEMAS_HPP
#define NEURALYZER_ENCODER_PARAM_SCHEMAS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace dl {

inline void annotateImageEncoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "normalize").tooltip = "Normalize pixel values to [0, 1]";

    auto & chain = requireField(schema, "use_media_processing_chain");
    chain.display_name = "Apply Media processing chain";
    chain.tooltip =
            "When enabled, pixels come from the Media processing chain for "
            "this data key (same as the Media preview). When disabled, uses "
            "raw decoded file pixels.";
}

inline void annotatePoint2DEncoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & mode = requireField(schema, "mode");
    mode.tooltip = "How to rasterize points onto the tensor channel";
    mode.allowed_values = {"Binary", "Heatmap"};

    auto & sigma = requireField(schema, "gaussian_sigma");
    sigma.tooltip = "Sigma for Gaussian heatmap rendering (Heatmap mode only)";
    sigma.min_value = 0.0;
    sigma.max_value = 50.0;
    sigma.is_exclusive_min = true;

    requireField(schema, "normalize").tooltip = "Normalize output channel to [0, 1]";
}

inline void annotateMask2DEncoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & mode = requireField(schema, "mode");
    mode.tooltip = "Rasterization mode for masks";
    mode.allowed_values = {"Binary"};

    requireField(schema, "normalize").tooltip = "Normalize output channel to [0, 1]";
}

inline void annotateLine2DEncoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & mode = requireField(schema, "mode");
    mode.tooltip = "How to rasterize lines onto the tensor channel";
    mode.allowed_values = {"Binary", "Heatmap"};

    auto & sigma = requireField(schema, "gaussian_sigma");
    sigma.tooltip = "Sigma for Gaussian heatmap rendering (Heatmap mode only)";
    sigma.min_value = 0.0;
    sigma.max_value = 50.0;
    sigma.is_exclusive_min = true;

    requireField(schema, "normalize").tooltip = "Normalize output channel to [0, 1]";
}

}// namespace dl

#endif// NEURALYZER_ENCODER_PARAM_SCHEMAS_HPP

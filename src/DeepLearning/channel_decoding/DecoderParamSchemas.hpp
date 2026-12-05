/**
 * @file DecoderParamSchemas.hpp
 * @brief ParameterSchema UI-hint annotators for per-decoder parameter structs.
 */

#ifndef NEURALYZER_DECODER_PARAM_SCHEMAS_HPP
#define NEURALYZER_DECODER_PARAM_SCHEMAS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace dl {

inline void annotateMaskDecoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & threshold = requireField(schema, "threshold");
    threshold.tooltip = "Binary threshold for mask generation";
    threshold.min_value = 0.01;
    threshold.max_value = 1.0;
    threshold.is_exclusive_min = true;
}

inline void annotatePointDecoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "subpixel").tooltip =
            "Enable parabolic subpixel refinement for point localization";

    auto & threshold = requireField(schema, "threshold");
    threshold.tooltip = "Minimum activation for local maxima detection";
    threshold.min_value = 0.01;
    threshold.max_value = 1.0;
    threshold.is_exclusive_min = true;
}

inline void annotateLineDecoderParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & threshold = requireField(schema, "threshold");
    threshold.tooltip = "Binary threshold for line extraction";
    threshold.min_value = 0.01;
    threshold.max_value = 1.0;
    threshold.is_exclusive_min = true;
}

// FeatureVectorDecoderParams has no user-configurable fields — no hints needed.

}// namespace dl

#endif// NEURALYZER_DECODER_PARAM_SCHEMAS_HPP

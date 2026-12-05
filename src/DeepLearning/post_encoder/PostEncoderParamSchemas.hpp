/// @file PostEncoderParamSchemas.hpp
/// @brief ParameterSchema UI-hint annotators for post-encoder module parameter structs.

#ifndef NEURALYZER_POST_ENCODER_PARAM_SCHEMAS_HPP
#define NEURALYZER_POST_ENCODER_PARAM_SCHEMAS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace dl {

// GlobalAvgPoolModuleParams has no user-configurable fields — no hints needed.

inline void annotateSpatialPointModuleSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "interpolation").tooltip =
            "Interpolation strategy for spatial feature extraction";

    auto & point_key = requireField(schema, "point_key");
    point_key.display_name = "Point Key";
    point_key.tooltip =
            "DataManager key for PointData supplying the per-frame query point\n"
            "(only used when Spatial Point Extraction is selected)";
    point_key.dynamic_combo = true;
    point_key.include_none_sentinel = true;
}

}// namespace dl

#endif// NEURALYZER_POST_ENCODER_PARAM_SCHEMAS_HPP

/**
 * @file RunTransformsV2PipelineUIHints.hpp
 * @brief ParameterSchema UI-hint annotator for RunTransformsV2Pipeline command parameters.
 */

#ifndef RUN_TRANSFORMS_V2_PIPELINE_UI_HINTS_HPP
#define RUN_TRANSFORMS_V2_PIPELINE_UI_HINTS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace commands {

inline void annotateRunTransformsV2PipelineSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & input_key = requireField(schema, "input_key");
    input_key.dynamic_combo = true;
    input_key.tooltip = "DataManager key of the input data object";

    auto & output_key = requireField(schema, "output_key");
    output_key.dynamic_combo = true;
    output_key.tooltip = "DataManager key where pipeline output will be stored";

    auto & pipeline_path = requireField(schema, "pipeline_path");
    pipeline_path.path_field_kind = PathFieldKind::FilePath;
    pipeline_path.file_dialog_id = "transformv2_pipeline_open";
    pipeline_path.tooltip =
            "Pipeline JSON file (Browse opens the user pipeline library directory; mutually exclusive with inline_pipeline)";

    auto & inline_pipeline = requireField(schema, "inline_pipeline");
    inline_pipeline.tooltip =
            "Structured inline TransformsV2 PipelineDescriptor JSON object (mutually exclusive with pipeline_path)";
    inline_pipeline.is_advanced = true;

    requireField(schema, "output_time_key").tooltip =
            "TimeFrame key for output data; leave empty to inherit from input_key";
}

}// namespace commands

#endif// RUN_TRANSFORMS_V2_PIPELINE_UI_HINTS_HPP

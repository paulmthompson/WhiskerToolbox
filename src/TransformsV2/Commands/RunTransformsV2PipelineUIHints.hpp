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
            "Pipeline JSON file (Browse opens the user pipeline library directory)";

    requireField(schema, "output_time_key").tooltip =
            "TimeFrame key for output data; leave empty to inherit from input_key";
}

}// namespace commands

#endif// RUN_TRANSFORMS_V2_PIPELINE_UI_HINTS_HPP

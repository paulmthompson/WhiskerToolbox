/**
 * @file BuildTensorDesignUIHints.hpp
 * @brief ParameterSchema UI-hint annotator for BuildTensorDesign command parameters.
 *
 * Supplies human-readable tooltips, path-field metadata, and dynamic combo hints for
 * `BuildTensorDesignParams` without coupling `ParameterSchema` to `TensorDesign`.
 *
 * @note Owns only schema metadata annotations; execution logic lives in `BuildTensorDesign.cpp`.
 */
#ifndef NEURALYZER_TENSORDESIGN_COMMANDS_BUILD_TENSOR_DESIGN_UI_HINTS_HPP
#define NEURALYZER_TENSORDESIGN_COMMANDS_BUILD_TENSOR_DESIGN_UI_HINTS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace commands {

/**
 * @brief Attach tooltips, file-path hints, and dynamic combo metadata to `BuildTensorDesignParams`.
 *
 * @param schema Schema extracted from `BuildTensorDesignParams` to annotate in place.
 * @pre `schema` was extracted from `BuildTensorDesignParams` and contains its fields.
 */
inline void annotateBuildTensorDesignSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & output_key = requireField(schema, "output_key");
    output_key.dynamic_combo = true;
    output_key.tooltip =
            "DataManager key where the assembled TensorData will be registered (overrides JSON tensor_key)";

    auto & design_json_path = requireField(schema, "design_json_path");
    design_json_path.path_field_kind = PathFieldKind::FilePath;
    design_json_path.tooltip =
            "Path to a declarative TensorDesign JSON file (mutually exclusive with inline_design and inline_design_json)";

    auto & inline_design_json = requireField(schema, "inline_design_json");
    inline_design_json.tooltip =
            "Inline declarative TensorDesign JSON envelope string (mutually exclusive with design_json_path and inline_design)";
    inline_design_json.is_advanced = true;

    auto & inline_design = requireField(schema, "inline_design");
    inline_design.tooltip =
            "Structured inline TensorDesignSpec JSON object (mutually exclusive with design_json_path and inline_design_json)";
    inline_design.is_advanced = true;

    requireField(schema, "output_time_key").tooltip =
            "Optional TimeFrame key override; leave empty to resolve from design JSON or row source";

    requireField(schema, "materialize").tooltip =
            "Materialize lazy columns into contiguous Armadillo storage before registering in DataManager";
}

}// namespace commands

#endif// NEURALYZER_TENSORDESIGN_COMMANDS_BUILD_TENSOR_DESIGN_UI_HINTS_HPP

/**
 * @file register_transformsv2_commands.cpp
 * @brief Registers TransformsV2-owned commands and sub-pipeline validator with core registries
 */

#include "TransformsV2/register_transformsv2_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/Validation.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/Commands/RunTransformsV2PipelineAtTime.hpp"
#include "TransformsV2/Commands/RunTransformsV2PipelineAtTimeUIHints.hpp"
#include "TransformsV2/Commands/RunTransformsV2PipelineUIHints.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <optional>
#include <string>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

namespace {

[[nodiscard]] commands::SubPayloadValidationResult validateLoadedSubPipeline(
        TransformPipeline const & pipeline,
        std::optional<DM_DataType> const input_type) {
    commands::SubPayloadValidationResult result;

    if (!input_type.has_value()) {
        result.valid = true;
        return result;
    }

    auto const input_container =
            Neuralyzer::TypeTraits::tryDmDataTypeToContainerTypeIndex(*input_type);
    if (!input_container.has_value()) {
        result.valid = true;
        return result;
    }

    if (pipeline.empty()) {
        result.valid = true;
        result.output_type = input_type;
        return result;
    }

    auto const step_names = pipeline.getStepNames();

    auto const chain = resolveTypeChain(*input_container, step_names);
    if (!chain.all_valid) {
        result.valid = false;
        for (std::size_t i = 0; i < chain.steps.size(); ++i) {
            if (!chain.steps[i].is_valid) {
                result.errors.push_back(
                        "step " + std::to_string(i) + " ('" + step_names[i] +
                        "') is incompatible with input container type '" +
                        chain.steps[i].input_type_name + "'");
            }
        }
        return result;
    }

    result.valid = true;
    result.output_type =
            Neuralyzer::TypeTraits::containerTypeIndexToDmDataType(chain.output_container_type);
    return result;
}

[[nodiscard]] commands::SubPayloadValidationResult validateTransformsV2SubPayload(
        commands::SubPayloadSourceKind const source_kind,
        std::string const & payload,
        std::optional<DM_DataType> const input_type) {
    auto pipeline_res = (source_kind == commands::SubPayloadSourceKind::FilePath)
                                ? Examples::loadPipelineFromFile(payload)
                                : Examples::loadPipelineFromJson(payload);
    if (!pipeline_res) {
        commands::SubPayloadValidationResult result;
        result.valid = false;
        result.errors.emplace_back(pipeline_res.error().what());
        return result;
    }
    return validateLoadedSubPipeline(pipeline_res.value(), input_type);
}

}// namespace

void register_transformsv2_commands() {
    auto & reg = commands::CommandRegistry::instance();

    if (!reg.isKnown("RunTransformsV2PipelineAtTime")) {
        commands::registerTypedCommand<commands::RunTransformsV2PipelineAtTime,
                                       commands::RunTransformsV2PipelineAtTimeParams>(
                reg,
                "RunTransformsV2PipelineAtTime",
                {.name = "RunTransformsV2PipelineAtTime",
                 .description =
                         "Run a saved TransformsV2 pipeline on a single frame",
                 .category = "transforms",
                 .supports_undo = false,
                 .supported_data_types = {"LineData",
                                          "MaskData",
                                          "PointData",
                                          "AnalogTimeSeries",
                                          "RaggedAnalogTimeSeries",
                                          "DigitalEventSeries",
                                          "DigitalIntervalSeries"}},
                commands::annotateRunTransformsV2PipelineAtTimeSchema);
        commands::registerCommandSubPayloadValidator(
                "RunTransformsV2PipelineAtTime", validateTransformsV2SubPayload);
    }

    if (!reg.isKnown("RunTransformsV2Pipeline")) {
        commands::registerTypedCommand<commands::RunTransformsV2Pipeline,
                                       commands::RunTransformsV2PipelineParams>(
                reg,
                "RunTransformsV2Pipeline",
                {.name = "RunTransformsV2Pipeline",
                 .description =
                         "Run a saved TransformsV2 pipeline on an entire data object",
                 .category = "transforms",
                 .supports_undo = false,
                 .supported_data_types = {"LineData",
                                          "MaskData",
                                          "PointData",
                                          "AnalogTimeSeries",
                                          "RaggedAnalogTimeSeries",
                                          "DigitalEventSeries",
                                          "DigitalIntervalSeries",
                                          "TensorData"}},
                commands::annotateRunTransformsV2PipelineSchema);
        commands::registerCommandSubPayloadValidator(
                "RunTransformsV2Pipeline", validateTransformsV2SubPayload);
    }
}

}// namespace Neuralyzer::Transforms::V2

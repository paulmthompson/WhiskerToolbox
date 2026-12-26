/**
 * @file register_transformsv2_commands.cpp
 * @brief Registers TransformsV2-owned commands and sub-pipeline validator with core registries
 */

#include "TransformsV2/register_transformsv2_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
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

[[nodiscard]] DataManagerPipeline::SubPipelineValidationResult validateLoadedSubPipeline(
        TransformPipeline const & pipeline,
        std::optional<DM_DataType> const input_type) {
    DataManagerPipeline::SubPipelineValidationResult result;

    if (!input_type.has_value()) {
        result.m_valid = true;
        return result;
    }

    auto const input_container = Neuralyzer::TypeTraits::tryDmDataTypeToContainerTypeIndex(*input_type);
    if (!input_container.has_value()) {
        result.m_valid = true;
        return result;
    }

    if (pipeline.empty()) {
        result.m_valid = true;
        result.m_output_type = input_type;
        return result;
    }

    std::vector<std::string> step_names;
    step_names.reserve(pipeline.size());
    for (std::size_t i = 0; i < pipeline.size(); ++i) {
        step_names.push_back(pipeline.getStepName(i));
    }

    auto const chain = resolveTypeChain(*input_container, step_names);
    if (!chain.all_valid) {
        result.m_valid = false;
        for (std::size_t i = 0; i < chain.steps.size(); ++i) {
            if (!chain.steps[i].is_valid) {
                result.m_errors.push_back(
                        "step " + std::to_string(i) + " ('" + step_names[i] +
                        "') is incompatible with input container type '" +
                        chain.steps[i].input_type_name + "'");
            }
        }
        return result;
    }

    result.m_valid = true;
    result.m_output_type = Neuralyzer::TypeTraits::containerTypeIndexToDmDataType(chain.output_container_type);
    return result;
}

[[nodiscard]] DataManagerPipeline::SubPipelineValidationResult validateSubPipelineFile(
        std::string const & pipeline_path,
        std::optional<DM_DataType> const input_type) {
    auto pipeline_res = Examples::loadPipelineFromFile(pipeline_path);
    if (!pipeline_res) {
        DataManagerPipeline::SubPipelineValidationResult result;
        result.m_valid = false;
        result.m_errors.emplace_back(pipeline_res.error().what());
        return result;
    }
    return validateLoadedSubPipeline(pipeline_res.value(), input_type);
}

[[nodiscard]] DataManagerPipeline::SubPipelineValidationResult validateSubPipelineJson(
        std::string const & pipeline_json,
        std::optional<DM_DataType> const input_type) {
    auto pipeline_res = Examples::loadPipelineFromJson(pipeline_json);
    if (!pipeline_res) {
        DataManagerPipeline::SubPipelineValidationResult result;
        result.m_valid = false;
        result.m_errors.emplace_back(pipeline_res.error().what());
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
                 .supported_data_types = {"LineData", "MaskData", "PointData"}},
                commands::annotateRunTransformsV2PipelineAtTimeSchema);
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
    }

    DataManagerPipeline::setTransformsV2SubPipelineValidator(validateSubPipelineFile);
    DataManagerPipeline::setTransformsV2InlineSubPipelineValidator(validateSubPipelineJson);
}

}// namespace Neuralyzer::Transforms::V2

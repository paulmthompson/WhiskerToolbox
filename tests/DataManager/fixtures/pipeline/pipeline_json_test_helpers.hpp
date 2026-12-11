#ifndef PIPELINE_JSON_TEST_HELPERS_HPP
#define PIPELINE_JSON_TEST_HELPERS_HPP

/**
 * @file pipeline_json_test_helpers.hpp
 * @brief Build and execute DataManager pipeline configs from typed reflect-cpp parameters
 */

#include "DataManager.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/io/ParameterIO.hpp"

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pipeline_json_test {

using Neuralyzer::Transforms::V2::DataManagerPipelineDescriptor;
using Neuralyzer::Transforms::V2::DataManagerPipelineExecutor;
using Neuralyzer::Transforms::V2::DataManagerPipelineMetadata;
using Neuralyzer::Transforms::V2::DataManagerStepDescriptor;
using Neuralyzer::Transforms::V2::load_data_from_json_config_v2;
using Neuralyzer::Transforms::V2::V2PipelineResult;

/**
 * @brief Parse a JSON string into rfl::Generic (out-of-line to avoid per-TU rfl::json::read instantiations)
 */
rfl::Generic readGenericFromJson(std::string const & json_str);

/**
 * @brief Convert typed transform parameters to rfl::Generic via reflect-cpp JSON
 * @tparam ParamsT Reflect-cpp parameter struct (e.g. MaskAreaParams)
 * @param params Parameter values to serialize
 * @return Generic JSON representation suitable for pipeline step descriptors
 */
template<typename ParamsT>
inline rfl::Generic parametersAsGeneric(ParamsT const & params) {
    auto const json_str = Neuralyzer::Transforms::V2::Examples::saveParametersToJson(params);
    return readGenericFromJson(json_str);
}

/**
 * @brief Build a DataManager pipeline step with typed parameters
 * @tparam ParamsT Reflect-cpp parameter struct for the transform
 * @param additional_input_keys Optional keys for multi-input (binary/n-ary) transforms
 * @param output_time_key Optional TimeKey for output data (must pre-exist in DataManager)
 */
template<typename ParamsT>
inline DataManagerStepDescriptor makeStep(std::string step_id,
                                          std::string transform_name,
                                          std::string input_key,
                                          std::string output_key,
                                          ParamsT const & params,
                                          std::optional<std::vector<std::string>> additional_input_keys =
                                                  std::nullopt,
                                          std::optional<std::string> output_time_key = std::nullopt) {
    return DataManagerStepDescriptor{
            .step_id = std::move(step_id),
            .transform_name = std::move(transform_name),
            .input_key = std::move(input_key),
            .additional_input_keys = std::move(additional_input_keys),
            .output_key = std::move(output_key),
            .parameters = parametersAsGeneric(params),
            .output_time_key = std::move(output_time_key),
    };
}

/**
 * @brief Build a DataManager pipeline descriptor from steps and optional metadata
 */
DataManagerPipelineDescriptor makePipeline(
        std::vector<DataManagerStepDescriptor> steps,
        std::optional<DataManagerPipelineMetadata> metadata = std::nullopt);

/**
 * @brief Build a single-step pipeline with typed parameters
 * @tparam ParamsT Reflect-cpp parameter struct for the transform
 * @param additional_input_keys Optional keys for multi-input (binary/n-ary) transforms
 * @param output_time_key Optional TimeKey for output data (must pre-exist in DataManager)
 */
template<typename ParamsT>
inline DataManagerPipelineDescriptor makeSingleStepPipeline(
        std::string transform_name,
        std::string input_key,
        std::string output_key,
        ParamsT const & params,
        std::string step_id = "1",
        std::optional<std::vector<std::string>> additional_input_keys = std::nullopt,
        std::optional<std::string> output_time_key = std::nullopt) {
    return makePipeline({makeStep(std::move(step_id),
                                  std::move(transform_name),
                                  std::move(input_key),
                                  std::move(output_key),
                                  params,
                                  std::move(additional_input_keys),
                                  std::move(output_time_key))});
}

/**
 * @brief Serialize a pipeline descriptor to nlohmann::json (inner "steps" format)
 */
nlohmann::json pipelineToJson(DataManagerPipelineDescriptor const & pipeline);

/**
 * @brief Wrap a pipeline descriptor in the V1-compatible config array format
 *
 * Format: [{ "transformations": { "metadata": ..., "steps": [...] } }]
 */
nlohmann::json pipelineToV1ConfigArrayJson(DataManagerPipelineDescriptor const & pipeline);

/**
 * @brief Result of loading and executing a pipeline via DataManagerPipelineExecutor
 */
struct PipelineLoadExecuteResult {
    bool load_ok = false;
    V2PipelineResult execution{};
};

/**
 * @brief Load and execute a pipeline via DataManagerPipelineExecutor (in-memory, no filesystem)
 */
PipelineLoadExecuteResult executeViaExecutor(DataManager & dm,
                                             DataManagerPipelineDescriptor const & pipeline);

/**
 * @brief Load and execute a pipeline via load_data_from_json_config_v2 (in-memory, no filesystem)
 */
std::vector<DataInfo> executeViaLoadDataFromJsonConfigV2(
        DataManager & dm,
        DataManagerPipelineDescriptor const & pipeline);

}// namespace pipeline_json_test

#endif// PIPELINE_JSON_TEST_HELPERS_HPP

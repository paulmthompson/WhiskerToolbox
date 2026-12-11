/**
 * @file pipeline_json_test_helpers.cpp
 * @brief Out-of-line implementations for DataManager pipeline JSON test helpers.
 *
 * Keeping rfl::json::write<DataManagerPipelineDescriptor>, rfl::json::read<rfl::Generic>,
 * and nlohmann::json::parse in a single translation unit avoids re-instantiating them in
 * every TransformsV2 algorithm test file.
 */

#include "pipeline_json_test_helpers.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <utility>

namespace pipeline_json_test {

rfl::Generic readGenericFromJson(std::string const & json_str) {
    auto const result = rfl::json::read<rfl::Generic>(json_str);
    return result.value();
}

DataManagerPipelineDescriptor makePipeline(
        std::vector<DataManagerStepDescriptor> steps,
        std::optional<DataManagerPipelineMetadata> metadata) {
    return DataManagerPipelineDescriptor{
            .metadata = std::move(metadata),
            .steps = std::move(steps),
    };
}

nlohmann::json pipelineToJson(DataManagerPipelineDescriptor const & pipeline) {
    return nlohmann::json::parse(rfl::json::write(pipeline));
}

nlohmann::json pipelineToV1ConfigArrayJson(DataManagerPipelineDescriptor const & pipeline) {
    nlohmann::json entry;
    entry["transformations"] = pipelineToJson(pipeline);
    return nlohmann::json::array({std::move(entry)});
}

PipelineLoadExecuteResult executeViaExecutor(DataManager & dm,
                                             DataManagerPipelineDescriptor const & pipeline) {
    DataManagerPipelineExecutor executor(&dm);
    PipelineLoadExecuteResult result;
    result.load_ok = executor.loadFromJson(pipelineToJson(pipeline));
    if (result.load_ok) {
        result.execution = executor.execute();
    }
    return result;
}

std::vector<DataInfo> executeViaLoadDataFromJsonConfigV2(
        DataManager & dm,
        DataManagerPipelineDescriptor const & pipeline) {
    return load_data_from_json_config_v2(&dm, pipelineToV1ConfigArrayJson(pipeline), "");
}

}// namespace pipeline_json_test

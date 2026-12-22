/**
 * @file RunTransformsV2PipelineAtTime.cpp
 * @brief Implementation of RunTransformsV2PipelineAtTime command
 */

#include "Commands/RunTransformsV2PipelineAtTime.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/TransformsV2PipelineOutput.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/utils/DataManagerTemporalSubset.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <exception>
#include <string>
#include <vector>

#include <rfl/json.hpp>

namespace commands {

namespace {

constexpr std::string_view kCommandName = "RunTransformsV2PipelineAtTime";

}// namespace

RunTransformsV2PipelineAtTime::RunTransformsV2PipelineAtTime(
        RunTransformsV2PipelineAtTimeParams p)
    : _params(std::move(p)) {}

std::string RunTransformsV2PipelineAtTime::commandName() const {
    return std::string(kCommandName);
}

std::string RunTransformsV2PipelineAtTime::toJson() const {
    return rfl::json::write(_params);
}

CommandResult RunTransformsV2PipelineAtTime::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error(
                std::string(kCommandName) + " requires CommandContext::data_manager");
    }

    if (_params.input_key.empty()) {
        return CommandResult::error(
                std::string(kCommandName) + ": input_key must not be empty");
    }

    if (_params.output_key.empty()) {
        return CommandResult::error(
                std::string(kCommandName) + ": output_key must not be empty");
    }

    if (_params.pipeline_path.empty()) {
        return CommandResult::error(
                std::string(kCommandName) + ": pipeline_path must not be empty");
    }

    if (!ctx.data_manager->getDataVariant(_params.input_key).has_value()) {
        return CommandResult::error(
                std::string(kCommandName) + ": input_key '" + _params.input_key +
                "' not found in DataManager");
    }

    auto const pipeline_result =
            Neuralyzer::Transforms::V2::Examples::loadPipelineFromFile(_params.pipeline_path);
    if (!pipeline_result) {
        return CommandResult::error(
                std::string(kCommandName) + ": failed to load pipeline '" +
                _params.pipeline_path + "': " +
                pipeline_result.error().what());
    }
    auto const & pipeline = pipeline_result.value();

    auto const time = TimeFrameIndex(_params.time);
    std::string subset_error;
    auto const subset = createTemporalSubset(
            *ctx.data_manager,
            _params.input_key,
            TimeFrameInterval{time, time},
            subset_error);
    if (!subset.has_value()) {
        if (subset_error.empty()) {
            subset_error = "createTemporalSubset failed";
        }
        return CommandResult::error(std::string(kCommandName) + ": " + subset_error);
    }

    using Neuralyzer::Entity::Lineage::OpInputEdge;
    using Neuralyzer::Entity::Lineage::OpInputKind;
    using Neuralyzer::Entity::Lineage::TimeGroupedMapping;
    using Neuralyzer::Entity::Lineage::TimeGroupKind;

    VersionedEntityId const input_vid =
            Neuralyzer::Transforms::V2::snapshotHostedContainerVersion(
                    *ctx.data_manager, _params.input_key);
    VersionedEntityId const prev_out_vid =
            Neuralyzer::Transforms::V2::snapshotHostedContainerVersion(
                    *ctx.data_manager, _params.output_key);

    DataTypeVariant output;
    Neuralyzer::Transforms::V2::PipelineExecutionProvenance prov;
    try {
        output = Neuralyzer::Transforms::V2::executePipelineWithProvenance(
                subset.value(), pipeline, prov);
    } catch (std::exception const & ex) {
        return CommandResult::error(
                std::string(kCommandName) + ": pipeline execution failed: " +
                std::string{ex.what()});
    }

    if (auto const store_error = storePipelineOutputMerged(
                *ctx.data_manager,
                _params.input_key,
                _params.output_key,
                output,
                kCommandName)) {
        return CommandResult::error(*store_error);
    }

    VersionedEntityId const new_out_vid =
            Neuralyzer::Transforms::V2::snapshotHostedContainerVersion(
                    *ctx.data_manager, _params.output_key);
    if (new_out_vid.isValid() && (!prev_out_vid.isValid() || prev_out_vid != new_out_vid)) {
        std::vector<OpInputEdge> input_edges;
        if (input_vid.isValid()) {
            input_edges.push_back(OpInputEdge{
                    .source = input_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U});
        }
        if (prev_out_vid.isValid() && prev_out_vid.id == new_out_vid.id &&
            prev_out_vid != input_vid) {
            input_edges.push_back(OpInputEdge{
                    .source = prev_out_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 1U});
        }
        prov.mapping = TimeGroupedMapping{
                .kind = TimeGroupKind::AllToOneByTime,
                .retained_src_frame_rle = {}};
        static_cast<void>(Neuralyzer::Transforms::V2::commitHostedPipelineOpNode(
                *ctx.data_manager, _params.output_key, input_edges, prov, 0U));
    }

    return CommandResult::ok({_params.output_key});
}

}// namespace commands

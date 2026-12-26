/**
 * @file RunTransformsV2PipelineAtTime.hpp
 * @brief Command to run a saved TransformsV2 pipeline on a single frame
 */

#ifndef RUN_TRANSFORMS_V2_PIPELINE_AT_TIME_COMMAND_HPP
#define RUN_TRANSFORMS_V2_PIPELINE_AT_TIME_COMMAND_HPP

#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"

#include <rfl/Generic.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace commands {

/**
 * @brief Parameters for `RunTransformsV2PipelineAtTime`
 */
struct RunTransformsV2PipelineAtTimeParams {
    std::string input_key;
    std::string output_key;
    /// Frame index; sequence JSON may use "${current_frame}" / "${mark_frame}" templates
    int64_t time = 0;
    /// Path to a saved TransformsV2 pipeline JSON file (mutually exclusive with `inline_pipeline`).
    std::optional<std::string> pipeline_path{};
    /// Structured inline `PipelineDescriptor` JSON object (mutually exclusive with `pipeline_path`).
    std::optional<rfl::Generic> inline_pipeline{};
};

/**
 * @brief Runs a saved or inline TransformsV2 pipeline on one frame
 */
class RunTransformsV2PipelineAtTime : public ICommand {
public:
    /**
     * @brief Construct from deserialized parameters
     */
    explicit RunTransformsV2PipelineAtTime(RunTransformsV2PipelineAtTimeParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;

    /// @pre `ctx.data_manager` is non-null; `input_key` and `output_key` are non-empty
    /// @pre Exactly one of non-empty `pipeline_path` or `inline_pipeline` is provided
    /// @pre `input_key` exists in the DataManager
    /// @post On success, `output_key` is created or updated with pipeline output at `time`
    CommandResult execute(CommandContext const & ctx) override;

private:
    RunTransformsV2PipelineAtTimeParams _params;
};

}// namespace commands

#endif// RUN_TRANSFORMS_V2_PIPELINE_AT_TIME_COMMAND_HPP

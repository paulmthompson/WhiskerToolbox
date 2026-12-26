/**
 * @file BuildTensorDesign.hpp
 * @brief Headless command executing a declarative TensorDesign JSON specification into DataManager
 *
 * Bridges declarative `TensorDesignSpec` JSON workflows (multi-source `PointData`, `AnalogTimeSeries`,
 * `LineData`, `MaskData`, and event/interval reductions) into the `ICommand` architecture so
 * headless command sequences and serialized workflows can assemble multi-column `TensorData` tables
 * with full `ProvenanceDag` `"TensorDesign"` `OpNode` recording.
 *
 * @note Owns only command parameter deserialization, file reading, and delegation to
 *       `TensorDesignBuilder`; lazy-column execution and preset expansion remain in `TensorDesignBuilder`.
 */
#ifndef NEURALYZER_TENSORDESIGN_COMMANDS_BUILD_TENSOR_DESIGN_HPP
#define NEURALYZER_TENSORDESIGN_COMMANDS_BUILD_TENSOR_DESIGN_HPP

#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"

#include <rfl/Generic.hpp>

#include <optional>
#include <string>

namespace commands {

/**
 * @brief Parameters for `BuildTensorDesign`.
 */
struct BuildTensorDesignParams {
    /// Destination key in DataManager for the built TensorData (overrides tensor_key in JSON when non-empty).
    std::string output_key;
    /// Optional path to a declarative TensorDesign JSON file (mutually exclusive with inline_design / inline_design_json).
    std::optional<std::string> design_json_path{};
    /// Optional inline declarative TensorDesign JSON string (mutually exclusive with design_json_path / inline_design).
    std::optional<std::string> inline_design_json{};
    /// Optional structured inline TensorDesignSpec JSON object supporting typed --var substitution.
    std::optional<rfl::Generic> inline_design{};
    /// Optional TimeKey override (when absent/empty, resolves from design JSON or row source).
    std::optional<std::string> output_time_key{};
    /// When true, materialize lazy columns into contiguous Armadillo storage before registration.
    bool materialize = false;
};

/**
 * @brief Command that compiles a declarative TensorDesign JSON spec and registers the TensorData.
 */
class BuildTensorDesign final : public ICommand {
public:
    /**
     * @brief Construct from deserialized command parameters.
     */
    explicit BuildTensorDesign(BuildTensorDesignParams params);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;

    /// @pre `ctx.data_manager` is non-null.
    /// @pre Exactly one of non-empty `design_json_path`, `inline_design`, or non-empty `inline_design_json` is provided.
    /// @post On success, the assembled `TensorData` is registered under `output_key` (or design JSON `tensor_key`).
    CommandResult execute(CommandContext const & ctx) override;

private:
    BuildTensorDesignParams _params;
};

}// namespace commands

#endif// NEURALYZER_TENSORDESIGN_COMMANDS_BUILD_TENSOR_DESIGN_HPP

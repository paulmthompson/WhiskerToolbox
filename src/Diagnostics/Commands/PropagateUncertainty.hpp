/**
 * @file PropagateUncertainty.hpp
 * @brief Headless command executing shadow-DAG uncertainty propagation and registering summary/draw tensors.
 *
 * Bridges shadow-DAG uncertainty propagation (`CompiledShadowDag`, `MonteCarloPropagator`, and
 * `DeltaIntervalPropagator`) and summary materialization (`UncertaintyConsumers`) into the
 * `ICommand` architecture so headless command sequences and serialized JSON workflows can attach
 * measurement noise to upstream roots, propagate that uncertainty to any derived
 * `AnalogTimeSeries` or 2D `TensorData`, and register standard 2D summary and optional 3D
 * draw/bounds `TensorData` outputs for downstream export.
 *
 * @note Owns only command parameter deserialization, `DataManager` key resolution, strategy
 *       dispatch, and output tensor registration; provenance replay and statistical summaries
 *       remain in `CompiledShadowDag`, `MonteCarloPropagator`, and `UncertaintyConsumers`.
 */

#ifndef NEURALYZER_DIAGNOSTICS_COMMANDS_PROPAGATE_UNCERTAINTY_HPP
#define NEURALYZER_DIAGNOSTICS_COMMANDS_PROPAGATE_UNCERTAINTY_HPP

#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace commands {

/**
 * @brief Per-root isotropic Gaussian measurement noise specification addressed by DataManager key.
 */
struct RootUncertaintyInput {
    /// DataManager key of an upstream root container (e.g. "kp1")
    std::string data_key;

    /// Independent per-sample isotropic Gaussian standard deviation in native container units (must be >= 0)
    double isotropic_sd = 0.0;

    /// Optional constant-across-session shared offset standard deviation per axis (must be >= 0)
    double shared_offset_sd = 0.0;
};

/**
 * @brief Serializable parameters for the `PropagateUncertainty` command.
 */
struct PropagateUncertaintyParams {
    /// DataManager key of the derived target container to evaluate (e.g. "joint_angle")
    std::string target_key;

    /// Propagation strategy identifier ("ensemble" or "interval")
    std::string strategy = "ensemble";

    /// Number of Monte Carlo draws when strategy == "ensemble" (must be >= 1)
    std::size_t num_draws = 64;

    /// Deterministic master PRNG seed
    std::uint64_t seed = 42;

    /// Confidence interval coverage probability strictly inside (0, 1)
    double confidence_level = 0.95;

    /// 0-based feature column index of the target to summarize into `output_key`
    std::size_t feature_col = 0;

    /// Upstream root containers and their noise standard deviations
    std::vector<RootUncertaintyInput> root_uncertainties;

    /// Destination DataManager key for the 2D summary TensorData [N, 4-5] (optional if `output_draws_key` is set)
    std::string output_key;

    /// Optional destination DataManager key for the raw 3D draws TensorData [K, N, C]
    std::optional<std::string> output_draws_key;

    /// Semantic uncertainty budget label recorded in the produced "PropagateUncertainty" OpNode recipe
    std::string source_label = "input_measurement";
};

/**
 * @brief Command that propagates root uncertainties across a derived container's provenance DAG.
 */
class PropagateUncertainty final : public ICommand {
public:
    /**
     * @brief Construct from deserialized command parameters.
     */
    explicit PropagateUncertainty(PropagateUncertaintyParams params);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;

    /**
     * @brief Resolve target and root keys, run shadow-DAG propagation, and register output tensors.
     *
     * @pre `ctx.data_manager` is non-null.
     * @pre `target_key` resolves to an existing `AnalogTimeSeries` or 2D `TensorData`.
     * @pre At least one of `output_key` or `output_draws_key` is non-empty.
     * @post On success, requested summary and/or draw `TensorData` keys are registered in
     *       `ctx.data_manager` with `ContainerOrigin::Derived` and linked to `target_key` and
     *       reachable root containers via a `"PropagateUncertainty"` `OpNode` in `EntityRegistry`.
     */
    CommandResult execute(CommandContext const & ctx) override;

private:
    PropagateUncertaintyParams _params;
};

}// namespace commands

#endif// NEURALYZER_DIAGNOSTICS_COMMANDS_PROPAGATE_UNCERTAINTY_HPP

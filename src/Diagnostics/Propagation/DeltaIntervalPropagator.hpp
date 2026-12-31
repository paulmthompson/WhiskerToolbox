/**
 * @file DeltaIntervalPropagator.hpp
 * @brief First-order coordinate-wise Delta-method propagator driving `CompiledShadowDag` into `IntervalTensor`.
 *
 * Implements deterministic linearized error propagation (Gauss error propagation / Delta method):
 * perturbs each independent coordinate axis of each upstream root by `±h` via
 * `CoordinateShiftPerturbation`, replays the compiled subgraph through
 * `CompiledShadowDag::evaluateOnce`, accumulates first-order variance
 * `Var(y) = sum_i ((y(+h) - y(-h)) / (2h) * sigma_i)^2`, and emits symmetric Gaussian confidence
 * bounds `nominal ± z(confidence_level) * sqrt(Var(y))` packed as a 3-slice `IntervalTensor`.
 *
 * For multi-input geometric transforms (such as 3-keypoint planar angles), coordinate-wise central
 * differences avoid rigid-translation cancellation while executing only `2 * sum(axes)` passes.
 * Because bounds are linearized and carry no draw distribution, downstream bias consumers return
 * `std::nullopt`.
 *
 * @note Owns only the coordinate-wise finite-difference loop and `IntervalTensor` assembly;
 *       DAG compilation lives in `CompiledShadowDag` and axis shifts live in `Perturbations/`.
 */

#ifndef NEURALYZER_DIAGNOSTICS_PROPAGATION_DELTA_INTERVAL_PROPAGATOR_HPP
#define NEURALYZER_DIAGNOSTICS_PROPAGATION_DELTA_INTERVAL_PROPAGATOR_HPP

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

class IPayloadProvider;

namespace Neuralyzer::Diagnostics {

class CompiledShadowDag;

/**
 * @brief Per-root isotropic standard deviation entry for Delta-method propagation.
 */
struct DeltaRootSpec {
    /// Immutable `ContainerEntity` ID of the root container to differentiate (survives container renames).
    EntityId root_container_id{0};

    /// Standard deviation in native coordinate/signal units (must be finite and >= 0).
    double isotropic_sd = 0.0;
};

/**
 * @brief Configuration for first-order coordinate-wise Delta-method propagation.
 */
struct DeltaIntervalConfig {
    /// Target container revision (`version == 0` resolves current `edit_version`).
    VersionedEntityId target{};

    /// Upstream root containers and their coordinate standard deviations.
    std::vector<DeltaRootSpec> perturbations;

    /// Nominal confidence interval coverage strictly inside `(0, 1)`.
    double confidence_level = 0.95;

    /// Finite-difference half-step as a fraction of `isotropic_sd` (must be > 0).
    double relative_step_fraction = 0.05;
};

/**
 * @brief Result returned by `propagateDeltaInterval`.
 */
struct DeltaIntervalResult {
    /// Propagated `IntervalTensor` (`3D [3, N_rows, C_features]` + `2D [N_rows, C_features]` nominal).
    PropagatedUncertainty uncertainty;

    /// Number of compiled ancestor `OpNode`s replayed per pass.
    std::size_t compiled_node_count = 0;

    /// Total finite-difference evaluation passes executed (`2 * sum(active_axes)`).
    std::size_t evaluation_passes = 0;
};

/**
 * @brief Compile a `CompiledShadowDag` and propagate root uncertainties via central-difference Delta method.
 *
 * @param base_payloads Read-only payload provider supplying `EntityRegistry` and baseline payloads.
 * @param config Target, root standard deviations, confidence level, and finite-difference step fraction.
 * @return `DeltaIntervalResult` containing an `IntervalTensor`, or a diagnostic error string.
 *
 * @pre `!config.perturbations.empty()`, `0 < config.confidence_level < 1`, and `config.relative_step_fraction > 0`
 * @pre `!dag.hasTemporalOrGlobalCoupling()` on the compiled subgraph (uniform whole-series shifts are valid only for `PointwiseCoupling`; enforcement: returns `std::unexpected`)
 * @post Zero `EntityRegistry` slot allocations and zero `OpNode` commits occur during replay.
 */
[[nodiscard]] std::expected<DeltaIntervalResult, std::string> propagateDeltaInterval(
        IPayloadProvider const & base_payloads,
        DeltaIntervalConfig const & config);

/**
 * @brief Execute central-difference Delta-method propagation over an already-compiled `CompiledShadowDag`.
 *
 * Note: `config.target` is ignored in favor of `dag.targetVid()`.
 *
 * @pre `!dag.hasTemporalOrGlobalCoupling()` (enforcement: returns `std::unexpected`)
 */
[[nodiscard]] std::expected<DeltaIntervalResult, std::string> propagateDeltaInterval(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        DeltaIntervalConfig const & config);

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_PROPAGATION_DELTA_INTERVAL_PROPAGATOR_HPP

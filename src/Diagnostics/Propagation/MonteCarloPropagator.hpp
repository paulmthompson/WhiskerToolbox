/**
 * @file MonteCarloPropagator.hpp
 * @brief Monte Carlo uncertainty propagation strategy driving `CompiledShadowDag` into `EnsembleTensor`.
 *
 * Implements a sampling-based input-perturbation propagation strategy: compiles (or reuses) a
 * `CompiledShadowDag`, perturbs each reachable upstream root according to its `RootNoiseModel`
 * using deterministic per-draw `splitmix64` sub-seeds, replays each draw via
 * `CompiledShadowDag::evaluateOnce`, and stacks the resulting target outputs into a 3D
 * `EnsembleTensor` (`[K_draws, N_rows, C_features]`).
 *
 * @note Owns only the Monte Carlo draw loop, deterministic sub-seeding, and `EnsembleTensor`
 *       assembly; DAG compilation lives in `CompiledShadowDag` and container-specific noise
 *       sampling lives in `Perturbations/`.
 */

#ifndef NEURALYZER_DIAGNOSTICS_PROPAGATION_MONTE_CARLO_PROPAGATOR_HPP
#define NEURALYZER_DIAGNOSTICS_PROPAGATION_MONTE_CARLO_PROPAGATOR_HPP

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Diagnostics/Perturbations/GaussianPerturbation.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

class IPayloadProvider;

namespace Neuralyzer::Diagnostics {

class CompiledShadowDag;

/**
 * @brief Associates one immutable upstream root container with its noise model.
 */
struct RootNoiseSpec {
    /// Immutable `ContainerEntity` ID of the root container to perturb (survives container renames).
    EntityId root_container_id{0};

    /// Perturbation model applied to this root on each Monte Carlo draw.
    RootNoiseModel model{IsotropicGaussianNoise{0.0}};
};

/**
 * @brief Configuration for Monte Carlo input-perturbation propagation.
 */
struct MonteCarloConfig {
    /// Target container revision (`version == 0` resolves current `edit_version`).
    VersionedEntityId target{};

    /// Upstream root containers and their noise models.
    std::vector<RootNoiseSpec> perturbations;

    /// Number of Monte Carlo draws to execute (`>= 1`).
    std::size_t num_draws = 64;

    /// Deterministic master PRNG seed.
    std::uint64_t seed = 42;
};

/**
 * @brief Result returned by `propagateMonteCarlo`.
 */
struct MonteCarloResult {
    /// Propagated `EnsembleTensor` (`3D [K_draws, N_rows, C_features]` + `2D [N_rows, C_features]` nominal).
    PropagatedUncertainty uncertainty;

    /// Number of compiled ancestor `OpNode`s replayed on each draw.
    std::size_t compiled_node_count = 0;

    /// Number of draws executed.
    std::size_t num_draws = 0;
};

/**
 * @brief Compile a `CompiledShadowDag` and propagate root noise models via Monte Carlo draws.
 *
 * Supported target container types: `AnalogTimeSeries` (`[N, 1]` nominal / `[K, N, 1]` draws)
 * and 2D `TensorData` (`[N, C]` nominal / `[K, N, C]` draws).
 *
 * @param base_payloads Read-only payload provider supplying `EntityRegistry` and baseline payloads.
 * @param config Target, root noise specifications, draw count, and deterministic seed.
 * @return `MonteCarloResult` containing an `EnsembleTensor`, or a diagnostic error string.
 *
 * @pre `config.num_draws >= 1` and `!config.perturbations.empty()` (enforcement: returns `std::unexpected`)
 * @post Zero `EntityRegistry` slot allocations and zero `OpNode` commits occur during replay.
 */
[[nodiscard]] std::expected<MonteCarloResult, std::string> propagateMonteCarlo(
        IPayloadProvider const & base_payloads,
        MonteCarloConfig const & config);

/**
 * @brief Execute Monte Carlo draws over an already-compiled `CompiledShadowDag`.
 *
 * Useful when callers run multiple noise budgets or seed sweeps over the same compiled subgraph
 * without recompiling `OpNode` recipes.
 */
[[nodiscard]] std::expected<MonteCarloResult, std::string> propagateMonteCarlo(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        MonteCarloConfig const & config);

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_PROPAGATION_MONTE_CARLO_PROPAGATOR_HPP

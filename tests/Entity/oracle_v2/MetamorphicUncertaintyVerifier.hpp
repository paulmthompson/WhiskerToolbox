/**
 * @file MetamorphicUncertaintyVerifier.hpp
 * @brief Metamorphic verifier auditing Laws U1-U4 across CompiledShadowDag uncertainty propagation.
 *
 * Verifies four cross-cutting metamorphic invariants on any hosted provenance subgraph connecting
 * perturbable upstream root containers (`PointData`, `AnalogTimeSeries`, 2D `TensorData`) to a
 * derived `AnalogTimeSeries` or 2D `TensorData` target:
 * - Law U1 (Zero-Noise Identity & Zero Registry Allocation): zero perturbation noise collapses
 *   confidence bounds onto the nominal output with zero standard error, zero bias, and zero
 *   `EntityRegistry` slot or `OpNode` allocations.
 * - Law U2 (RenameData & Bystander-Mutation Invariance): renaming root, intermediate, or target
 *   containers and mutating unreached bystander containers leave propagated 3D draw/bound cubes
 *   bit-for-bit identical.
 * - Law U3 (Small-Noise Interior Convergence): on smooth `PointwiseCoupling` subgraphs, linearized
 *   Delta-method standard errors converge to Monte Carlo standard errors (including combined
 *   per-sample and constant-across-session shared offset noise).
 * - Law U4 (Non-Pointwise CouplingStencil Guard): subgraphs traversing `WindowStencil`,
 *   `IntervalWindowCoupling`, or `GlobalMomentCoupling` deterministically reject uniform
 *   coordinate-shift Delta propagation with `std::unexpected`.
 *
 * @note Test-only verification oracle under `tests/Entity/oracle_v2/`; restores any temporary
 *       container renames and bystander probes before returning.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_METAMORPHIC_UNCERTAINTY_VERIFIER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_METAMORPHIC_UNCERTAINTY_VERIFIER_HPP

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstddef>
#include <random>
#include <span>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Tuning tolerances and draw counts for `verifySubgraphUncertaintyLaws`.
 */
struct UncertaintyLawCheckOptions {
    /// Number of Monte Carlo draws executed for Law U1 zero-noise identity and Law U2 determinism.
    std::size_t zero_noise_draws = 8;

    /// Number of Monte Carlo draws executed for Law U3 small-noise Delta vs. MC SE convergence.
    std::size_t convergence_draws = 512;

    /// Total effective root standard deviation used in Law U3 small-noise convergence checks.
    double small_noise_sd = 1e-2;

    /// Relative tolerance band on `|SE_mc - SE_delta|` for Law U3 (`~6 / sqrt(2 * K)` at K = 512).
    double convergence_rel_tol = 0.22;

    /// Absolute floor tolerance on `|SE_mc - SE_delta|` for Law U3 near zero-derivative rows.
    double convergence_abs_tol = 2e-4;

    /// Enable Law U3 smooth-Jacobian convergence check when `!dag.hasTemporalOrGlobalCoupling()`.
    bool check_law_u3_convergence = true;

    /// Mutate an unreached bystander container during Law U2 (allocates one temporary EntitySlot).
    /// Set to `false` when callers require a strictly slot-neutral EntityRegistry audit.
    bool check_law_u2_bystander_mutation = true;
};

/**
 * @brief Aggregated result returned by `verifySubgraphUncertaintyLaws`.
 */
struct UncertaintyOracleReport {
    bool ok = true;
    std::size_t law_u1_zero_noise_checks = 0;
    std::size_t law_u2_rename_bystander_checks = 0;
    std::size_t law_u3_delta_mc_convergence_checks = 0;
    std::size_t law_u4_non_pointwise_guard_checks = 0;
    std::vector<std::string> violations{};

    /// Format a human-readable diagnostic summary of checked laws and any violations.
    [[nodiscard]] std::string formatReport() const;
};

/**
 * @brief Verify Laws U1-U4 on a hosted root(s) -> derived target provenance subgraph.
 *
 * @param dm Hosted workspace owning `target_container_id`, `root_container_ids`, and `EntityRegistry`.
 * @param target_container_id Derived `AnalogTimeSeries` or 2D `TensorData` `ContainerEntity` ID.
 * @param root_container_ids Non-empty span of upstream root `ContainerEntity` IDs to perturb.
 * @param rng Seeded deterministic PRNG supplying Monte Carlo seeds.
 * @param options Optional draw counts and small-noise convergence tolerances.
 * @return `UncertaintyOracleReport` (`ok == true` iff zero violations occurred).
 */
[[nodiscard]] UncertaintyOracleReport verifySubgraphUncertaintyLaws(
        DataManager & dm,
        EntityId target_container_id,
        std::span<EntityId const> root_container_ids,
        std::mt19937_64 & rng,
        UncertaintyLawCheckOptions const & options = {});

/**
 * @brief Audit Law U1 zero-noise summary invariants (bounds == nominal, finite zero SE & bias)
 *        directly on an already-constructed `PropagatedUncertainty` payload.
 */
[[nodiscard]] UncertaintyOracleReport auditZeroNoiseUncertaintySummaries(
        Diagnostics::PropagatedUncertainty const & unc,
        bool expect_bias_available,
        char const * strategy_label);

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METAMORPHIC_UNCERTAINTY_VERIFIER_HPP

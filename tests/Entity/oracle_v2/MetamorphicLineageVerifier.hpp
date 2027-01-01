/**
 * @file MetamorphicLineageVerifier.hpp
 * @brief Counterfactual metamorphic lineage verifier enforcing Laws M1 and M2 over `TransformsV2` pipelines.
 *
 * Audits recorded `ProvenanceDag` `OpNode` flat-index mappings and temporal `CouplingStencil`s
 * without duplicating algorithm-specific math. Uses `ContainerDigest` 8-byte per-element bit
 * digests (`hashElementsBitExact`) and read-only unbound `executePipeline()` replays:
 * - **Law M1 (Non-Ancestor Counterfactual Invariance):** Perturbing source elements outside output
 *   `y_j`'s claimed ancestor set (`resolveElementToRoots` + `resolveInfluenceWindow` in `ClockTicks`)
 *   leaves `digest(y_j)` bit-identical under `P(X')`.
 * - **Law M2 (Localized Ancestor Sensitivity):** Perturbing a single claimed ancestor `r` of `y_j`
 *   never alters `digest(y_k)` for any output `y_k` whose claimed ancestor set excludes `r`.
 *
 * @note Test-only counterfactual oracle strictly read-only on `DataManager`; allocates zero
 *       `EntityRegistry` slots and never mutates hosted containers.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_METAMORPHIC_LINEAGE_VERIFIER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_METAMORPHIC_LINEAGE_VERIFIER_HPP

#include "Entity/EntityTypes.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <cstddef>
#include <random>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Diagnostic outcome of counterfactual metamorphic lineage verification (`Laws M1 & M2`).
 */
struct MetamorphicVerificationReport {
    bool ok = true;
    std::size_t sampled_outputs_checked = 0;
    std::size_t law_m1_checks = 0;
    std::size_t law_m2_checks = 0;
    std::size_t global_coupling_outputs = 0;
    std::size_t counterfactual_replay_failures = 0;
    std::vector<std::string> violations{};

    [[nodiscard]] std::string formatReport() const;
};

/**
 * @brief Verify Laws M1 and M2 for a hosted derived container produced by @p pipeline from
 *        @p source_container_id inside @p dm.
 *
 * @param dm Read-only session `DataManager` hosting both source and derived containers.
 * @param pipeline Executed `TransformPipeline` whose provenance edge is being audited.
 * @param source_container_id Live `ContainerEntity` ID of the upstream source container `X`.
 * @param derived_container_id Live `ContainerEntity` ID of the derived output container `Y`.
 * @param rng Seeded PRNG used to sample output elements and claimed ancestors.
 * @param max_sampled_outputs Maximum number of output elements `y_j` sampled per call.
 * @return `MetamorphicVerificationReport` (`ok == true` iff zero Law M1 / M2 violations occurred).
 */
[[nodiscard]] MetamorphicVerificationReport verifyPipelineMetamorphicLineage(
        DataManager const & dm,
        Transforms::V2::TransformPipeline const & pipeline,
        EntityId source_container_id,
        EntityId derived_container_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_outputs = 16U);

/**
 * @brief Verify Law M1 counterfactual cell-lineage invariance across multi-hop upstream
 *        `DataContainer` roots for a hosted `"TensorDesign"` `TensorData` container in @p dm.
 *
 * Replays perturbed non-ancestor upstream `DataContainer` clones through intermediate
 * `TransformsV2` `OpNode`s and `TensorDesign::CompiledTensorDesignShadowOp` inside a read-only
 * `OverlayPayloadProvider` (`0` `EntityRegistry` slot or `OpNode` allocations), auditing:
 * - Multi-hop `slot 0` `resolveElementToRoots` ancestry and `ElementGroup` owner isolation,
 * - `ContainerCohort` per-row container slot isolation,
 * - Multi-clock `resolveInfluenceWindow` (`[min_tick, max_tick]`) exclusion across `slots 1..M`
 *   `DataContainer`s (filtering out `TimeFrameClock` and `ConditionFactor` edges), and
 * - `GlobalMomentCoupling` session-wide coupling skips.
 */
[[nodiscard]] MetamorphicVerificationReport verifyTensorDesignMetamorphicLineage(
        DataManager const & dm,
        EntityId tensor_container_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_rows = 12U);

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METAMORPHIC_LINEAGE_VERIFIER_HPP

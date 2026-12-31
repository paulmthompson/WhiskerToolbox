/**
 * @file CompiledShadowDag.hpp
 * @brief Compiled minimal provenance-DAG subgraph for detached single-pass counterfactual replay.
 *
 * Walks backward from a target container revision through `EntityRegistry::findProducerOp`,
 * prunes to the minimal subgraph reachable from a caller-specified set of root containers, and
 * pre-compiles each `"TensorDesign"` and unary `TransformsV2` `OpNode` once into a flat
 * topologically ordered execution plan bound to immutable `VersionedEntityId`s.
 *
 * `CompiledShadowDag` is intentionally strategy-agnostic and noise-agnostic: it executes a single
 * counterfactual pass over a caller-populated `OverlayPayloadProvider` with zero `EntityRegistry`
 * allocations and zero mutations to live containers. Monte Carlo, Delta-method, bootstrap, or
 * sensitivity strategies drive repeated calls to `evaluateOnce()`.
 *
 * @note Owns only provenance subgraph compilation and single-pass detached replay; does not own
 *       PRNG seeding, noise models, or multi-draw aggregation into `PropagatedUncertainty`.
 */

#ifndef NEURALYZER_DIAGNOSTICS_SHADOW_DAG_COMPILED_SHADOW_DAG_HPP
#define NEURALYZER_DIAGNOSTICS_SHADOW_DAG_COMPILED_SHADOW_DAG_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"

#include <cstddef>
#include <expected>
#include <memory>
#include <span>
#include <string>

class IPayloadProvider;
class OverlayPayloadProvider;

namespace Neuralyzer::Diagnostics {

/**
 * @brief Pre-compiled, topologically ordered provenance subgraph for detached shadow replay.
 *
 * Immutable after `compile()`; thread-safe to invoke `evaluateOnce()` concurrently across
 * threads provided each thread supplies its own `OverlayPayloadProvider`.
 */
class CompiledShadowDag {
public:
    /**
     * @brief Compile the minimal ancestor `OpNode` subgraph connecting @p affected_root_ids to @p target.
     *
     * @param base_payloads Read-only payload provider exposing `EntityRegistry`.
     * @param target Target container revision (`version == 0` resolves current `editVersion`).
     * @param affected_root_ids Non-empty list of immutable upstream root `ContainerEntity` IDs.
     * @return Compiled subgraph on success, or a diagnostic error string if `target` is invalid,
     *         unreachable from any listed root, contains an unsupported `OpNode`, or has a cycle.
     *
     * @pre `base_payloads.entityRegistry() != nullptr` (enforcement: returns `std::unexpected`)
     * @pre `target.isValid()` and `!affected_root_ids.empty()` (enforcement: returns `std::unexpected`)
     */
    [[nodiscard]] static std::expected<CompiledShadowDag, std::string> compile(
            IPayloadProvider const & base_payloads,
            VersionedEntityId target,
            std::span<EntityId const> affected_root_ids);

    ~CompiledShadowDag();
    CompiledShadowDag(CompiledShadowDag &&) noexcept;
    CompiledShadowDag & operator=(CompiledShadowDag &&) noexcept;
    CompiledShadowDag(CompiledShadowDag const &) = delete;
    CompiledShadowDag & operator=(CompiledShadowDag const &) = delete;

    /// Resolved target `VersionedEntityId` (with concrete non-zero `version`).
    [[nodiscard]] VersionedEntityId targetVid() const noexcept;

    /// Reachable root `VersionedEntityId`s in the same relative order as `affected_root_ids`.
    [[nodiscard]] std::span<VersionedEntityId const> matchedRootVids() const noexcept;

    /// Number of compiled `OpNode`s executed per `evaluateOnce()` call.
    [[nodiscard]] std::size_t nodeCount() const noexcept;

    /**
     * @brief Composed temporal/global `CouplingStencil` across all compiled edges connecting
     *        `matchedRootVids()` to `targetVid()`.
     */
    [[nodiscard]] Entity::Lineage::CouplingStencil composedPathStencil() const noexcept;

    /**
     * @brief Return `true` when any compiled edge traverses a non-zero `WindowStencil`
     *        (`past_extent > 0 || future_extent > 0`), `IntervalWindowCoupling`, or
     *        `GlobalMomentCoupling`.
     */
    [[nodiscard]] bool hasTemporalOrGlobalCoupling() const noexcept;

    /**
     * @brief Replay every compiled `OpNode` once in topological order over @p overlay.
     *
     * Callers populate @p overlay with counterfactual root payloads prior to calling `evaluateOnce`.
     * Intermediate and target outputs are written strictly into @p overlay; unperturbed inputs fall
     * back to @p overlay's read-only base provider.
     *
     * @param overlay Thread-local overlay receiving intermediate and target outputs.
     * @return Empty expected on success, or a diagnostic error string on replay failure.
     *
     * @post Zero `EntityRegistry` slot allocations and zero `OpNode` commits occur.
     */
    [[nodiscard]] std::expected<void, std::string> evaluateOnce(
            OverlayPayloadProvider & overlay) const;

private:
    struct Impl;
    explicit CompiledShadowDag(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> _impl;
};

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_SHADOW_DAG_COMPILED_SHADOW_DAG_HPP

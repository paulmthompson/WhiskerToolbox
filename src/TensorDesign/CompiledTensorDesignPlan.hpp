/**
 * @file CompiledTensorDesignPlan.hpp
 * @brief IPayloadProvider-backed compiler and lazy/materialized evaluator for declarative tensor designs
 *
 * Compiles a declarative `DesignSpec` (or a recorded `"TensorDesign"` `OpNode`) once against an
 * `IPayloadProvider` and `EntityRegistry`: resolves row-source and external column target
 * `VersionedEntityId`s, validates each `ColumnSpec` statically via `TypeChainResolver`, computes
 * slot-indexed `OpInputEdge` provenance and the `max`-envelope `CouplingStencil`, and evaluates
 * either lazy-column `TensorData` instances (`buildLazy`) or materialized `TensorData` snapshots
 * (`evaluateMaterialized`) by delegating directly to `TransformPipeline` and `GatherPipelineExecutor`.
 *
 * @note Owns row-axis derivation (`EntityId`, `TimeFrameIndex`, `Ordinal`), sibling-column gather
 *       window memoization, and lazy column closure wiring; does not own workspace `TensorData`
 *       registration, container writes, or `EntityRegistry::commitOpNode` provenance commits.
 */
#ifndef NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP
#define NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class DataManager;
class EntityGroupManager;
class EntityRegistry;
class IPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

/**
 * @brief Parse a declarative `DesignSpec` JSON document using `reflect-cpp` (`DefaultIfMissing`).
 */
[[nodiscard]] std::expected<DesignSpec, Transforms::V2::PipelineError>
parseDesignSpecJson(std::string_view json);

/**
 * @brief Serialize a `DesignSpec` into canonical JSON using `reflect-cpp`.
 */
[[nodiscard]] std::string serializeDesignSpecJson(DesignSpec const & spec);

/**
 * @brief Provenance input edges, per-column observer targets, row mapping, and temporal coupling
 *        envelope resolved during `CompiledTensorDesignPlan` compilation.
 *
 * `mapping_input_slot` identifies the primary row-source slot (`0`), and
 * `per_column_observed_entities[c]` lists the upstream `ContainerEntity` IDs whose mutations
 * invalidate lazy column `c`.
 */
struct ResolvedTensorDesignProvenance {
    std::vector<Entity::Lineage::OpInputEdge> input_edges;
    std::vector<std::vector<EntityId>> per_column_observed_entities;
    Entity::Lineage::MappingDescriptor row_mapping{Entity::Lineage::PiecewiseRunMap{}};
    Entity::Lineage::CouplingStencil composed_stencil{Entity::Lineage::PointwiseCoupling{}};
    std::uint16_t mapping_input_slot = 0U;
};

/**
 * @brief Immutable compiled plan for evaluating a `DesignSpec` lazily or into a materialized 2D `TensorData`.
 */
class CompiledTensorDesignPlan {
public:
    /**
     * @brief Compile and statically validate @p spec against live containers and clocks in @p dm.
     */
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromSpec(DataManager const & dm, DesignSpec const & spec);

    /**
     * @brief Compile a recorded `"TensorDesign"` `OpNode` against @p base_payloads and @p registry
     *        using slot-indexed `OpInputEdge` `VersionedEntityId` handles (`RenameData`-immune).
     *
     * @param op Recorded `"TensorDesign"` provenance node
     * @param base_payloads Read-only payload/clock provider supplying referenced revisions
     * @param registry Session entity registry for fallback key/metadata lookup
     * @param groups Optional non-owning `EntityGroupManager` handle (`nullptr` when unused)
     */
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromOpNode(
            Entity::Lineage::OpNode const & op,
            IPayloadProvider const & base_payloads,
            EntityRegistry const & registry,
            EntityGroupManager const * groups = nullptr);

    /**
     * @brief Return the declarative `DesignSpec` compiled into this plan.
     */
    [[nodiscard]] DesignSpec const & spec() const noexcept;

    /**
     * @brief Return the derived Step-0 `RowInputDescriptor` for column pipelines on this table.
     */
    [[nodiscard]] Transforms::V2::RowInputDescriptor rowInputDescriptor() const noexcept;

    /**
     * @brief Return the resolved provenance edges, per-column observer targets, and coupling stencil.
     */
    [[nodiscard]] ResolvedTensorDesignProvenance const & provenance() const noexcept;

    /**
     * @brief Assemble a lazy-column `TensorData` resolving latest container revisions from
     *        @p payloads on demand and wiring `ObserverData` cache invalidation when
     *        @p dm_for_observers is non-null (`nullptr` omits observer wiring).
     *
     * @pre @p payloads, @p registry, and (when non-null) `*dm_for_observers` must outlive the
     *      returned `TensorData` and all lazy column evaluations on it.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            DataManager * dm_for_observers = nullptr) const;

    /**
     * @brief Incrementally rebuild a lazy-column `TensorData` after row-source additions,
     *        deletions, or in-place edits, carrying over cached column floats for all surviving
     *        `(EntityId, edit_version)` rows whose column recipe and external upstream
     *        `VersionedEntityId` dependencies match @p previous_tensor and @p previous_op.
     *
     * @pre @p payloads, @p registry, and (when non-null) `*dm_for_observers` must outlive the
     *      returned `TensorData` and all lazy column evaluations on it.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    rebuildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            TensorData const & previous_tensor,
            Entity::Lineage::OpNode const & previous_op,
            DataManager * dm_for_observers = nullptr) const;

    /**
     * @brief Eagerly evaluate all columns against @p payloads (preferring pinned `OpInputEdge`
     *        `VersionedEntityId` revisions before falling back to latest) with sibling-column
     *        gather-window memoization, returning a materialized 2D `TensorData`.
     */
    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateMaterialized(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) const;

private:
    struct Impl;
    explicit CompiledTensorDesignPlan(std::shared_ptr<Impl const> impl) noexcept;
    std::shared_ptr<Impl const> _impl;
};

}// namespace Neuralyzer::TensorDesign

#endif// NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

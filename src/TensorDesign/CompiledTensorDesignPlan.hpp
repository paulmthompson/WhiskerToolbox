/**
 * @file CompiledTensorDesignPlan.hpp
 * @brief Workspace compiler and lazy/materialized evaluator for declarative `DesignSpec` tables
 *
 * Compiles a declarative `DesignSpec` once against a `DataManager` workspace, resolving row-source
 * and column target handles, statically validating each column's `TransformPipeline` type chain,
 * and deriving output `TensorData` row-axis metadata (`EntityId`, `TimeFrameIndex`, or `Ordinal`).
 * Once compiled, a plan can produce reactive lazy-column `TensorData` tables (`buildLazy`,
 * `rebuildLazy`), nominal materialized snapshots (`materialize(DataManager const &)`), or
 * counterfactual draw snapshots (`materialize(OverlayPayloadProvider const &)`).
 *
 * @note Produces in-memory `TensorData` values without modifying `DataManager`'s container map;
 *       workspace registration and provenance `OpNode` persistence belong to `TensorDesignBuilder`.
 */
#ifndef NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP
#define NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

#include "TensorDesign/TensorDesignSpec.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <expected>
#include <memory>
#include <string>
#include <vector>

class DataManager;
class OverlayPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

class CompiledTensorDesignPlan;

namespace detail {
struct CompiledDesignCore;
[[nodiscard]] std::shared_ptr<CompiledDesignCore const> const &
getCompiledDesignCore(CompiledTensorDesignPlan const & plan) noexcept;
}// namespace detail

/**
 * @brief Immutable compiled plan for building lazy or materialized 2D `TensorData` tables from a `DesignSpec`.
 */
class CompiledTensorDesignPlan {
public:
    /**
     * @brief Compile and statically validate @p spec against live containers, clocks, and groups in @p dm.
     */
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compile(DataManager const & dm, DesignSpec const & spec);

    /**
     * @brief Inspect the step-0 row input domain produced by @p row_source in @p dm
     *        (usable before any columns have been configured).
     */
    [[nodiscard]] static std::expected<Transforms::V2::RowInputDescriptor, Transforms::V2::PipelineError>
    describeRowSource(DataManager const & dm, RowSourceSpec const & row_source);

    /**
     * @brief Return the declarative `DesignSpec` compiled into this plan.
     */
    [[nodiscard]] DesignSpec const & spec() const noexcept;

    /**
     * @brief Return the derived step-0 `RowInputDescriptor` for column pipelines on this table.
     */
    [[nodiscard]] Transforms::V2::RowInputDescriptor rowInputDescriptor() const noexcept;

    /**
     * @brief Return the flattened output column names across all scalar and `[N, K]` block columns.
     */
    [[nodiscard]] std::vector<std::string> expandedColumnNames() const;

    /**
     * @brief Build a lazy-column `TensorData` wired to @p dm for observer cache invalidation
     *        and per-row `edit_version` dirty tracking. Does not register the tensor in @p dm.
     *
     * @pre @p dm must outlive the returned `TensorData` and all lazy column evaluations on it.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazy(DataManager & dm) const;

    /**
     * @brief Build a detached lazy-column `TensorData` against read-only @p dm without observer wiring.
     *
     * @pre @p dm must outlive the returned `TensorData` and all lazy column evaluations on it.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazyReadOnly(DataManager const & dm) const;

    /**
     * @brief Incrementally rebuild a lazy-column `TensorData` after row additions, deletions,
     *        or in-place edits in @p dm, carrying over cached column floats for unchanged
     *        `(EntityId, edit_version)` rows from @p previous_tensor.
     *
     * @pre @p dm must outlive the returned `TensorData` and all lazy column evaluations on it.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    rebuildLazy(DataManager & dm, TensorData const & previous_tensor) const;

    /**
     * @brief Eagerly evaluate all columns against current live data in @p dm into a 2D `TensorData`.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    materialize(DataManager const & dm) const;

    /**
     * @brief Eagerly evaluate all columns against counterfactual @p overlay revisions into a 2D `TensorData`
     *        with zero workspace mutations or observer side effects.
     */
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    materialize(OverlayPayloadProvider const & overlay) const;

private:
    friend std::shared_ptr<detail::CompiledDesignCore const> const &
    detail::getCompiledDesignCore(CompiledTensorDesignPlan const & plan) noexcept;

    explicit CompiledTensorDesignPlan(std::shared_ptr<detail::CompiledDesignCore const> core) noexcept;
    std::shared_ptr<detail::CompiledDesignCore const> _core;
};

}// namespace Neuralyzer::TensorDesign

#endif// NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

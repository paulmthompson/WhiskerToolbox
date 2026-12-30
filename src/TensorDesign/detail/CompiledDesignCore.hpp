/**
 * @file CompiledDesignCore.hpp
 * @brief Shared immutable compiled tensor-design engine backing `CompiledTensorDesignPlan` and `CompiledTensorDesignShadowOp`
 *
 * Orchestrates table compilation across `CompiledRowSource` and `CompiledColumn`, assembles
 * lazy-column `TensorData` instances wired to `DirtyRowColumnCache` and workspace observers, and
 * executes eager materialized 2D `TensorData` evaluations in either `LiveLatest` or
 * `PinnedRevision` mode.
 *
 * @note Internal `TensorDesign` engine shared between workspace evaluation and provenance replay.
 */
#ifndef NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_DESIGN_CORE_HPP
#define NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_DESIGN_CORE_HPP

#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TensorDesign/detail/CompiledColumn.hpp"
#include "TensorDesign/detail/CompiledRowSource.hpp"
#include "TensorDesign/detail/DesignProvenance.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

class DataManager;
class EntityGroupManager;
class IPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {
class CompiledTensorDesignPlan;
}

namespace Neuralyzer::TensorDesign::detail {

/**
 * @brief Shared immutable compiled design state and execution engine.
 */
struct CompiledDesignCore {
    DesignSpec design_spec;
    CompiledRowSource row_source;
    std::vector<CompiledColumn> columns;
    ResolvedTensorDesignProvenance provenance;

    [[nodiscard]] std::vector<std::string> expandedColumnNames() const;

    [[nodiscard]] static std::expected<std::shared_ptr<CompiledDesignCore const>, Transforms::V2::PipelineError>
    compile(
            DesignSpec const & spec,
            IPayloadProvider const & payloads,
            EntityGroupManager const * groups,
            std::span<Entity::Lineage::OpInputEdge const> slot_edges);

    [[nodiscard]] static std::expected<TensorData, Transforms::V2::PipelineError>
    assembleLazy(
            std::shared_ptr<CompiledDesignCore const> const & core,
            IPayloadProvider const & payloads,
            DataManager * dm_for_observers,
            TensorData const * previous_tensor = nullptr,
            Entity::Lineage::OpNode const * previous_op = nullptr);

    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateMaterialized(
            IPayloadProvider const & payloads,
            PayloadResolutionMode mode) const;
};

/**
 * @brief Internal accessor retrieving the compiled core (including resolved provenance edges)
 *        from a `CompiledTensorDesignPlan`.
 */
[[nodiscard]] std::shared_ptr<CompiledDesignCore const> const &
getCompiledDesignCore(CompiledTensorDesignPlan const & plan) noexcept;

}// namespace Neuralyzer::TensorDesign::detail

#endif// NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_DESIGN_CORE_HPP

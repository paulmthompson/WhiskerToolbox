/**
 * @file TensorDesignShadowReplay.hpp
 * @brief Detached provenance-DAG compiler and counterfactual evaluator for recorded `"TensorDesign"` `OpNode`s
 *
 * Pre-compiles a committed `"TensorDesign"` `OpNode` once against a read-only base provider using
 * its pinned slot-indexed `OpInputEdge` `VersionedEntityId` handles (`RenameData`-immune) and
 * evaluates materialized 2D `TensorData` snapshots across thread-local `OverlayPayloadProvider`
 * counterfactual draws with zero `DataManager` coupling and zero `EntityRegistry` mutations.
 *
 * @note Dedicated to recorded `OpNode` replay; live workspace compilation and lazy column building
 *       belong to `CompiledTensorDesignPlan`.
 */
#ifndef NEURALYZER_TENSORDESIGN_SHADOW_REPLAY_HPP
#define NEURALYZER_TENSORDESIGN_SHADOW_REPLAY_HPP

#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <memory>

class IPayloadProvider;
class OverlayPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

namespace detail {
struct CompiledDesignCore;
}

/**
 * @brief Pre-compiled `"TensorDesign"` `OpNode` ready for repeated thread-safe counterfactual replay.
 */
class CompiledTensorDesignShadowOp {
public:
    /**
     * @brief Compile a recorded `"TensorDesign"` `OpNode` against @p base_payloads and its pinned `op.inputs`.
     *
     * @pre `base_payloads.entityRegistry() != nullptr`
     */
    [[nodiscard]] static std::expected<CompiledTensorDesignShadowOp, Transforms::V2::PipelineError>
    compile(Entity::Lineage::OpNode const & op, IPayloadProvider const & base_payloads);

    /**
     * @brief Replay into a materialized 2D `TensorData` against counterfactual @p overlay revisions.
     */
    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluate(OverlayPayloadProvider const & overlay) const;

private:
    explicit CompiledTensorDesignShadowOp(
            std::shared_ptr<detail::CompiledDesignCore const> core) noexcept;
    std::shared_ptr<detail::CompiledDesignCore const> _core;
};

}// namespace Neuralyzer::TensorDesign

#endif// NEURALYZER_TENSORDESIGN_SHADOW_REPLAY_HPP

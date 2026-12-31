/**
 * @file CompiledShadowDag.cpp
 * @brief Implementation of provenance-DAG compilation and single-pass detached replay.
 */

#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/TensorDesignShadowReplay.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Diagnostics {

namespace {

using Neuralyzer::Entity::Lineage::CouplingStencil;
using Neuralyzer::Entity::Lineage::GlobalMomentCoupling;
using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::Lineage::OpNode;
using Neuralyzer::Entity::Lineage::OpOutputEdge;
using Neuralyzer::Entity::Lineage::PointwiseCoupling;
using Neuralyzer::Entity::Lineage::WindowStencil;
using Neuralyzer::Transforms::V2::ComputeContext;
using Neuralyzer::Transforms::V2::ElementRegistry;
using Neuralyzer::Transforms::V2::TransformPipeline;

[[nodiscard]] CouplingStencil extractRecordedOutputStencil(
        OpNode const & op,
        VersionedEntityId const output_vid) noexcept {
    for (OpOutputEdge const & out_edge: op.outputs) {
        if (out_edge.target == output_vid) {
            return out_edge.stencil;
        }
    }
    return PointwiseCoupling{};
}

struct CompiledTransformsV2Node {
    VersionedEntityId input_vid{};
    VersionedEntityId output_vid{};
    TransformPipeline pipeline;
};

struct CompiledTensorDesignShadowNode {
    VersionedEntityId output_vid{};
    Neuralyzer::TensorDesign::CompiledTensorDesignShadowOp shadow_op;
};

using CompiledNode = std::variant<
        CompiledTensorDesignShadowNode,
        CompiledTransformsV2Node>;

[[nodiscard]] std::expected<CompiledTransformsV2Node, std::string> compileTransformsV2Op(
        OpNode const & op,
        VersionedEntityId output_vid) {
    if (op.steps.empty()) {
        return std::unexpected("CompiledShadowDag: encountered OpNode with empty steps");
    }

    std::vector<VersionedEntityId> data_inputs;
    for (OpInputEdge const & edge: op.inputs) {
        if (edge.kind == OpInputKind::DataContainer) {
            data_inputs.push_back(edge.source);
        }
    }
    if (data_inputs.size() != 1U) {
        return std::unexpected(
                "CompiledShadowDag: expected 1 DataContainer input for TransformsV2 OpNode '" +
                op.steps.front().operation_name + "', got " + std::to_string(data_inputs.size()));
    }

    CompiledTransformsV2Node node;
    node.input_vid = data_inputs.front();
    node.output_vid = output_vid;

    auto const & elem_reg = ElementRegistry::instance();
    for (auto const & step: op.steps) {
        std::string const params_json = step.params_json.empty() ? "{}" : step.params_json;
        auto params_any = Neuralyzer::Transforms::V2::Examples::loadParametersForTransform(
                step.operation_name, params_json);
        if (!params_any.has_value()) {
            return std::unexpected(
                    "CompiledShadowDag: failed to load parameters for transform '" +
                    step.operation_name + "'");
        }
        auto step_res = Neuralyzer::Transforms::V2::Examples::createPipelineStepFromRegistry(
                elem_reg, step.operation_name, params_any);
        if (!step_res.has_value()) {
            return std::unexpected(
                    "CompiledShadowDag: failed to compile TransformsV2 OpNode: " +
                    Neuralyzer::Transforms::V2::formatPipelineError(step_res.error()));
        }
        node.pipeline.addStep(std::move(*step_res));
    }

    return node;
}

[[nodiscard]] std::optional<DataTypeVariant> resolveOverlayPayload(
        OverlayPayloadProvider const & overlay,
        VersionedEntityId vid) {
    if (!vid.id.isValid()) {
        return std::nullopt;
    }
    if (vid.version != 0U) {
        return overlay.getPayload(vid);
    }
    return overlay.getLatestPayload(vid.id);
}

[[nodiscard]] std::expected<void, std::string> executeTransformsV2Node(
        CompiledTransformsV2Node const & node,
        OverlayPayloadProvider & overlay) {
    auto const in_var = resolveOverlayPayload(overlay, node.input_vid);
    if (!in_var.has_value()) {
        return std::unexpected("CompiledShadowDag: TransformsV2 node input payload missing in overlay");
    }

    ComputeContext ctx;
    ctx.payload_provider = &overlay;
    ctx.entity_registry = overlay.entityRegistry();

    auto out_var = Neuralyzer::Transforms::V2::executePipeline(in_var.value(), node.pipeline, ctx);
    if (!out_var.has_value()) {
        return std::unexpected(
                "CompiledShadowDag: TransformsV2 replay failed: " +
                Neuralyzer::Transforms::V2::formatPipelineError(out_var.error()));
    }
    overlay.putPayload(node.output_vid, std::move(*out_var));

    return {};
}

}// namespace

struct CompiledShadowDag::Impl {
    VersionedEntityId target_vid{};
    std::vector<VersionedEntityId> matched_root_vids;
    std::vector<CompiledNode> nodes;
    CouplingStencil composed_stencil{PointwiseCoupling{}};
};

CompiledShadowDag::CompiledShadowDag(std::unique_ptr<Impl> impl) noexcept
    : _impl(std::move(impl)) {}

CompiledShadowDag::~CompiledShadowDag() = default;
CompiledShadowDag::CompiledShadowDag(CompiledShadowDag &&) noexcept = default;
CompiledShadowDag & CompiledShadowDag::operator=(CompiledShadowDag &&) noexcept = default;

std::expected<CompiledShadowDag, std::string> CompiledShadowDag::compile(
        IPayloadProvider const & base_payloads,
        VersionedEntityId target,
        std::span<EntityId const> affected_root_ids) {
    EntityRegistry const * reg = base_payloads.entityRegistry();
    if (reg == nullptr) {
        return std::unexpected("CompiledShadowDag: base_payloads has no EntityRegistry");
    }

    if (!target.id.isValid()) {
        return std::unexpected("CompiledShadowDag: target EntityId is invalid");
    }
    if (target.version == 0U) {
        std::uint32_t const cur_ver = reg->editVersion(target.id);
        if (cur_ver == 0U) {
            return std::unexpected("CompiledShadowDag: target container is not alive in EntityRegistry");
        }
        target.version = cur_ver;
    }

    if (affected_root_ids.empty()) {
        return std::unexpected("CompiledShadowDag: affected_root_ids must not be empty");
    }

    std::unordered_set<EntityId> root_id_set;
    root_id_set.reserve(affected_root_ids.size());
    for (EntityId const id: affected_root_ids) {
        if (!id.isValid()) {
            return std::unexpected("CompiledShadowDag: affected_root_ids contains an invalid EntityId");
        }
        if (!root_id_set.insert(id).second) {
            return std::unexpected("CompiledShadowDag: duplicate EntityId in affected_root_ids");
        }
    }

    // Iterative post-order DFS backward to collect only OpNodes reachable from affected_root_ids.
    struct VisitState {
        bool affected{false};
        bool in_progress{false};
        bool done{false};
    };
    struct DfsFrame {
        VersionedEntityId vid{};
        std::optional<OpNode> op;
        std::size_t next_edge_idx{0};
        bool any_affected{false};
    };

    std::unordered_map<VersionedEntityId, VisitState> states;
    std::vector<std::pair<VersionedEntityId, OpNode>> ordered_ops;
    std::unordered_map<EntityId, VersionedEntityId> matched_roots;

    std::vector<DfsFrame> stack;
    stack.push_back(DfsFrame{.vid = target});

    while (!stack.empty()) {
        auto & frame = stack.back();
        auto & st = states[frame.vid];

        if (!st.in_progress && !st.done) {
            st.in_progress = true;

            if (root_id_set.contains(frame.vid.id)) {
                matched_roots.emplace(frame.vid.id, frame.vid);
                st.in_progress = false;
                st.done = true;
                st.affected = true;
                stack.pop_back();
                continue;
            }

            frame.op = reg->findProducerOp(frame.vid);
            if (!frame.op.has_value()) {
                st.in_progress = false;
                st.done = true;
                st.affected = false;
                stack.pop_back();
                continue;
            }
        }

        if (st.done) {
            stack.pop_back();
            continue;
        }

        auto const & inputs = frame.op.value().inputs;
        bool pushed_child = false;
        while (frame.next_edge_idx < inputs.size()) {
            OpInputEdge const & edge = inputs[frame.next_edge_idx++];
            if (edge.kind != OpInputKind::DataContainer) {
                continue;
            }
            auto const child_it = states.find(edge.source);
            if (child_it != states.end()) {
                if (child_it->second.in_progress) {
                    return std::unexpected("CompiledShadowDag: cycle detected in provenance DAG");
                }
                if (child_it->second.affected) {
                    frame.any_affected = true;
                }
                continue;
            }
            --frame.next_edge_idx;
            stack.push_back(DfsFrame{.vid = edge.source});
            pushed_child = true;
            break;
        }

        if (pushed_child) {
            continue;
        }

        if (frame.any_affected) {
            ordered_ops.emplace_back(frame.vid, std::move(frame.op.value()));
        }
        st.in_progress = false;
        st.done = true;
        st.affected = frame.any_affected;
        stack.pop_back();
    }

    if (!states[target].affected) {
        return std::unexpected(
                "CompiledShadowDag: target container does not depend on any specified root");
    }

    auto impl = std::make_unique<Impl>();
    impl->target_vid = target;

    impl->matched_root_vids.reserve(matched_roots.size());
    for (EntityId const id: affected_root_ids) {
        if (auto const it = matched_roots.find(id); it != matched_roots.end()) {
            impl->matched_root_vids.push_back(it->second);
        }
    }

    std::unordered_map<VersionedEntityId, CouplingStencil> cumulative_stencils;
    cumulative_stencils.reserve(impl->matched_root_vids.size() + ordered_ops.size());
    for (VersionedEntityId const root_vid: impl->matched_root_vids) {
        cumulative_stencils.emplace(root_vid, PointwiseCoupling{});
    }

    impl->nodes.reserve(ordered_ops.size());
    for (auto const & [out_vid, op]: ordered_ops) {
        CouplingStencil upstream_union{PointwiseCoupling{}};
        for (OpInputEdge const & edge: op.inputs) {
            if (edge.kind != OpInputKind::DataContainer) {
                continue;
            }
            if (auto const st_it = cumulative_stencils.find(edge.source);
                st_it != cumulative_stencils.end()) {
                upstream_union = Neuralyzer::Entity::Lineage::unionCouplingStencils(
                        upstream_union, st_it->second);
            }
        }

        CouplingStencil node_stencil = extractRecordedOutputStencil(op, out_vid);
        if (op.steps.size() == 1U && op.steps.front().operation_name == "TensorDesign") {
            auto shadow_op = Neuralyzer::TensorDesign::CompiledTensorDesignShadowOp::compile(
                    op, base_payloads);
            if (!shadow_op.has_value()) {
                return std::unexpected(
                        "CompiledShadowDag: failed to compile TensorDesign OpNode: " +
                        Neuralyzer::Transforms::V2::formatPipelineError(shadow_op.error()));
            }
            impl->nodes.emplace_back(CompiledTensorDesignShadowNode{
                    .output_vid = out_vid,
                    .shadow_op = std::move(*shadow_op)});
        } else {
            // Validate unperturbed base revisions exist at compile time under strict PinnedRevision rules
            for (OpInputEdge const & edge: op.inputs) {
                if (edge.kind == OpInputKind::DataContainer && edge.source.version != 0U &&
                    !root_id_set.contains(edge.source.id) &&
                    !states.at(edge.source).affected &&
                    !base_payloads.getPayload(edge.source).has_value()) {
                    return std::unexpected(
                            "CompiledShadowDag: unperturbed input revision is stale or missing in base provider");
                }
            }
            auto compiled = compileTransformsV2Op(op, out_vid);
            if (!compiled.has_value()) {
                return std::unexpected(compiled.error());
            }
            node_stencil = Neuralyzer::Entity::Lineage::unionCouplingStencils(
                    node_stencil, compiled->pipeline.computeCouplingStencil());
            impl->nodes.emplace_back(std::move(compiled.value()));
        }

        cumulative_stencils[out_vid] =
                Neuralyzer::Entity::Lineage::composeCouplingStencils(upstream_union, node_stencil);
    }

    if (auto const target_st_it = cumulative_stencils.find(target);
        target_st_it != cumulative_stencils.end()) {
        impl->composed_stencil = target_st_it->second;
    }

    return CompiledShadowDag(std::move(impl));
}

VersionedEntityId CompiledShadowDag::targetVid() const noexcept {
    return _impl ? _impl->target_vid : VersionedEntityId{};
}

std::span<VersionedEntityId const> CompiledShadowDag::matchedRootVids() const noexcept {
    if (!_impl) {
        return {};
    }
    return _impl->matched_root_vids;
}

std::size_t CompiledShadowDag::nodeCount() const noexcept {
    return _impl ? _impl->nodes.size() : 0U;
}

CouplingStencil CompiledShadowDag::composedPathStencil() const noexcept {
    return _impl ? _impl->composed_stencil : CouplingStencil{PointwiseCoupling{}};
}

bool CompiledShadowDag::hasTemporalOrGlobalCoupling() const noexcept {
    if (!_impl) {
        return false;
    }
    if (std::holds_alternative<PointwiseCoupling>(_impl->composed_stencil)) {
        return false;
    }
    if (auto const * ws = std::get_if<WindowStencil>(&_impl->composed_stencil)) {
        return ws->past_extent > 0 || ws->future_extent > 0;
    }
    return true;
}

std::expected<void, std::string> CompiledShadowDag::evaluateOnce(
        OverlayPayloadProvider & overlay) const {
    if (!_impl) {
        return std::unexpected("CompiledShadowDag: cannot evaluate moved-from CompiledShadowDag");
    }

    for (CompiledNode const & node: _impl->nodes) {
        auto step_res = std::visit(
                [&overlay](auto const & concrete_node) -> std::expected<void, std::string> {
                    using NodeT = std::decay_t<decltype(concrete_node)>;
                    if constexpr (std::is_same_v<NodeT, CompiledTensorDesignShadowNode>) {
                        auto out = concrete_node.shadow_op.evaluate(overlay);
                        if (!out.has_value()) {
                            return std::unexpected(
                                    "CompiledShadowDag: TensorDesign shadow replay failed: " +
                                    Neuralyzer::Transforms::V2::formatPipelineError(out.error()));
                        }
                        overlay.putPayload(concrete_node.output_vid, DataTypeVariant{std::move(*out)});
                        return {};
                    } else {
                        return executeTransformsV2Node(concrete_node, overlay);
                    }
                },
                node);
        if (!step_res.has_value()) {
            return std::unexpected(step_res.error());
        }
    }

    return {};
}

}// namespace Neuralyzer::Diagnostics

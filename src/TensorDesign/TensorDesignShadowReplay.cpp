/**
 * @file TensorDesignShadowReplay.cpp
 * @brief Implementation of `CompiledTensorDesignShadowOp` detached `OpNode` compilation and replay
 */
#include "TensorDesign/TensorDesignShadowReplay.hpp"

#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TensorDesign/detail/CompiledDesignCore.hpp"
#include "TensorDesign/detail/DesignProvenance.hpp"

#include <utility>

namespace Neuralyzer::TensorDesign {

using detail::CompiledDesignCore;
using detail::PayloadResolutionMode;
using Entity::Lineage::OpNode;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;

CompiledTensorDesignShadowOp::CompiledTensorDesignShadowOp(
        std::shared_ptr<CompiledDesignCore const> core) noexcept
    : _core(std::move(core)) {}

std::expected<CompiledTensorDesignShadowOp, PipelineError>
CompiledTensorDesignShadowOp::compile(
        OpNode const & op,
        IPayloadProvider const & base_payloads) {
    if (op.steps.empty() || op.steps.front().operation_name != "TensorDesign") {
        return detail::makeDesignError(
                PipelineErrorCode::ParameterParseError,
                "OpNode does not carry a TensorDesign step recipe");
    }
    auto spec = parseDesignSpecJson(op.steps.front().params_json);
    if (!spec.has_value()) {
        return std::unexpected(std::move(spec.error()));
    }
    auto core = CompiledDesignCore::compile(*spec, base_payloads, /*groups=*/nullptr, op.inputs);
    if (!core.has_value()) {
        return std::unexpected(std::move(core.error()));
    }
    return CompiledTensorDesignShadowOp{std::move(*core)};
}

std::expected<std::shared_ptr<TensorData>, PipelineError>
CompiledTensorDesignShadowOp::evaluate(OverlayPayloadProvider const & overlay) const {
    return _core->evaluateMaterialized(overlay, PayloadResolutionMode::PinnedRevision);
}

}// namespace Neuralyzer::TensorDesign

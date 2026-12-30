/**
 * @file CompiledTensorDesignPlan.cpp
 * @brief Public `DataManager` and `OverlayPayloadProvider` entry points for `CompiledTensorDesignPlan`
 */
#include "TensorDesign/CompiledTensorDesignPlan.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "TensorDesign/detail/CompiledDesignCore.hpp"
#include "TensorDesign/detail/CompiledRowSource.hpp"
#include "TensorDesign/detail/DesignProvenance.hpp"
#include "Tensors/TensorData.hpp"

#include <utility>

namespace Neuralyzer::TensorDesign {

namespace detail {

std::shared_ptr<CompiledDesignCore const> const &
getCompiledDesignCore(CompiledTensorDesignPlan const & plan) noexcept {
    return plan._core;
}

}// namespace detail

using detail::CompiledDesignCore;
using detail::CompileSlotResolver;
using detail::PayloadResolutionMode;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::RowInputDescriptor;

CompiledTensorDesignPlan::CompiledTensorDesignPlan(
        std::shared_ptr<CompiledDesignCore const> core) noexcept
    : _core(std::move(core)) {}

std::expected<CompiledTensorDesignPlan, PipelineError>
CompiledTensorDesignPlan::compile(DataManager const & dm, DesignSpec const & spec) {
    auto core = CompiledDesignCore::compile(spec, dm, dm.getEntityGroupManager(), {});
    if (!core.has_value()) {
        return std::unexpected(std::move(core.error()));
    }
    return CompiledTensorDesignPlan{std::move(*core)};
}

std::expected<RowInputDescriptor, PipelineError>
CompiledTensorDesignPlan::describeRowSource(
        DataManager const & dm,
        RowSourceSpec const & row_source) {
    EntityRegistry const * const registry = dm.entityRegistry();
    if (registry == nullptr) {
        return detail::makeDesignError(
                PipelineErrorCode::MissingInputSource, "EntityRegistry unavailable on DataManager");
    }
    std::vector<Entity::Lineage::OpInputEdge> scratch_edges;
    CompileSlotResolver resolver{
            .payloads = dm,
            .registry = *registry,
            .slot_edges = {},
            .mode = PayloadResolutionMode::LiveLatest,
            .out_edges = scratch_edges};
    auto bundle = detail::compileRowSource(row_source, dm.getEntityGroupManager(), resolver);
    if (!bundle.has_value()) {
        return std::unexpected(std::move(bundle.error()));
    }
    return bundle->source.inputDescriptor();
}

DesignSpec const & CompiledTensorDesignPlan::spec() const noexcept {
    return _core->design_spec;
}

RowInputDescriptor CompiledTensorDesignPlan::rowInputDescriptor() const noexcept {
    return _core->row_source.inputDescriptor();
}

std::vector<std::string> CompiledTensorDesignPlan::expandedColumnNames() const {
    return _core->expandedColumnNames();
}

std::expected<TensorData, PipelineError>
CompiledTensorDesignPlan::buildLazy(DataManager & dm) const {
    return CompiledDesignCore::assembleLazy(_core, dm, &dm);
}

std::expected<TensorData, PipelineError>
CompiledTensorDesignPlan::buildLazyReadOnly(DataManager const & dm) const {
    return CompiledDesignCore::assembleLazy(_core, dm, nullptr);
}

std::expected<TensorData, PipelineError>
CompiledTensorDesignPlan::rebuildLazy(
        DataManager & dm,
        TensorData const & previous_tensor) const {
    return CompiledDesignCore::assembleLazy(_core, dm, &dm, &previous_tensor);
}

std::expected<TensorData, PipelineError>
CompiledTensorDesignPlan::materialize(DataManager const & dm) const {
    auto res = _core->evaluateMaterialized(dm, PayloadResolutionMode::LiveLatest);
    if (!res.has_value()) {
        return std::unexpected(std::move(res.error()));
    }
    return std::move(**res);
}

std::expected<TensorData, PipelineError>
CompiledTensorDesignPlan::materialize(OverlayPayloadProvider const & overlay) const {
    auto res = _core->evaluateMaterialized(overlay, PayloadResolutionMode::PinnedRevision);
    if (!res.has_value()) {
        return std::unexpected(std::move(res.error()));
    }
    return std::move(**res);
}

}// namespace Neuralyzer::TensorDesign

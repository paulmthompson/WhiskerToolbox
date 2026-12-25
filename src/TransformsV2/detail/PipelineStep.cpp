#include "PipelineStep.hpp"

#include "extension/ParameterBinding.hpp"

namespace Neuralyzer::Transforms::V2 {

std::expected<void, PipelineError> PipelineStep::applyBindings(
        PipelineValueStore const & store) const {
    if (param_bindings.empty()) {
        return {};
    }

    auto bound = applyBindingsErased(
            params.type(),
            params,
            param_bindings,
            store);
    if (!bound.has_value()) {
        PipelineError err = std::move(bound.error());
        if (err.operation_name.empty()) {
            err.operation_name = transform_name;
        }
        return std::unexpected(std::move(err));
    }

    params = std::move(bound->value);
    return {};
}

bool PipelineStep::hasBindings() const noexcept {
    return !param_bindings.empty();
}

}// namespace Neuralyzer::Transforms::V2

#include "PipelineStep.hpp"

#include "core/TransformTypes.hpp"
#include "extension/ParameterBinding.hpp"

namespace Neuralyzer::Transforms::V2 {

PipelineStep::PipelineStep(std::string name)
    : transform_name(std::move(name)),
      params(NoParams{}) {}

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

std::unordered_map<std::type_index, PipelineStepFactoryFn> & getPipelineStepFactoryRegistry() {
    static auto registry = []() {
        std::unordered_map<std::type_index, PipelineStepFactoryFn> map;
        map.emplace(
                std::type_index(typeid(NoParams)),
                [](std::string const & name,
                   std::any const & params_any) -> std::expected<PipelineStep, PipelineError> {
                    auto const * params = std::any_cast<NoParams>(&params_any);
                    if (params == nullptr) {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::ParameterParseError,
                                .operation_name = name,
                                .message = "Parameter std::any type mismatch while constructing PipelineStep for '" +
                                           name + "'"});
                    }
                    return PipelineStep(name, *params);
                });
        return map;
    }();
    return registry;
}

}// namespace Neuralyzer::Transforms::V2

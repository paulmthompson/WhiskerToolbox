#include "ParameterBinding.hpp"

namespace Neuralyzer::Transforms::V2 {

std::unordered_map<std::type_index, BindingApplicatorFn> &
getBindingApplicatorRegistry() {
    static std::unordered_map<std::type_index, BindingApplicatorFn> registry;
    return registry;
}

std::expected<ErasedValue, PipelineError> applyBindingsErased(
        std::type_index params_type,
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) {
    if (bindings.empty()) {
        return base_params;
    }

    auto & registry = getBindingApplicatorRegistry();
    auto it = registry.find(params_type);

    if (it == registry.end()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterBindingError,
                .message = "No binding applicator registered for parameter type: " +
                           std::string(params_type.name())});
    }

    return it->second(base_params, bindings, store);
}

std::any tryApplyBindingsErased(
        std::type_index params_type,
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) {
    auto res = applyBindingsErased(params_type, base_params, bindings, store);
    if (res.has_value()) {
        return std::move(res->value);
    }
    return base_params;
}

bool hasBindingApplicator(std::type_index params_type) {
    auto & registry = getBindingApplicatorRegistry();
    return registry.find(params_type) != registry.end();
}

}// namespace Neuralyzer::Transforms::V2

#include "ParameterIO.hpp"

#include "core/ElementRegistry.hpp"

namespace Neuralyzer::Transforms::V2::Examples {

std::any loadParametersForTransform(
        std::string const & transform_name,
        std::string const & json_str) {
    auto & registry = ElementRegistry::instance();
    return registry.deserializeParameters(transform_name, json_str);
}

rfl::Result<std::any> loadParametersForTransformWithResult(
        std::string const & transform_name,
        std::string const & json_str) {
    auto & registry = ElementRegistry::instance();
    auto res = registry.deserializeParametersWithError(transform_name, json_str);
    if (!res.has_value()) {
        return rfl::error(res.error);
    }
    return rfl::Result<std::any>(std::move(res.value));
}

}// namespace Neuralyzer::Transforms::V2::Examples
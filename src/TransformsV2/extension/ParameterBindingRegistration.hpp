/**
 * @file ParameterBindingRegistration.hpp
 * @brief Templated parameter binding utilities and applicator registration
 *
 * Include this header only in translation units that register binding
 * applicators (`RegisterBindingApplicator<Params>`, `registerBindingApplicatorFor<Params>`)
 * or invoke typed `applyBindings<Params>` / `tryApplyBindings<Params>`.
 * Runtime pipeline code should include ParameterBinding.hpp instead to avoid
 * pulling in reflect-cpp JSON and nlohmann/json templates.
 */
#ifndef NEURALYZER_V2_PARAMETER_BINDING_REGISTRATION_HPP
#define NEURALYZER_V2_PARAMETER_BINDING_REGISTRATION_HPP

#include "ParameterBinding.hpp"

#include <nlohmann/json.hpp>
#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <any>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <typeindex>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Binding Application (Templated - for compile-time known types)
// ============================================================================

/**
 * @brief Apply value store bindings to parameters using reflect-cpp
 *
 * Bindings map parameter field names to value store keys.
 * Uses JSON as the interchange format for type-safe conversion.
 *
 * @tparam Params Parameter type (must be reflect-cpp serializable)
 * @param base_params The base parameters to modify
 * @param bindings Map from param field names to store keys
 * @param store The value store containing bound values
 * @return Parameters with bound values applied
 * @throws std::runtime_error if a binding key is not found in store or JSON manipulation fails
 */
template<typename Params>
Params applyBindings(
        Params const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) {
    if (bindings.empty()) {
        return base_params;
    }

    // Serialize to JSON
    std::string json_str = rfl::json::write(base_params);
    nlohmann::json json_obj = nlohmann::json::parse(json_str);

    // Apply bindings
    for (auto const & [field_name, store_key]: bindings) {
        auto value_json = store.getJson(store_key);
        if (!value_json) {
            throw std::runtime_error(
                    "Binding failed: store key '" + store_key +
                    "' not found for field '" + field_name + "'");
        }

        // Parse the value JSON and insert into the object
        // This handles type conversion automatically
        nlohmann::json value = nlohmann::json::parse(*value_json);
        json_obj[field_name] = value;
    }

    // Deserialize back to Params
    std::string modified_json = json_obj.dump();
    auto result = rfl::json::read<Params, rfl::DefaultIfMissing>(modified_json);

    if (!result) {
        throw std::runtime_error(
                "Failed to deserialize parameters after binding: " +
                std::string(result.error().what()));
    }

    return result.value();
}

/**
 * @brief Try to apply bindings, returning nullopt on failure
 *
 * Non-throwing version of applyBindings for cases where binding failure
 * should be handled gracefully.
 *
 * @tparam Params Parameter type
 * @param base_params The base parameters to modify
 * @param bindings Map from param field names to store keys
 * @param store The value store containing bound values
 * @return Parameters with bound values applied, or nullopt on failure
 */
template<typename Params>
std::optional<Params> tryApplyBindings(
        Params const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) noexcept {
    try {
        return applyBindings(base_params, bindings, store);
    } catch (...) {
        return std::nullopt;
    }
}

/**
 * @brief Register a binding applicator for a parameter type
 *
 * This is called automatically during transform registration via
 * RegisterBindingApplicator helper class.
 *
 * @tparam Params Parameter type to register
 */
template<typename Params>
void registerBindingApplicatorFor() {
    auto & registry = getBindingApplicatorRegistry();
    auto type_idx = std::type_index(typeid(Params));

    if (registry.find(type_idx) == registry.end()) {
        registry[type_idx] = [](
                                     std::any const & base_params,
                                     std::map<std::string, std::string> const & bindings,
                                     PipelineValueStore const & store) -> std::any {
            auto const & typed_params = std::any_cast<Params const &>(base_params);
            return std::any{applyBindings(typed_params, bindings, store)};
        };
    }
}

/**
 * @brief RAII helper for registering binding applicators at static initialization
 *
 * Usage in transform registration:
 * ```cpp
 * namespace {
 *     inline auto const reg_binding = RegisterBindingApplicator<MyParams>();
 * }
 * ```
 */
template<typename Params>
class RegisterBindingApplicator {
public:
    RegisterBindingApplicator() {
        registerBindingApplicatorFor<Params>();
    }
};

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_PARAMETER_BINDING_REGISTRATION_HPP

/**
 * @file ParameterBindingRegistration.hpp
 * @brief Templated parameter binding utilities and applicator registration
 *
 * Isolates `reflect-cpp` and `nlohmann::json` field-patching templates into a registration-only
 * header so runtime pipeline consumers that only call `applyBindingsErased()` avoid heavy JSON
 * template instantiations. Supports both finite JSON-interchange values and non-finite floating
 * point statistics (`NaN`, `+-Inf`) produced by empty or missing-sample pre-reductions.
 *
 * @note Include only in translation units that register binding applicators or invoke compile-time
 *       typed `applyBindings<Params>`; runtime dispatch lives in `ParameterBinding.hpp`.
 */
#ifndef NEURALYZER_V2_PARAMETER_BINDING_REGISTRATION_HPP
#define NEURALYZER_V2_PARAMETER_BINDING_REGISTRATION_HPP

#include "ParameterBinding.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "TransformsV2/core/ParamsValidation.hpp"

#include <nlohmann/json.hpp>
#include <rfl.hpp>
#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <any>
#include <cmath>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

namespace detail {

template<typename Params>
[[nodiscard]] bool patchNonFiniteFloatField(
        Params & target,
        std::string const & field_name,
        float non_finite_val) noexcept {
    bool patched = false;
    rfl::to_view(target).apply([&](auto & field) {
        if (field.name() != field_name) {
            return;
        }
        using PtrT = std::remove_cvref_t<decltype(field.value())>;
        using FieldT = std::remove_cv_t<std::remove_pointer_t<PtrT>>;
        if constexpr (std::is_same_v<FieldT, float>) {
            *field.value() = non_finite_val;
            patched = true;
        } else if constexpr (std::is_same_v<FieldT, double>) {
            *field.value() = static_cast<double>(non_finite_val);
            patched = true;
        } else if constexpr (std::is_same_v<FieldT, std::optional<float>>) {
            *field.value() = non_finite_val;
            patched = true;
        } else if constexpr (std::is_same_v<FieldT, std::optional<double>>) {
            *field.value() = static_cast<double>(non_finite_val);
            patched = true;
        }
    });
    return patched;
}

}// namespace detail

// ============================================================================
// Binding Application (Templated - for compile-time known types)
// ============================================================================

/**
 * @brief Apply value store bindings to parameters using reflect-cpp without throwing.
 *
 * @tparam Params Parameter type (must be reflect-cpp serializable)
 * @param base_params The base parameters to modify
 * @param bindings Map from param field names to store keys
 * @param store The value store containing bound values
 * @return Parameters with bound values applied, or `PipelineError` if a store key is missing or incompatible
 */
template<typename Params>
[[nodiscard]] std::expected<Params, PipelineError> applyBindings(
        Params const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) {
    if (bindings.empty()) {
        return base_params;
    }

    Params sanitized_base = base_params;
    std::vector<std::pair<std::string, float>> non_finite_patches;
    if constexpr (!std::is_empty_v<Params>) {
        rfl::to_view(sanitized_base).apply([&](auto & field) {
            using PtrT = std::remove_cvref_t<decltype(field.value())>;
            using FieldT = std::remove_cv_t<std::remove_pointer_t<PtrT>>;
            std::string const fname{field.name()};
            if constexpr (std::is_same_v<FieldT, float>) {
                if (!std::isfinite(*field.value())) {
                    if (!bindings.contains(fname)) {
                        non_finite_patches.emplace_back(fname, *field.value());
                    }
                    *field.value() = 0.0f;
                }
            } else if constexpr (std::is_same_v<FieldT, double>) {
                if (!std::isfinite(*field.value())) {
                    if (!bindings.contains(fname)) {
                        non_finite_patches.emplace_back(fname, static_cast<float>(*field.value()));
                    }
                    *field.value() = 0.0;
                }
            } else if constexpr (std::is_same_v<FieldT, std::optional<float>>) {
                if (field.value()->has_value() && !std::isfinite(**field.value())) {
                    if (!bindings.contains(fname)) {
                        non_finite_patches.emplace_back(fname, **field.value());
                    }
                    *field.value() = 0.0f;
                }
            } else if constexpr (std::is_same_v<FieldT, std::optional<double>>) {
                if (field.value()->has_value() && !std::isfinite(**field.value())) {
                    if (!bindings.contains(fname)) {
                        non_finite_patches.emplace_back(fname, static_cast<float>(**field.value()));
                    }
                    *field.value() = 0.0;
                }
            }
        });
    }

    std::string const json_str = rfl::json::write(sanitized_base, YYJSON_WRITE_INF_AND_NAN_AS_NULL);
    nlohmann::json json_obj = nlohmann::json::parse(json_str, nullptr, /*allow_exceptions=*/false);
    if (json_obj.is_discarded() || !json_obj.is_object()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterBindingError,
                .message = "Failed to serialize base parameters as JSON object for binding"});
    }

    for (auto const & [field_name, store_key]: bindings) {
        auto raw_val = store.get(store_key);
        if (!raw_val.has_value()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .message = "Binding failed: store key '" + store_key +
                               "' not found for field '" + field_name + "'"});
        }

        if (auto const * f_ptr = std::get_if<float>(&*raw_val);
            f_ptr != nullptr && !std::isfinite(*f_ptr)) {
            json_obj[field_name] = 0.0;
            non_finite_patches.emplace_back(field_name, *f_ptr);
            continue;
        }

        auto value_json = store.getJson(store_key);
        if (!value_json.has_value()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .message = "Binding failed: store key '" + store_key +
                               "' could not be formatted for field '" + field_name + "'"});
        }

        nlohmann::json value = nlohmann::json::parse(*value_json, nullptr, /*allow_exceptions=*/false);
        if (value.is_discarded()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .message = "Binding failed: invalid JSON fragment for store key '" + store_key + "'"});
        }
        json_obj[field_name] = std::move(value);
    }

    std::string const modified_json = json_obj.dump();
    auto result = rfl::json::read<Params, rfl::DefaultIfMissing>(modified_json);
    if (!result) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterBindingError,
                .message = "Failed to deserialize parameters after binding: " +
                           std::string(result.error().what())});
    }

    Params bound = std::move(result.value());
    for (auto const & [field_name, non_finite_val]: non_finite_patches) {
        if (!detail::patchNonFiniteFloatField(bound, field_name, non_finite_val)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .message = "Cannot bind non-finite float value into field '" + field_name + "'"});
        }
    }

    if (auto err = parameter_schema::detail::validateFields(bound)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterBindingError,
                .message = "Invalid bound parameters: " + *err});
    }
    if (auto err = detail::checkStructParamsValidation(bound)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterBindingError,
                .message = "Invalid bound parameters: " + *err});
    }
    detail::normalizeParamsInPlace(bound);

    return bound;
}

/**
 * @brief Try to apply bindings, returning `std::nullopt` on failure.
 */
template<typename Params>
[[nodiscard]] std::optional<Params> tryApplyBindings(
        Params const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) {
    auto res = applyBindings(base_params, bindings, store);
    if (!res.has_value()) {
        return std::nullopt;
    }
    return std::move(*res);
}

/**
 * @brief Register a binding applicator for a parameter type.
 */
template<typename Params>
void registerBindingApplicatorFor() {
    auto & registry = getBindingApplicatorRegistry();
    auto type_idx = std::type_index(typeid(Params));

    if (registry.find(type_idx) == registry.end()) {
        registry[type_idx] = [](
                                     std::any const & base_params,
                                     std::map<std::string, std::string> const & bindings,
                                     PipelineValueStore const & store)
                -> std::expected<ErasedValue, PipelineError> {
            auto const * typed_params = std::any_cast<Params>(&base_params);
            if (typed_params == nullptr) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterBindingError,
                        .message = "Base parameter std::any type mismatch for " +
                                   std::string(typeid(Params).name())});
            }
            auto bound = applyBindings(*typed_params, bindings, store);
            if (!bound.has_value()) {
                return std::unexpected(std::move(bound.error()));
            }
            return std::any{std::move(*bound)};
        };
    }
}

/**
 * @brief RAII helper for registering binding applicators at static initialization.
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

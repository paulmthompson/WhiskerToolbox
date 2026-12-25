/**
 * @file ParameterBinding.hpp
 * @brief Runtime registry and type-erased application of `PipelineValueStore` bindings to transform parameters
 *
 * Connects named scalar values in a `PipelineValueStore` to `reflect-cpp` parameter struct fields
 * at runtime without requiring pipeline orchestrators to know concrete parameter types. Expected
 * failures (missing store keys, unregistered parameter types, or schema/type mismatches) return
 * `std::expected<..., PipelineError>` rather than throwing exceptions.
 *
 * @note Owns runtime binding dispatch by `std::type_index`; compile-time `reflect-cpp` applicator
 *       templates live in `ParameterBindingRegistration.hpp`.
 */
#ifndef NEURALYZER_V2_PARAMETER_BINDING_HPP
#define NEURALYZER_V2_PARAMETER_BINDING_HPP

#include "PipelineValueStore/PipelineValueStore.hpp"
#include "core/PipelineError.hpp"

#include <any>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <typeindex>
#include <unordered_map>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Binding Applicator Registry (for type-erased runtime binding)
// ============================================================================

/**
 * @brief Type-erased binding applicator function signature.
 *
 * Takes type-erased parameters (`std::any`), applies bindings, and returns modified params
 * or a `PipelineError`.
 */
using BindingApplicatorFn = std::function<std::expected<ErasedValue, PipelineError>(
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store)>;

/**
 * @brief Registry for binding applicators by parameter type.
 */
std::unordered_map<std::type_index, BindingApplicatorFn> & getBindingApplicatorRegistry();

// ============================================================================
// Type-Erased Binding Application
// ============================================================================

/**
 * @brief Apply bindings to type-erased parameters.
 *
 * @param params_type Type index of the parameter type
 * @param base_params Type-erased base parameters (`std::any`)
 * @param bindings Map from param field names to store keys
 * @param store The value store containing bound values
 * @return `ErasedValue` containing type-erased parameters with bound values applied, or `PipelineError` on failure
 */
[[nodiscard]] std::expected<ErasedValue, PipelineError> applyBindingsErased(
        std::type_index params_type,
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store);

/**
 * @brief Try to apply bindings to type-erased parameters, falling back to `base_params` on failure.
 */
[[nodiscard]] std::any tryApplyBindingsErased(
        std::type_index params_type,
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store);

/**
 * @brief Check if a binding applicator is registered for a parameter type.
 */
[[nodiscard]] bool hasBindingApplicator(std::type_index params_type);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_PARAMETER_BINDING_HPP

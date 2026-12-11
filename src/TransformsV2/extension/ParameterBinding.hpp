#ifndef NEURALYZER_V2_PARAMETER_BINDING_HPP
#define NEURALYZER_V2_PARAMETER_BINDING_HPP

/**
 * @file ParameterBinding.hpp
 * @brief Utilities for applying value store bindings to transform parameters
 *
 * This file provides the binding mechanism that connects PipelineValueStore values
 * to transform parameter fields. It uses reflect-cpp's JSON serialization to achieve
 * type-safe binding without requiring compile-time knowledge of all parameter types.
 *
 * ## Binding Mechanism
 *
 * 1. Serialize parameters to JSON
 * 2. For each binding (field_name -> store_key), replace the JSON value
 * 3. Deserialize back to the parameter type
 *
 * This approach leverages reflect-cpp's existing serialization infrastructure and
 * handles type conversions automatically via JSON.
 *
 * ## Example
 *
 * ```cpp
 * struct ZScoreParams {
 *     float mean = 0.0f;
 *     float std_dev = 1.0f;
 *     bool clamp_outliers = false;
 * };
 *
 * PipelineValueStore store;
 * store.set("computed_mean", 0.5f);
 * store.set("computed_std", 0.1f);
 *
 * ZScoreParams base_params{};
 * std::map<std::string, std::string> bindings = {
 *     {"mean", "computed_mean"},     // field_name -> store_key
 *     {"std_dev", "computed_std"}
 * };
 *
 * auto bound_params = applyBindings(base_params, bindings, store);
 * // bound_params.mean == 0.5f
 * // bound_params.std_dev == 0.1f
 * ```
 *
 * ## Type-Erased Binding
 *
 * For runtime pipeline execution where parameter types aren't known at compile time,
 * use the registry-based `applyBindingsErased()` function. Transform registration
 * automatically registers a binding applicator for each parameter type.
 *
 * @see PipelineValueStore.hpp for the value storage
 * @see PipelineStep.hpp for integration with pipeline execution
 */

#include "PipelineValueStore/PipelineValueStore.hpp"// For PipelineValueStore

#include <any>          // std::any
#include <functional>   // std::function
#include <map>          // std::map
#include <optional>     // std::optional
#include <stdexcept>    // std::runtime_error
#include <string>       // std::string
#include <typeindex>    // std::type_index
#include <unordered_map>// std::unordered_map

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Binding Applicator Registry (for type-erased runtime binding)
// ============================================================================

/**
 * @brief Type-erased binding applicator function signature
 *
 * Takes type-erased parameters (std::any), applies bindings, returns modified params.
 */
using BindingApplicatorFn = std::function<std::any(
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store)>;

/**
 * @brief Registry for binding applicators by parameter type
 *
 * Each parameter type registers an applicator function during transform registration.
 * This enables type-erased binding application in pipeline runtime.
 *
 * For typed `applyBindings<Params>`, `tryApplyBindings<Params>`, and
 * `RegisterBindingApplicator<Params>`, include ParameterBindingRegistration.hpp.
 */
std::unordered_map<std::type_index, BindingApplicatorFn> & getBindingApplicatorRegistry();

// ============================================================================
// Type-Erased Binding Application
// ============================================================================

/**
 * @brief Apply bindings to type-erased parameters
 *
 * Uses the binding applicator registry to apply bindings at runtime
 * when the parameter type is only known via type_index.
 *
 * @param params_type Type index of the parameter type
 * @param base_params Type-erased base parameters (std::any)
 * @param bindings Map from param field names to store keys
 * @param store The value store containing bound values
 * @return Type-erased parameters with bound values applied
 * @throws std::runtime_error if no applicator is registered for the type
 */
std::any applyBindingsErased(
        std::type_index params_type,
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store);

/**
 * @brief Try to apply bindings to type-erased parameters
 *
 * Non-throwing version that returns the original parameters if binding fails.
 *
 * @param params_type Type index of the parameter type
 * @param base_params Type-erased base parameters
 * @param bindings Map from param field names to store keys
 * @param store The value store containing bound values
 * @return Parameters with bound values applied, or original params on failure
 */
std::any tryApplyBindingsErased(
        std::type_index params_type,
        std::any const & base_params,
        std::map<std::string, std::string> const & bindings,
        PipelineValueStore const & store) noexcept;

/**
 * @brief Check if a binding applicator is registered for a parameter type
 *
 * @param params_type Type index to check
 * @return true if an applicator is registered
 */
bool hasBindingApplicator(std::type_index params_type);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_PARAMETER_BINDING_HPP

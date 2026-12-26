/**
 * @file ParamsValidation.hpp
 * @brief Lightweight post-parse and pre-batch parameter struct validation hooks for `TransformsV2`.
 *
 * Allows transform and range-reduction `Params` structs to enforce multi-field invariants or
 * pre-clamp batch parameters via plain C++ `validate()` member functions without pulling heavy
 * `<rfl/...>` headers into public algorithm option structs:
 * - `std::optional<std::string> validate() const` (or `bool validate() const`): rejects invalid
 *   parameter combinations at JSON deserialization, `PipelineValueStore` binding, and executor
 *   creation boundaries before any inner element loop executes.
 * - `void validate()`: normalizes or clamps parameters in-place once when constructing a typed
 *   batch executor (`TypedParamExecutor`, `TypedTimeGroupedParamExecutor`, `TypedContainerExecutor`).
 *
 * @note Depends only on the C++ standard library; per-field strong-type schema extraction remains
 *       owned by `ParameterSchema`.
 */
#ifndef NEURALYZER_V2_PARAMS_VALIDATION_HPP
#define NEURALYZER_V2_PARAMS_VALIDATION_HPP

#include <concepts>
#include <optional>
#include <string>

namespace Neuralyzer::Transforms::V2::detail {

/**
 * @brief Evaluate an optional non-mutating struct-level `validate() const` hook on @p params.
 *
 * @return Descriptive error string when @p params is invalid, or `std::nullopt` when valid.
 */
template<typename Params>
[[nodiscard]] std::optional<std::string> checkStructParamsValidation(Params const & params) {
    if constexpr (requires(Params const & p) {
                      { p.validate() } -> std::convertible_to<std::optional<std::string>>;
                  }) {
        return params.validate();
    } else if constexpr (requires(Params const & p) {
                             { p.validate() } -> std::same_as<bool>;
                         }) {
        if (!params.validate()) {
            return std::string("Parameter struct validation failed");
        }
        return std::nullopt;
    } else {
        return std::nullopt;
    }
}

/**
 * @brief Invoke an optional in-place `void validate()` normalizer on @p params once before execution.
 */
template<typename Params>
void normalizeParamsInPlace(Params & params) {
    if constexpr (requires(Params & p) {
                      { p.validate() } -> std::same_as<void>;
                  }) {
        params.validate();
    }
}

}// namespace Neuralyzer::Transforms::V2::detail

#endif// NEURALYZER_V2_PARAMS_VALIDATION_HPP

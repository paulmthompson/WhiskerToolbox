/**
 * @file ParamDeserializationResult.hpp
 * @brief Lightweight result type carrying a deserialized parameter std::any or a diagnostic error string.
 */

#ifndef NEURALYZER_V2_PARAM_DESERIALIZATION_RESULT_HPP
#define NEURALYZER_V2_PARAM_DESERIALIZATION_RESULT_HPP

#include <any>
#include <string>

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Result of deserializing and validating JSON parameters for a transform or range reduction.
 *
 * Keeps registry headers free of reflect-cpp JSON includes while preserving
 * field-level rfl::Error and parameter_schema::detail::validateFields() diagnostics.
 */
struct ParamDeserializationResult {
    std::any value;   ///< Typed parameter struct on success; empty on failure.
    std::string error;///< Non-empty diagnostic message on failure; empty on success.

    [[nodiscard]] bool has_value() const noexcept { return value.has_value() && error.empty(); }
    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
};

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_PARAM_DESERIALIZATION_RESULT_HPP

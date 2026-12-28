/**
 * @file VariableSubstitution.hpp
 * @brief Template `${variable}` substitution and integral float normalization for JSON command payloads.
 *
 * Provides string-level `${variable}` expansion (preserving JSON number/boolean/null typing when a
 * placeholder spans an entire quoted token) alongside string-level and DOM-level (`nlohmann::json`)
 * normalization of exact integral floating-point values produced by `rfl::Generic` serialization
 * round-trips.
 *
 * @note Owns syntactic variable expansion and JSON numeric token normalization only; command
 *       deserialization, schema validation, and execution reside in `CommandRegistry` and
 *       `SequenceExecution`.
 */

#ifndef VARIABLE_SUBSTITUTION_HPP
#define VARIABLE_SUBSTITUTION_HPP

#include <nlohmann/json_fwd.hpp>

#include <map>
#include <string>

namespace commands {

/**
 * @brief Replace all `${variable_name}` patterns in a string with values from @p variables.
 *
 * Unresolved variables are left as-is. When a substitution appears inside a JSON string
 * literal and the replacement value is a JSON number, boolean, or null, surrounding
 * quotes are stripped so the substituted value preserves JSON typing.
 *
 * @param input The string potentially containing `${variable}` references.
 * @param variables Map of variable names to their replacement values.
 * @return The string with all resolved variables substituted.
 */
std::string substituteVariables(
        std::string const & input,
        std::map<std::string, std::string> const & variables);

/**
 * @brief Normalize whole-number floating-point values in a JSON string to integers.
 *
 * Converts values like `10.0` to `10` while leaving `10.5` and strings untouched.
 * This repairs `rfl::Generic` round-trips where integers serialize as doubles
 * (`rfl::json::write(Generic) -> rfl::json::read<Generic>`), producing values like
 * `10.0` that would otherwise fail strict `int64_t` deserialization.
 *
 * @param json JSON string to normalize.
 * @return A copy of @p json with whole-number floats rewritten as integers.
 */
std::string normalizeJsonNumbers(std::string const & json);

/**
 * @brief Recursively convert exact integral JSON doubles in `[-2^63, 2^63)` to `int64_t` in place.
 *
 * Traverses objects and arrays iteratively without recursion depth risk, leaving non-finite
 * numbers, fractional floats, strings, booleans, and values outside `int64_t` range untouched.
 * Uses the exact IEEE-754 power-of-two upper bound `2^63` (`9223372036854775808.0`) with strict `<`
 * so `static_cast<double>(INT64_MAX)` rounding never triggers signed float-to-integer overflow UB.
 *
 * @param root Root JSON value (object, array, or scalar) to normalize in place.
 * @post Every finite integral `number_float` node in `[-2^63, 2^63)` is replaced by `int64_t`.
 */
void normalizeJsonNumbers(nlohmann::json & root);

}// namespace commands

#endif// VARIABLE_SUBSTITUTION_HPP

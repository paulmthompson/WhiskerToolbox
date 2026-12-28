/**
 * @file VariableSubstitution.cpp
 * @brief Implementation of ${variable} substitution for command sequences
 */

#include "VariableSubstitution.hpp"

#include "CoreUtilities/json_helpers.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace commands {

namespace {

/// @brief Check if a string is a JSON boolean or null literal.
bool isJsonLiteral(std::string const & s) {
    return s == "true" || s == "false" || s == "null";
}

}// namespace

std::string substituteVariables(
        std::string const & input,
        std::map<std::string, std::string> const & variables) {

    std::string result = input;
    std::string::size_type pos = 0;

    while ((pos = result.find("${", pos)) != std::string::npos) {
        auto const end_pos = result.find('}', pos + 2);
        if (end_pos == std::string::npos) {
            // Malformed variable reference — skip past "${"
            pos += 2;
            continue;
        }

        auto const var_name = result.substr(pos + 2, end_pos - pos - 2);
        auto const it = variables.find(var_name);

        if (it != variables.end()) {
            auto const & value = it->second;

            // Check if ${var} is the entire content of a JSON string value: "..."
            // If preceding char is '"' and following char is '"', and the replacement
            // is a JSON number/boolean/null, strip the quotes to preserve JSON typing.
            bool const has_leading_quote = (pos > 0 && result[pos - 1] == '"');
            bool const has_trailing_quote = (end_pos + 1 < result.size() && result[end_pos + 1] == '"');

            if (has_leading_quote && has_trailing_quote &&
                (isStrictRfc8259Number(value) || isJsonLiteral(value))) {
                // Replace the entire "..." including the surrounding quotes
                result.replace(pos - 1, end_pos - pos + 3, value);
                pos = pos - 1 + value.length();
            } else {
                result.replace(pos, end_pos - pos + 1, value);
                pos += value.length();
            }
        } else {
            // Variable not found — leave as-is and skip past it
            pos = end_pos + 1;
        }
    }

    return result;
}

std::string normalizeJsonNumbers(std::string const & json) {
    std::string result;
    result.reserve(json.size());

    size_t i = 0;
    while (i < json.size()) {
        // Skip strings verbatim (including escape sequences)
        if (json[i] == '"') {
            result += '"';
            ++i;
            while (i < json.size() && json[i] != '"') {
                if (json[i] == '\\' && i + 1 < json.size()) {
                    result += json[i];
                    result += json[i + 1];
                    i += 2;
                } else {
                    result += json[i];
                    ++i;
                }
            }
            if (i < json.size()) {
                result += '"';
                ++i;
            }
            continue;
        }

        // Detect numeric tokens outside of strings
        if (json[i] == '-' || (json[i] >= '0' && json[i] <= '9')) {
            auto const start = i;
            if (json[i] == '-') {
                ++i;
            }
            while (i < json.size() && json[i] >= '0' && json[i] <= '9') {
                ++i;
            }

            auto const decimal_start = i;
            bool has_decimal = false;
            if (i < json.size() && json[i] == '.') {
                has_decimal = true;
                ++i;
                while (i < json.size() && json[i] >= '0' && json[i] <= '9') {
                    ++i;
                }
            }

            bool has_exponent = false;
            if (i < json.size() && (json[i] == 'e' || json[i] == 'E')) {
                has_exponent = true;
                ++i;
                if (i < json.size() && (json[i] == '+' || json[i] == '-')) {
                    ++i;
                }
                while (i < json.size() && json[i] >= '0' && json[i] <= '9') {
                    ++i;
                }
            }

            // Normalize: if decimal part is all zeros and no exponent, emit integer
            if (has_decimal && !has_exponent) {
                bool all_zeros = true;
                for (size_t j = decimal_start + 1; j < i; ++j) {
                    if (json[j] != '0') {
                        all_zeros = false;
                        break;
                    }
                }
                if (all_zeros && decimal_start > start) {
                    result.append(json, start, decimal_start - start);
                    continue;
                }
            }

            result.append(json, start, i - start);
            continue;
        }

        result += json[i];
        ++i;
    }

    return result;
}

void normalizeJsonNumbers(nlohmann::json & root) {
    // -2^63 and +2^63 are exact powers of two in IEEE-754 double.
    // Using strict `< kMaxInt64ExclusiveAsDouble` avoids the UB caused by
    // `static_cast<double>(INT64_MAX)` rounding up to +2^63.
    constexpr double kMinInt64AsDouble = -9223372036854775808.0;
    constexpr double kMaxInt64ExclusiveAsDouble = 9223372036854775808.0;

    std::vector<nlohmann::json *> stack;
    stack.push_back(&root);

    while (!stack.empty()) {
        nlohmann::json * current = stack.back();
        stack.pop_back();

        if (current->is_object()) {
            for (auto & [k, v]: current->items()) {
                (void) k;
                stack.push_back(&v);
            }
        } else if (current->is_array()) {
            for (auto & elem: *current) {
                stack.push_back(&elem);
            }
        } else if (current->is_number_float()) {
            double const d = current->get<double>();
            if (std::isfinite(d) && std::trunc(d) == d &&
                d >= kMinInt64AsDouble && d < kMaxInt64ExclusiveAsDouble) {
                *current = static_cast<std::int64_t>(d);
            }
        }
    }
}

}// namespace commands

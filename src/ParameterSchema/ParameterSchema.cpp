/**
 * @file ParameterSchema.cpp
 * @brief Implementation of helper functions for ParameterSchema type-string parsing.
 *
 * Provides snakeCaseToDisplay, parseUnderlyingType, isOptionalType, hasValidator,
 * and extractConstraints used by extractParameterSchema<T>().
 */
#include "ParameterSchema.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

// ============================================================================
// snakeCaseToDisplay — "scale_factor" → "Scale Factor"
// ============================================================================

std::string snakeCaseToDisplay(std::string const & snake) {
    if (snake.empty()) {
        return {};
    }

    std::string result;
    result.reserve(snake.size() + 4);// slight over-allocation for spaces

    bool next_upper = true;
    for (char const ch: snake) {
        if (ch == '_') {
            result += ' ';
            next_upper = true;
        } else if (next_upper) {
            result += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            next_upper = false;
        } else {
            result += ch;
        }
    }

    return result;
}

// ============================================================================
// Type String Parsing Helpers
// ============================================================================

namespace {

/// Remove leading/trailing whitespace from a string_view
std::string_view trim(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return sv;
}

/// Check if string_view contains a substring (case-sensitive)
bool contains(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
}

/// Attempt to extract a numeric value from a constraint template parameter
/// Handles formats like:
///   "rfl::ExclusiveMinimum<0>" or "rfl::Minimum<1.5>"
///   Also handles scientific notation from Clang: "0.000000e+00f" etc.
std::optional<double> extractNumericFromConstraint(std::string_view constraint_str) {
    // Look for the template argument between < and >
    auto open = constraint_str.find('<');
    if (open == std::string_view::npos) {
        return std::nullopt;
    }

    // Find matching closing >
    auto close = constraint_str.rfind('>');
    if (close == std::string_view::npos || close <= open) {
        return std::nullopt;
    }

    auto arg_str = trim(constraint_str.substr(open + 1, close - open - 1));
    if (arg_str.empty()) {
        return std::nullopt;
    }

    // Remove any trailing type suffix (f, F, l, L, etc.)
    std::string cleaned(arg_str);
    while (!cleaned.empty() && (cleaned.back() == 'f' || cleaned.back() == 'F' ||
                                cleaned.back() == 'l' || cleaned.back() == 'L')) {
        cleaned.pop_back();
    }

    // Remove parentheses if present (Clang sometimes wraps in parens)
    if (cleaned.size() >= 2 && cleaned.front() == '(' && cleaned.back() == ')') {
        cleaned = cleaned.substr(1, cleaned.size() - 2);
    }

    // Remove trailing type suffix again (after removing parens)
    while (!cleaned.empty() && (cleaned.back() == 'f' || cleaned.back() == 'F' ||
                                cleaned.back() == 'l' || cleaned.back() == 'L')) {
        cleaned.pop_back();
    }

    if (cleaned.empty()) {
        return std::nullopt;
    }

    // Try to parse as double — use stod but guard against exceptions without
    // an empty catch by checking for a non-empty string first.
    if (!cleaned.empty()) {
        try {
            size_t pos = 0;
            double val = std::stod(cleaned, &pos);
            if (pos > 0) {
                return val;
            }
        } catch (std::invalid_argument const &) {
            return std::nullopt;
        } catch (std::out_of_range const &) {
            return std::nullopt;
        }
    }

    return std::nullopt;
}

/// Find a constraint substring and extract its numeric value
/// Looks for pattern like "ExclusiveMinimum<...>" within the type string
std::optional<double> findConstraintValue(
        std::string_view type_str,
        std::string_view constraint_name) {
    auto pos = type_str.find(constraint_name);
    if (pos == std::string_view::npos) {
        return std::nullopt;
    }

    // Extract from the constraint name to the closing >
    auto remaining = type_str.substr(pos);
    auto open = remaining.find('<');
    if (open == std::string_view::npos) {
        return std::nullopt;
    }

    // Count angle brackets to find matching close
    int depth = 0;
    size_t close_pos = open;
    for (size_t i = open; i < remaining.size(); ++i) {
        if (remaining[i] == '<') {
            ++depth;
        }
        if (remaining[i] == '>') {
            --depth;
            if (depth == 0) {
                close_pos = i;
                break;
            }
        }
    }

    auto constraint_substr = remaining.substr(0, close_pos + 1);
    return extractNumericFromConstraint(std::string(constraint_substr));
}

/// Determine the base type name by looking at the innermost type
/// Strips optional<>, Validator<>, etc. and returns the core type
std::string determineBaseType(std::string_view type_str) {
    // Check for common base types (search from innermost outward)
    // Order matters: check "double" before checking for "float" in case
    // the string contains "double"

    if (contains(type_str, "bool")) {
        return "bool";
    }
    if (contains(type_str, "double")) {
        return "double";
    }
    if (contains(type_str, "float")) {
        return "float";
    }
    if (contains(type_str, "int") || contains(type_str, "size_t") ||
        contains(type_str, "long") || contains(type_str, "short")) {
        return "int";
    }
    if (contains(type_str, "string")) {
        return "std::string";
    }

    // Unknown type — return the raw string
    return std::string(type_str);
}

}// anonymous namespace

// ============================================================================
// parseUnderlyingType
// ============================================================================

std::string parseUnderlyingType(std::string const & type_str) {
    // Detect std::vector<T> before stripping to the element type.
    // This must run before determineBaseType() which would lose the container.
    if (contains(type_str, "vector")) {
        auto const element = determineBaseType(type_str);
        return "vector<" + element + ">";
    }
    return determineBaseType(type_str);
}

// ============================================================================
// isOptionalType
// ============================================================================

bool isOptionalType(std::string const & type_str) {
    return contains(type_str, "optional");
}

// ============================================================================
// isVectorType
// ============================================================================

bool isVectorType(std::string const & type_str) {
    return contains(type_str, "vector");
}

// ============================================================================
// hasValidator
// ============================================================================

bool hasValidator(std::string const & type_str) {
    return contains(type_str, "Validator");
}

// ============================================================================
// extractConstraints
// ============================================================================

ConstraintInfo extractConstraints(std::string const & type_str) {
    ConstraintInfo info;

    // Check for ExclusiveMinimum first (before Minimum, since Minimum is a substring)
    if (contains(type_str, "ExclusiveMinimum")) {
        info.is_exclusive_min = true;
        info.min_value = findConstraintValue(type_str, "ExclusiveMinimum");
    } else if (contains(type_str, "Minimum")) {
        info.is_exclusive_min = false;
        info.min_value = findConstraintValue(type_str, "Minimum");
    }

    // Check for ExclusiveMaximum first (before Maximum)
    if (contains(type_str, "ExclusiveMaximum")) {
        info.is_exclusive_max = true;
        info.max_value = findConstraintValue(type_str, "ExclusiveMaximum");
    } else if (contains(type_str, "Maximum")) {
        info.is_exclusive_max = false;
        info.max_value = findConstraintValue(type_str, "Maximum");
    }

    return info;
}

// ============================================================================
// VariantAlternative special member functions
// ============================================================================

VariantAlternative::VariantAlternative()
    : schema(std::make_unique<ParameterSchema>()) {}

VariantAlternative::~VariantAlternative() = default;

VariantAlternative::VariantAlternative(VariantAlternative const & other)
    : tag(other.tag),
      schema(other.schema ? std::make_unique<ParameterSchema>(*other.schema) : std::make_unique<ParameterSchema>()) {}

VariantAlternative & VariantAlternative::operator=(VariantAlternative const & other) {
    if (this != &other) {
        tag = other.tag;
        schema = other.schema ? std::make_unique<ParameterSchema>(*other.schema) : std::make_unique<ParameterSchema>();
    }
    return *this;
}

VariantAlternative::VariantAlternative(VariantAlternative && other) noexcept = default;
VariantAlternative & VariantAlternative::operator=(VariantAlternative && other) noexcept = default;

// ============================================================================
// NestedSchemaPtr special member functions
// ============================================================================

NestedSchemaPtr::~NestedSchemaPtr() = default;

NestedSchemaPtr::NestedSchemaPtr(std::unique_ptr<ParameterSchema> p) noexcept
    : ptr(std::move(p)) {}

NestedSchemaPtr::NestedSchemaPtr(NestedSchemaPtr const & other)
    : ptr(other.ptr ? std::make_unique<ParameterSchema>(*other.ptr) : nullptr) {}

NestedSchemaPtr & NestedSchemaPtr::operator=(NestedSchemaPtr const & other) {
    if (this != &other) {
        ptr = other.ptr ? std::make_unique<ParameterSchema>(*other.ptr) : nullptr;
    }
    return *this;
}

NestedSchemaPtr::NestedSchemaPtr(NestedSchemaPtr && other) noexcept = default;
NestedSchemaPtr & NestedSchemaPtr::operator=(NestedSchemaPtr && other) noexcept = default;

namespace parameter_schema::detail {

ParameterFieldDescriptor & requireField(
        ParameterSchema & schema,
        std::string const & name) {
    auto * const f = schema.field(name);
    assert(f != nullptr && "Schema annotator referenced unknown field name");
    if (f == nullptr) {
        std::cerr << "Fatal: ParameterSchema annotator referenced unknown field '"
                  << name << "' on " << schema.params_type_name << std::endl;
        std::abort();
    }
    return *f;
}

}// namespace parameter_schema::detail

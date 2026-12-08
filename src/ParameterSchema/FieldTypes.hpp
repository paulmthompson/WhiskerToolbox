/**
 * @file FieldTypes.hpp
 * @brief Reusable self-describing strong field types for ParameterSchema and reflect-cpp.
 *
 * Each type in this header:
 * - Defines `using ReflectionType = ...` and `reflection() const` so reflect-cpp
 *   serializes and deserializes it as a plain JSON primitive with ZERO `<rfl/...>`
 *   includes in option headers.
 * - Defines `static void describeField(ParameterFieldDescriptor &)` so
 *   `extractParameterSchema<T>()` automatically populates widget type, allowed values,
 *   display labels, and numeric bounds at compile time without per-struct boilerplate.
 * - Defines `isValid()` and `validationError()` for non-throwing validation via
 *   `parameter_schema::detail::validateFields()`.
 */
#ifndef NEURALYZER_V2_PARAMETER_SCHEMA_FIELD_TYPES_HPP
#define NEURALYZER_V2_PARAMETER_SCHEMA_FIELD_TYPES_HPP

#include "ParameterSchema/ParameterSchema.hpp"

#include <cmath>
#include <compare>
#include <string>
#include <string_view>
#include <utility>

namespace parameter_schema {

/**
 * @brief CSV/tabular column delimiter with human-readable UI labels.
 *
 * Serializes as a plain JSON string (e.g., `","`, `"\t"`, `";"`, `"|"`, `" "`).
 */
struct ColumnDelimiter {
    using ReflectionType = std::string;

    std::string value = ",";

    ColumnDelimiter() = default;
    ColumnDelimiter(std::string v)
        : value(std::move(v)) {}
    ColumnDelimiter(char const * v)
        : value(v != nullptr ? v : "") {}

    [[nodiscard]] ReflectionType const & reflection() const noexcept { return value; }

    [[nodiscard]] bool isValid() const noexcept {
        return value == "," || value == "\t" || value == ";" || value == "|" || value == " ";
    }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) +
               " must be one of ',', '\\t', ';', '|', or ' ' (got '" + value + "')";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "std::string";
        desc.allowed_values = {",", "\t", ";", "|", " "};
        desc.allowed_value_labels = {
                "Comma (,)", "Tab (\\t)", "Semicolon (;)", "Pipe (|)", "Space"};
    }

    [[nodiscard]] bool operator==(ColumnDelimiter const &) const = default;
};

/**
 * @brief Text/CSV line ending delimiter with human-readable UI labels.
 *
 * Serializes as a plain JSON string (`"\n"`, `"\r\n"`, or `"\r"`).
 */
struct LineDelimiter {
    using ReflectionType = std::string;

    std::string value = "\n";

    LineDelimiter() = default;
    LineDelimiter(std::string v)
        : value(std::move(v)) {}
    LineDelimiter(char const * v)
        : value(v != nullptr ? v : "") {}

    [[nodiscard]] ReflectionType const & reflection() const noexcept { return value; }

    [[nodiscard]] bool isValid() const noexcept {
        return value == "\n" || value == "\r\n" || value == "\r";
    }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) + " must be '\\n', '\\r\\n', or '\\r'";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "std::string";
        desc.allowed_values = {"\n", "\r\n", "\r"};
        desc.allowed_value_labels = {"LF (\\n)", "CRLF (\\r\\n)", "CR (\\r)"};
    }

    [[nodiscard]] bool operator==(LineDelimiter const &) const = default;
};

/**
 * @brief Non-negative integer (>= 0), e.g., 0-based column index or skip count.
 *
 * Serializes as a plain JSON integer. Default-constructs safely to 0 without throwing.
 */
struct NonNegativeInt {
    using ReflectionType = int;

    int value = 0;

    NonNegativeInt() = default;
    constexpr NonNegativeInt(int v) noexcept
        : value(v) {}

    [[nodiscard]] constexpr ReflectionType reflection() const noexcept { return value; }
    [[nodiscard]] constexpr bool isValid() const noexcept { return value >= 0; }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) + " must be >= 0 (got " + std::to_string(value) + ")";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "int";
        desc.min_value = 0.0;
    }

    constexpr auto operator<=>(NonNegativeInt const &) const = default;
};

/**
 * @brief Strictly positive integer (>= 1), e.g., image width/height or channel count.
 *
 * Serializes as a plain JSON integer. Default-constructs safely to 1 without throwing.
 */
struct PositiveInt {
    using ReflectionType = int;

    int value = 1;

    PositiveInt() = default;
    constexpr PositiveInt(int v) noexcept
        : value(v) {}

    [[nodiscard]] constexpr ReflectionType reflection() const noexcept { return value; }
    [[nodiscard]] constexpr bool isValid() const noexcept { return value >= 1; }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) + " must be >= 1 (got " + std::to_string(value) + ")";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "int";
        desc.min_value = 1.0;
    }

    constexpr auto operator<=>(PositiveInt const &) const = default;
};

/**
 * @brief Integer constrained to the closed interval [Min, Max].
 *
 * Serializes as a plain JSON integer. Default-constructs safely to Min without throwing.
 */
template<int Min, int Max>
struct BoundedInt {
    static_assert(Min <= Max, "BoundedInt requires Min <= Max");

    using ReflectionType = int;

    static constexpr int min_bound = Min;
    static constexpr int max_bound = Max;

    int value = Min;

    BoundedInt() = default;
    constexpr BoundedInt(int v) noexcept
        : value(v) {}

    [[nodiscard]] constexpr ReflectionType reflection() const noexcept { return value; }
    [[nodiscard]] constexpr bool isValid() const noexcept { return value >= Min && value <= Max; }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) + " must be in [" + std::to_string(Min) + ", " +
               std::to_string(Max) + "] (got " + std::to_string(value) + ")";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "int";
        desc.min_value = static_cast<double>(Min);
        desc.max_value = static_cast<double>(Max);
    }

    constexpr auto operator<=>(BoundedInt const &) const = default;
};

/**
 * @brief Finite non-negative double (>= 0.0), e.g., sampling rate in Hz.
 *
 * Serializes as a plain JSON number.
 */
struct NonNegativeDouble {
    using ReflectionType = double;

    double value = 0.0;

    NonNegativeDouble() = default;
    constexpr NonNegativeDouble(double v) noexcept
        : value(v) {}

    [[nodiscard]] constexpr ReflectionType reflection() const noexcept { return value; }
    [[nodiscard]] bool isValid() const noexcept { return std::isfinite(value) && value >= 0.0; }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) + " must be finite and >= 0.0 (got " +
               std::to_string(value) + ")";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "double";
        desc.min_value = 0.0;
    }

    [[nodiscard]] constexpr bool operator==(NonNegativeDouble const &) const = default;
};

/**
 * @brief Finite non-negative float (>= 0.0f), e.g., likelihood threshold.
 *
 * Serializes as a plain JSON number.
 */
struct NonNegativeFloat {
    using ReflectionType = float;

    float value = 0.0f;

    NonNegativeFloat() = default;
    constexpr NonNegativeFloat(float v) noexcept
        : value(v) {}

    [[nodiscard]] constexpr ReflectionType reflection() const noexcept { return value; }
    [[nodiscard]] bool isValid() const noexcept { return std::isfinite(value) && value >= 0.0f; }

    [[nodiscard]] std::string validationError(std::string_view field_name) const {
        return std::string(field_name) + " must be finite and >= 0.0 (got " +
               std::to_string(value) + ")";
    }

    static void describeField(ParameterFieldDescriptor & desc) {
        desc.type_name = "float";
        desc.min_value = 0.0;
    }

    [[nodiscard]] constexpr bool operator==(NonNegativeFloat const &) const = default;
};

}// namespace parameter_schema

#endif// NEURALYZER_V2_PARAMETER_SCHEMA_FIELD_TYPES_HPP

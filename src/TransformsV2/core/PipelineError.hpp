/**
 * @file PipelineError.hpp
 * @brief Lightweight value error contract for expected pipeline, registry, binding, and gather failures
 *
 * Represents recoverable domain, schema, lookup, type-mismatch, shape, and cooperative-cancellation
 * errors across `TransformsV2` orchestration via `std::expected<T, PipelineError>`. Returning typed
 * value errors on expected failure paths keeps pure element and container transform kernels free of
 * wrapper ceremony while ensuring genuine C++ programming bugs (`std::out_of_range`,
 * `std::bad_variant_access`, `std::logic_error`) are never conflated with user or configuration errors.
 *
 * @note Owns orchestration-level error reporting for `TransformsV2`; does not leak into Tier-0/1
 *       data containers or per-element inner batch loops.
 */
#ifndef NEURALYZER_V2_PIPELINE_ERROR_HPP
#define NEURALYZER_V2_PIPELINE_ERROR_HPP

#include <any>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Categorized failure codes for expected `TransformsV2` orchestration errors.
 */
enum class PipelineErrorCode : std::uint8_t {
    EmptyPipeline = 0,
    UnknownTransform = 1,
    UnknownRangeReduction = 2,
    ParameterParseError = 3,
    ParameterBindingError = 4,
    InputTypeMismatch = 5,
    OutputTypeMismatch = 6,
    MissingInputSource = 7,
    NullContainerOutput = 8,
    ShapeMismatch = 9,
    UnsupportedOperation = 10,
    Cancelled = 11
};

/**
 * @brief Structured diagnostic payload returned on expected `TransformsV2` orchestration failures.
 */
struct PipelineError {
    PipelineErrorCode code = PipelineErrorCode::InputTypeMismatch;
    std::optional<std::size_t> step_index{};
    std::string operation_name{};
    std::string message{};
};

/**
 * @brief Type-erased `std::any` box safe for use as the value type of `std::expected<T, PipelineError>`.
 *
 * Direct `std::expected<std::any, E>` triggers recursive constraint satisfaction in libstdc++
 * `<expected>` (`__cons_from_expected`) against `std::any`'s unconstrained forwarding constructor
 * under Clang C++23. Constraining construction strictly to `std::any` breaks the recursion with
 * zero runtime overhead while avoiding greedy `std::any` implicit-conversion traps.
 */
struct ErasedValue {
    std::any value{};

    ErasedValue() = default;

    template<typename T>
        requires std::same_as<std::remove_cvref_t<T>, std::any>
    explicit(false) ErasedValue(T && v) noexcept
        : value(std::forward<T>(v)) {}
};

/**
 * @brief Return a concise stable label for a `PipelineErrorCode`.
 */
[[nodiscard]] constexpr std::string_view pipelineErrorCodeToString(PipelineErrorCode code) noexcept {
    switch (code) {
        case PipelineErrorCode::EmptyPipeline:
            return "EmptyPipeline";
        case PipelineErrorCode::UnknownTransform:
            return "UnknownTransform";
        case PipelineErrorCode::UnknownRangeReduction:
            return "UnknownRangeReduction";
        case PipelineErrorCode::ParameterParseError:
            return "ParameterParseError";
        case PipelineErrorCode::ParameterBindingError:
            return "ParameterBindingError";
        case PipelineErrorCode::InputTypeMismatch:
            return "InputTypeMismatch";
        case PipelineErrorCode::OutputTypeMismatch:
            return "OutputTypeMismatch";
        case PipelineErrorCode::MissingInputSource:
            return "MissingInputSource";
        case PipelineErrorCode::NullContainerOutput:
            return "NullContainerOutput";
        case PipelineErrorCode::ShapeMismatch:
            return "ShapeMismatch";
        case PipelineErrorCode::UnsupportedOperation:
            return "UnsupportedOperation";
        case PipelineErrorCode::Cancelled:
            return "Cancelled";
    }
    return "UnknownError";
}

/**
 * @brief Format a `PipelineError` into a human-readable diagnostic string.
 */
[[nodiscard]] inline std::string formatPipelineError(PipelineError const & error) {
    std::string out;
    if (error.step_index.has_value()) {
        out += "Step " + std::to_string(*error.step_index);
        if (!error.operation_name.empty()) {
            out += " ('" + error.operation_name + "')";
        }
        out += ": ";
    } else if (!error.operation_name.empty()) {
        out += "'" + error.operation_name + "': ";
    }
    if (!error.message.empty()) {
        out += error.message;
    } else {
        out += std::string{pipelineErrorCodeToString(error.code)};
    }
    return out;
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_PIPELINE_ERROR_HPP

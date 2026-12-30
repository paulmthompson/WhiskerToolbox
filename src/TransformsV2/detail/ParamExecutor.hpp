/**
 * @file ParamExecutor.hpp
 * @brief Type-erased and compile-time typed parameter executors for element and time-grouped transforms
 *
 * Captures concrete parameter values and pre-resolved transform callables once when a pipeline
 * step is compiled so per-element and span-batched execution (`TypedParamExecutor::executeBatch`)
 * runs without per-element `std::any_cast` checks or `ElementRegistry` string-hash lookups.
 *
 * @note Owns step-level parameter binding and batch execution dispatch; transform registration
 *       tables and pipeline container assembly live in `ElementRegistry` and `TransformPipeline`.
 */
#ifndef PARAM_EXECUTOR_HPP
#define PARAM_EXECUTOR_HPP

#include "core/ComputeContext.hpp"
#include "core/PipelineError.hpp"
#include "core/TransformTypes.hpp"
#include "extension/ElementTransform.hpp"

#include <any>
#include <cassert>
#include <cstddef>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Type Triple for Parameter Executor Lookup
// ============================================================================

/**
 * @brief Key for looking up typed executors by full type signature
 */
struct TypeTriple {
    std::type_index input_type;
    std::type_index output_type;
    std::type_index params_type;

    bool operator==(TypeTriple const & other) const {
        return input_type == other.input_type &&
               output_type == other.output_type &&
               params_type == other.params_type;
    }
};

/**
 * @brief Hash function for TypeTriple
 */
struct TypeTripleHash {
    std::size_t operator()(TypeTriple const & key) const {
        std::size_t h1 = std::hash<std::type_index>{}(key.input_type);
        std::size_t h2 = std::hash<std::type_index>{}(key.output_type);
        std::size_t h3 = std::hash<std::type_index>{}(key.params_type);
        return h1 ^ (h2 << 1) ^ (h3 << 2);
    }
};

// Helper to check if type T is in Variant
template<typename T, typename Variant>
struct is_in_variant;

template<typename T, typename... Ts>
struct is_in_variant<T, std::variant<Ts...>> : std::disjunction<std::is_same<T, Ts>...> {};

template<typename T, typename Variant>
inline constexpr bool is_in_variant_v = is_in_variant<T, Variant>::value;

/// True when `T` is directly in `ElementVariant` or is a non-empty `std::tuple` of `ElementVariant` types.
template<typename T>
struct is_valid_element_input : std::bool_constant<is_in_variant_v<T, ElementVariant>> {};

template<typename... Ts>
struct is_valid_element_input<std::tuple<Ts...>>
    : std::bool_constant<(sizeof...(Ts) > 0U) && (is_in_variant_v<Ts, ElementVariant> && ...)> {};

template<typename T>
inline constexpr bool is_valid_element_input_v = is_valid_element_input<T>::value;

// ============================================================================
// Typed Parameter Executor (stores bound callable, parameters, and types)
// ============================================================================

/**
 * @brief Interface for parameter executors with captured state
 *
 * Each executor knows its input/output types and has parameters (and, for standard
 * registry transforms, its bound callable) captured at construction time.
 */
class IParamExecutor {
public:
    virtual ~IParamExecutor() = default;

    [[nodiscard]] virtual std::expected<ElementVariant, PipelineError> execute(
            std::string const & name,
            ElementVariant const & input) const = 0;

    // Supports arbitrary input types (e.g. tuples) for the head of a multi-input pipeline
    [[nodiscard]] virtual std::expected<ElementVariant, PipelineError> executeAny(
            std::string const & name,
            std::any const & input) const = 0;

    /**
     * @brief Execute this step across a homogeneous contiguous batch stored in `BatchVariant`.
     *
     * `TypedParamExecutor` overrides this to run `executeBatch(std::span<In const>, std::span<Out>)`
     * with zero per-element `ElementVariant` boxing and zero registry lookups. Custom
     * `IParamExecutor` implementations fall back to element-by-element `execute()`.
     */
    [[nodiscard]] virtual std::expected<void, PipelineError> executeBatchErased(
            std::string const & name,
            BatchVariant const & input_batch,
            BatchVariant & output_batch,
            ComputeContext const & ctx = {}) const;
};

inline std::expected<void, PipelineError> IParamExecutor::executeBatchErased(
        std::string const & name,
        BatchVariant const & input_batch,
        BatchVariant & output_batch,
        ComputeContext const & /*ctx*/) const {
    return std::visit(
            [&](auto const & in_vec) -> std::expected<void, PipelineError> {
                if (in_vec.empty()) {
                    output_batch = BatchVariant{};
                    return {};
                }
                auto first = this->execute(name, ElementVariant{in_vec[0]});
                if (!first.has_value()) {
                    return std::unexpected(std::move(first.error()));
                }
                return std::visit(
                        [&](auto && first_out) -> std::expected<void, PipelineError> {
                            using OutElem = std::decay_t<decltype(first_out)>;
                            auto * out_vec = std::get_if<std::vector<OutElem>>(&output_batch);
                            if (out_vec == nullptr) {
                                out_vec = &output_batch.emplace<std::vector<OutElem>>();
                            }
                            out_vec->clear();
                            out_vec->reserve(in_vec.size());
                            out_vec->push_back(std::forward<decltype(first_out)>(first_out));
                            for (std::size_t i = 1U; i < in_vec.size(); ++i) {
                                auto res = this->execute(name, ElementVariant{in_vec[i]});
                                if (!res.has_value()) {
                                    return std::unexpected(std::move(res.error()));
                                }
                                auto * typed_res = std::get_if<OutElem>(&*res);
                                if (typed_res == nullptr) {
                                    return std::unexpected(PipelineError{
                                            .code = PipelineErrorCode::OutputTypeMismatch,
                                            .operation_name = name,
                                            .message = "Inconsistent element output type in batch execution"});
                                }
                                out_vec->push_back(std::move(*typed_res));
                            }
                            return {};
                        },
                        std::move(*first));
            },
            input_batch);
}

/**
 * @brief Interface for time-grouped parameter executors with captured state
 */
class ITimeGroupedParamExecutor {
public:
    virtual ~ITimeGroupedParamExecutor() = default;
    [[nodiscard]] virtual std::expected<BatchVariant, PipelineError> execute(
            std::string const & name,
            BatchVariant const & input_span) const = 0;
};

/**
 * @brief Concrete executor with cached bound callable, full type information, and captured parameters
 *
 * When constructed with a bound `TypedTransform` handle, `execute()`, `executeAny()`,
 * `executeBatch()`, and `executeBatchErased()` invoke the cached callable directly with
 * zero `ElementRegistry` hash-table lookups.
 */
template<typename In, typename Out, typename Params>
class TypedParamExecutor final : public IParamExecutor {
    static_assert(is_valid_element_input_v<In>,
                  "Element transform input type must belong to ElementVariant (or a tuple of ElementVariant types)");
    static_assert(is_in_variant_v<Out, ElementVariant>,
                  "Element transform output type must belong to ElementVariant");
    static_assert(is_in_variant_v<std::vector<Out>, BatchVariant>,
                  "Element transform output vector must belong to BatchVariant");

public:
    TypedParamExecutor(TypedTransform<In, Out, Params> bound_fn, Params params);

    TypedParamExecutor(
            std::shared_ptr<TypedTransform<In, Out, Params> const> bound_fn,
            Params params);

    explicit TypedParamExecutor(Params params);

    /**
     * @brief Execute the cached typed callable across contiguous input/output spans.
     *
     * @pre inputs.size() == outputs.size()
     * @pre hasBoundCallable() == true
     */
    void executeBatch(
            std::span<In const> inputs,
            std::span<Out> outputs,
            ComputeContext const & ctx = {}) const;

    [[nodiscard]] bool hasBoundCallable() const noexcept { return bound_fn_ != nullptr; }

    [[nodiscard]] std::expected<ElementVariant, PipelineError> execute(
            std::string const & name,
            ElementVariant const & input_any) const override;

    [[nodiscard]] std::expected<ElementVariant, PipelineError> executeAny(
            std::string const & name,
            std::any const & input_any) const override;

    [[nodiscard]] std::expected<void, PipelineError> executeBatchErased(
            std::string const & name,
            BatchVariant const & input_batch,
            BatchVariant & output_batch,
            ComputeContext const & ctx = {}) const override;

private:
    std::shared_ptr<TypedTransform<In, Out, Params> const> bound_fn_;
    Params params_;
};

/**
 * @brief Concrete time-grouped executor with cached bound callable and captured parameters
 */
template<typename In, typename Out, typename Params>
class TypedTimeGroupedParamExecutor final : public ITimeGroupedParamExecutor {
    static_assert(is_in_variant_v<In, ElementVariant>,
                  "Time-grouped transform input type must belong to ElementVariant");
    static_assert(is_in_variant_v<Out, ElementVariant>,
                  "Time-grouped transform output type must belong to ElementVariant");
    static_assert(is_in_variant_v<std::vector<In>, BatchVariant> &&
                          is_in_variant_v<std::vector<Out>, BatchVariant>,
                  "Time-grouped transform input and output vectors must belong to BatchVariant");

public:
    TypedTimeGroupedParamExecutor(
            std::shared_ptr<TypedTimeGroupedTransform<In, Out, Params> const> bound_fn,
            Params params);

    explicit TypedTimeGroupedParamExecutor(Params params);

    [[nodiscard]] std::expected<BatchVariant, PipelineError> execute(
            std::string const & name,
            BatchVariant const & input_span_any) const override;

private:
    std::shared_ptr<TypedTimeGroupedTransform<In, Out, Params> const> bound_fn_;
    Params params_;
};

}// namespace Neuralyzer::Transforms::V2

#endif// PARAM_EXECUTOR_HPP

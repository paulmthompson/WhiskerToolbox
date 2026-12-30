/**
 * @file ContainerExecutor.hpp
 * @brief Type-erased and compile-time typed executors for whole-container transforms
 *
 * Bridges concrete `InContainer -> std::shared_ptr<OutContainer>` transform functions onto
 * `DataTypeVariant` orchestration via `std::expected<DataTypeVariant, PipelineError>`, validating
 * input variant types, cooperative cancellation, and non-null container outputs without throwing.
 *
 * @note Owns single-step container transform dispatch; multi-step provenance composition lives in
 *       `TransformPipeline` and `DataManagerIntegration`.
 */
#ifndef CONTAINER_EXECUTOR_HPP
#define CONTAINER_EXECUTOR_HPP

#include "core/ComputeContext.hpp"
#include "core/PipelineError.hpp"

#include "DataManager/DataManagerTypes.hpp"// DataTypeVariant

#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <variant>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Container Executor Interface
// ============================================================================

/**
 * @brief Interface for type-erased container execution
 *
 * Allows executing container transforms without knowing the concrete
 * input/output/parameter types at the call site.
 */
class IContainerExecutor {
public:
    virtual ~IContainerExecutor() = default;

    /**
     * @brief Execute the container transform on type-erased input.
     *
     * @param name Transform name (for registry lookup and diagnostics)
     * @param input_variant Input data as DataTypeVariant
     * @param ctx Compute context for progress/cancellation
     * @return Output data as DataTypeVariant, or `PipelineError` on type mismatch, cancellation, or null output
     */
    [[nodiscard]] virtual std::expected<DataTypeVariant, PipelineError> execute(
            std::string const & name,
            DataTypeVariant const & input_variant,
            ComputeContext const & ctx) const = 0;
};

// ============================================================================
// Container Transform Infrastructure
// ============================================================================

/**
 * @brief Type-erased wrapper for container transforms
 *
 * Internal to the registry — transforms themselves remain pure functions.
 */
template<typename InContainer, typename OutContainer, typename Params>
class TypedContainerTransform {
public:
    using FuncType = std::function<std::shared_ptr<OutContainer>(
            InContainer const &,
            Params const &,
            ComputeContext const &)>;

    explicit TypedContainerTransform(FuncType func)
        : func_(std::move(func)) {}

    std::shared_ptr<OutContainer> execute(
            InContainer const & input,
            Params const & params,
            ComputeContext const & ctx) const {
        return func_(input, params, ctx);
    }

private:
    FuncType func_;
};

/**
 * @brief Executor for container transforms with captured parameters
 *
 * Note: Implementation is defined after ElementRegistry class declaration.
 */
template<typename InContainer, typename OutContainer, typename Params>
class TypedContainerExecutor : public IContainerExecutor {
    template<typename T, typename Variant>
    struct is_variant_member : std::false_type {};

    template<typename T, typename... Ts>
    struct is_variant_member<T, std::variant<Ts...>> : std::disjunction<std::is_same<T, Ts>...> {};

    static_assert(is_variant_member<std::shared_ptr<InContainer>, DataTypeVariant>::value,
                  "Container transform input type must belong to DataTypeVariant");
    static_assert(is_variant_member<std::shared_ptr<OutContainer>, DataTypeVariant>::value,
                  "Container transform output type must belong to DataTypeVariant");

public:
    explicit TypedContainerExecutor(Params params);

    /**
     * @brief Execute with concrete types (for direct typed calls)
     */
    std::shared_ptr<OutContainer> executeTyped(
            std::string const & name,
            InContainer const & input,
            ComputeContext const & ctx) const;

    /**
     * @brief Type-erased execution via IContainerExecutor interface
     */
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            std::string const & name,
            DataTypeVariant const & input_variant,
            ComputeContext const & ctx) const override;

private:
    Params params_;
};

}// namespace Neuralyzer::Transforms::V2

#endif// CONTAINER_EXECUTOR_HPP

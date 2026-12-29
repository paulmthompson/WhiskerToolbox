/**
 * @file PipelineStep.hpp
 * @brief Single transform step descriptor carrying type-erased parameters and `PipelineValueStore` bindings
 *
 * Holds a registered transform name, its type-erased `std::any` parameter payload, and optional
 * `param_bindings` mapping parameter field names to `PipelineValueStore` keys. Compiled step
 * executors (`IParamExecutor`, `ITimeGroupedParamExecutor`, `IContainerExecutor`) are constructed
 * by `TransformPipeline` and `ElementRegistry` at execution time.
 *
 * @note Owns step configuration and runtime binding application; does not execute transforms directly.
 */
#ifndef PIPELINE_STEP_HPP
#define PIPELINE_STEP_HPP

#include "PipelineValueStore/PipelineValueStore.hpp"
#include "core/ElementRegistry.hpp"
#include "core/PipelineError.hpp"

#include <any>
#include <expected>
#include <functional>
#include <map>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Pipeline Step Definition
// ============================================================================

/**
 * @brief Represents a single step in a transform pipeline.
 */
struct PipelineStep {
    std::string transform_name;
    mutable std::any params;// Type-erased parameters (mutable for runtime binding application)

    /// Bindings from value store keys to parameter fields (key: param field name, value: store key).
    std::map<std::string, std::string> param_bindings;

    template<typename Params>
    PipelineStep(std::string name, Params p)
        : transform_name(std::move(name)),
          params(std::move(p)) {}

    explicit PipelineStep(std::string name)
        : PipelineStep(std::move(name), NoParams{}) {}

    /**
     * @brief Apply value store bindings to `params`.
     *
     * @param store The value store containing bound values
     * @return Empty expected on success, or `PipelineError` if binding fails
     */
    [[nodiscard]] std::expected<void, PipelineError> applyBindings(
            PipelineValueStore const & store) const;

    /**
     * @brief Check if this step has any parameter bindings.
     */
    [[nodiscard]] bool hasBindings() const noexcept;
};

/// Factory signature constructing a typed `PipelineStep` from `(transform_name, std::any)`.
using PipelineStepFactoryFn = std::function<std::expected<PipelineStep, PipelineError>(
        std::string const &,
        std::any const &)>;

/**
 * @brief Access the process-wide `std::type_index -> PipelineStepFactoryFn` table.
 */
std::unordered_map<std::type_index, PipelineStepFactoryFn> & getPipelineStepFactoryRegistry();

/**
 * @brief Idempotently register a `PipelineStep` factory for parameter type `Params`.
 *
 * Invoked automatically when transforms register with `ElementRegistry`; may also be called
 * standalone for N-ary or multi-output parameter types not enrolled as single-output transforms.
 */
template<typename Params>
inline void registerPipelineStepFactoryFor() {
    auto & registry = getPipelineStepFactoryRegistry();
    auto const type_idx = std::type_index(typeid(Params));
    if (!registry.contains(type_idx)) {
        registry.emplace(
                type_idx,
                [](std::string const & name,
                   std::any const & params_any) -> std::expected<PipelineStep, PipelineError> {
                    auto const * params = std::any_cast<Params>(&params_any);
                    if (params == nullptr) {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::ParameterParseError,
                                .operation_name = name,
                                .message = "Parameter std::any type mismatch while constructing PipelineStep for '" +
                                           name + "'"});
                    }
                    return PipelineStep(name, *params);
                });
    }
}

/**
 * @brief RAII helper registering a `PipelineStep` factory for `Params` during static initialization.
 */
template<typename Params>
struct RegisterPipelineStepFactory {
    RegisterPipelineStepFactory() {
        registerPipelineStepFactoryFor<Params>();
    }
};

}// namespace Neuralyzer::Transforms::V2

#endif// PIPELINE_STEP_HPP

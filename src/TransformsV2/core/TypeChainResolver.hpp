/**
 * @file TypeChainResolver.hpp
 * @brief Static data-free type-chain and terminal float-compatibility resolution for `TransformPipeline`
 *
 * Walks an ordered sequence of element or container transform step names against `ElementRegistry`
 * metadata to resolve intermediate container/element types and raggedness transitions without
 * requiring live container instances. Also checks whether an assembled `TransformPipeline`
 * (including an optional terminal `RangeReductionRegistry` step) yields a `float`-compatible result.
 *
 * @note Inspects `ElementRegistry` metadata and static container/element mappings only;
 *       does not execute transforms or access `DataManager` state.
 */

#ifndef NEURALYZER_V2_TYPE_CHAIN_RESOLVER_HPP
#define NEURALYZER_V2_TYPE_CHAIN_RESOLVER_HPP

#include <span>     // std::span
#include <string>   // std::string
#include <typeindex>// std::type_index
#include <vector>   // std::vector

namespace Neuralyzer::Transforms::V2 {

class TransformPipeline;

/**
 * @brief Per-step type resolution result
 */
struct StepTypeInfo {
    std::string input_type_name; ///< Human-readable input container type
    std::string output_type_name;///< Human-readable output container type
    bool is_valid = true;        ///< Whether the step's input type matches the chain
};

/**
 * @brief Result of resolving a type chain through a sequence of transforms
 *
 * Contains per-step info (human-readable type names + validity) as well as
 * the final output types of the chain.
 */
struct TypeChainResult {
    std::vector<StepTypeInfo> steps;
    std::type_index output_element_type{typeid(void)};
    std::type_index output_container_type{typeid(void)};
    bool all_valid = true;
};

/**
 * @brief Map an individual registry input type (element or container) to its container type_index.
 * @param individual_type Element or container type from `ElementRegistry` metadata.
 * @return Corresponding container `std::type_index` (or @p individual_type if already a container).
 */
[[nodiscard]] std::type_index individualInputToContainerType(
        std::type_index individual_type) noexcept;

/**
 * @brief Resolve the type chain for a sequence of transform names
 *
 * Starting from @p input_container_type, walks the transforms in order
 * using metadata from the ElementRegistry.  For each step the function
 * records:
 *  - the human-readable input container name
 *  - the human-readable output container name
 *  - whether the step's required input matches the running type
 *
 * The ragged-container tracking mirrors TransformPipeline::execute():
 *  - time-grouped + produces_single_output → ragged becomes non-ragged
 *  - time-grouped + !produces_single_output → becomes ragged
 *  - element-wise transforms preserve the ragged state
 *
 * @param input_container_type The container type_index feeding the chain
 *        (e.g. typeid(MaskData), typeid(AnalogTimeSeries))
 * @param step_names Ordered transform names (element *or* container level)
 * @return TypeChainResult with per-step info and final output types
 */
TypeChainResult resolveTypeChain(
        std::type_index input_container_type,
        std::span<std::string const> step_names);

/**
 * @brief Resolve the type chain for an assembled `TransformPipeline`.
 */
[[nodiscard]] TypeChainResult resolvePipelineTypeChain(
        std::type_index input_container_type,
        TransformPipeline const & pipeline);

/**
 * @brief Return `true` when executing @p pipeline (including any terminal range reduction)
 *        on @p input_container_type yields a `float`-valued container or scalar output.
 */
[[nodiscard]] bool pipelineProducesFloat(
        std::type_index input_container_type,
        TransformPipeline const & pipeline);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TYPE_CHAIN_RESOLVER_HPP

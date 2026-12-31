/**
 * @file PipelineDescriptorBuilder.hpp
 * @brief Out-of-line helpers converting compiled `TransformPipeline` instances and JSON parameter
 *        strings into declarative `Examples::PipelineDescriptor` DTOs
 *
 * Bridges the runtime `TransformPipeline` builder surface (`addStep`, `addPreReduction`,
 * `setRangeReductionErased`) with the declarative `PipelineDescriptor` serialization structs
 * without pulling `<rfl/json.hpp>` or `ElementRegistry.hpp` into `TransformPipeline.hpp` or
 * `PipelineDescriptor.hpp`. Callers that construct typed C++ parameter structs can build a
 * `TransformPipeline` and export it to a `PipelineDescriptor`, while dynamic schema-driven callers
 * can assemble `PipelineStepDescriptor` and `RangeReductionStepDescriptor` entries from JSON
 * object strings in a single place.
 *
 * @note Opt-in descriptor construction and export surface; descriptor loading and JSON file I/O
 *       live in `io/PipelineLoader.hpp`.
 */
#ifndef NEURALYZER_V2_EXTENSION_PIPELINE_DESCRIPTOR_BUILDER_HPP
#define NEURALYZER_V2_EXTENSION_PIPELINE_DESCRIPTOR_BUILDER_HPP

#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/io/PipelineDescriptor.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace Neuralyzer::Transforms::V2 {

class TransformPipeline;

/**
 * @brief Export an in-memory `TransformPipeline` (pre-reductions, transform steps, parameter
 *        bindings, and terminal range reduction) into a declarative `Examples::PipelineDescriptor`.
 *
 * Uses `ElementRegistry::serializeParameters` and `RangeReductionRegistry::serializeParameters`
 * to serialize non-default step and reduction parameters into `rfl::Generic` parameter bags.
 *
 * @param pipeline Compiled or fluent-constructed pipeline to export
 * @return Equivalent `PipelineDescriptor`, or `PipelineError` if a step/reduction name is unknown
 *         or parameter serialization fails
 */
[[nodiscard]] std::expected<Examples::PipelineDescriptor, PipelineError>
exportPipelineToDescriptor(TransformPipeline const & pipeline);

/**
 * @brief Construct a `PipelineStepDescriptor` from a transform name and an optional JSON parameter
 *        object string.
 *
 * Leaves `parameters` unset (`std::nullopt`) when @p params_json is empty or `"{}"`. Auto-generates
 * a non-empty `step_id` from @p transform_name when @p step_id is empty.
 *
 * @return Populated `PipelineStepDescriptor`, or `std::nullopt` if @p transform_name is empty or
 *         @p params_json is not a valid JSON value.
 */
[[nodiscard]] std::optional<Examples::PipelineStepDescriptor>
makePipelineStepDescriptor(
        std::string transform_name,
        std::string_view params_json = "{}",
        std::string step_id = {});

/**
 * @brief Construct a `RangeReductionStepDescriptor` from a reduction name and an optional JSON
 *        parameter object string.
 *
 * Leaves `parameters` unset (`std::nullopt`) when @p params_json is empty or `"{}"`.
 *
 * @return Populated `RangeReductionStepDescriptor`, or `std::nullopt` if @p reduction_name is empty
 *         or @p params_json is not a valid JSON value.
 */
[[nodiscard]] std::optional<Examples::RangeReductionStepDescriptor>
makeRangeReductionDescriptor(
        std::string reduction_name,
        std::string_view params_json = "{}");

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_EXTENSION_PIPELINE_DESCRIPTOR_BUILDER_HPP

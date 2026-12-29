/**
 * @file PipelineDescriptor.hpp
 * @brief Lightweight reflect-cpp data-transfer structs describing a `TransformsV2` pipeline in JSON
 *
 * Represents the declarative, uncompiled shape of a `TransformsV2` pipeline (`PipelineMetadata`,
 * `PreReductionStepDescriptor`, `PipelineStepDescriptor`, `RangeReductionStepDescriptor`, and
 * `PipelineDescriptor`) using only STL containers and `rfl::Generic` parameter bags. Keeping the
 * schema DTOs decoupled from `TransformPipeline` and file-I/O headers lets command parameter
 * structs and declarative design specifications embed `PipelineDescriptor` by value with minimal
 * compile-time fan-out.
 *
 * @note Pure declarative DTO definitions; registry lookup, parameter deserialization, and
 *       compilation into executable `TransformPipeline` objects live in `PipelineLoader.hpp`.
 */

#ifndef NEURALYZER_V2_PIPELINE_DESCRIPTOR_HPP
#define NEURALYZER_V2_PIPELINE_DESCRIPTOR_HPP

#include <rfl/Generic.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Optional human-readable metadata attached to a `PipelineDescriptor`.
 */
struct PipelineMetadata {
    std::optional<std::string> name;
    std::optional<std::string> description;
    std::optional<std::string> version;
    std::optional<std::string> author;
    std::optional<std::string> created;
    std::optional<std::vector<std::string>> tags;
};

/**
 * @brief Declarative JSON representation of a single transform step prior to parameter binding.
 */
struct PipelineStepDescriptor {
    /// Unique identifier for this step within the pipeline (used in error diagnostics).
    std::string step_id;

    /// Registered transform name in `ElementRegistry`.
    std::string transform_name;

    /// Raw JSON parameter object parsed according to `transform_name`.
    std::optional<rfl::Generic> parameters;

    /// Parameter bindings mapping parameter field names to `PipelineValueStore` keys.
    std::optional<std::map<std::string, std::string>> param_bindings;

    std::optional<std::string> description;
    std::optional<bool> enabled;
    std::optional<std::vector<std::string>> tags;
};

/**
 * @brief Declarative JSON representation of a pre-execution reduction populating `PipelineValueStore`.
 */
struct PreReductionStepDescriptor {
    /// Registered reduction name in `RangeReductionRegistry`.
    std::string reduction_name;

    /// Destination key in `PipelineValueStore`.
    std::string output_key;

    /// Raw JSON parameter object parsed according to `reduction_name`.
    std::optional<rfl::Generic> parameters;

    /// Optional bindings from `PipelineValueStore` keys to this reduction's own parameter fields.
    std::optional<std::map<std::string, std::string>> param_bindings;

    std::optional<std::string> description;
};

/**
 * @brief Declarative JSON representation of a terminal range reduction collapsing a range to a scalar.
 */
struct RangeReductionStepDescriptor {
    /// Registered reduction name in `RangeReductionRegistry`.
    std::string reduction_name;

    /// Raw JSON parameter object parsed according to `reduction_name`.
    std::optional<rfl::Generic> parameters;

    std::optional<std::string> description;
};

/**
 * @brief Complete declarative `TransformsV2` pipeline descriptor (`steps` + optional reductions).
 */
struct PipelineDescriptor {
    std::optional<PipelineMetadata> metadata;
    std::optional<std::vector<PreReductionStepDescriptor>> pre_reductions;
    std::vector<PipelineStepDescriptor> steps;
    std::optional<RangeReductionStepDescriptor> range_reduction;
};

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_PIPELINE_DESCRIPTOR_HPP

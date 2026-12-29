/**
 * @file PipelineLoader.hpp
 * @brief Compilation and JSON file/string I/O bridging `PipelineDescriptor` DTOs to `TransformPipeline`
 *
 * Resolves declarative `PipelineDescriptor` structures against `ElementRegistry` and
 * `RangeReductionRegistry` metadata, deserializing concrete step parameter structs via reflect-cpp
 * and assembling executable `TransformPipeline` instances.
 *
 * @note Owns descriptor-to-pipeline compilation and JSON serialization helpers; pure schema DTOs
 *       live in `PipelineDescriptor.hpp`.
 */

#ifndef NEURALYZER_V2_PIPELINE_LOADER_HPP
#define NEURALYZER_V2_PIPELINE_LOADER_HPP

#include "core/TransformPipeline.hpp"// TransformPipeline
#include "detail/PipelineStep.hpp"   // PipelineStep
#include "detail/ReductionStep.hpp"  // ReductionStep
#include "io/PipelineDescriptor.hpp" // PipelineDescriptor & step DTOs

#include <rfl/Result.hpp>

#include <any>
#include <expected>
#include <fstream>
#include <string>
#include <utility>

namespace Neuralyzer::Transforms::V2 {
class ElementRegistry;
}

namespace Neuralyzer::Transforms::V2::Examples {

// ============================================================================
// Pipeline Step Factory Registry
// ============================================================================

using Neuralyzer::Transforms::V2::getPipelineStepFactoryRegistry;
using Neuralyzer::Transforms::V2::PipelineStepFactoryFn;
using Neuralyzer::Transforms::V2::RegisterPipelineStepFactory;
using Neuralyzer::Transforms::V2::registerPipelineStepFactoryFor;

/**
 * @brief Create `PipelineStep` using the factory registry without throwing.
 *
 * @param registry Element registry (for metadata lookup)
 * @param transform_name Transform name
 * @param params_any Type-erased parameters
 * @return `PipelineStep` with correctly typed parameters, or `PipelineError` on lookup/type mismatch
 */
[[nodiscard]] std::expected<PipelineStep, PipelineError> createPipelineStepFromRegistry(
        ElementRegistry const & registry,
        std::string const & transform_name,
        std::any const & params_any);

// ============================================================================
// Pipeline Loading Functions
// ============================================================================

/**
 * @brief Load a single pipeline step from JSON descriptor.
 *
 * @param descriptor Step descriptor from JSON
 * @return `rfl::Result<PipelineStep>` Success or error message
 */
rfl::Result<PipelineStep> loadStepFromDescriptor(PipelineStepDescriptor const & descriptor);

/**
 * @brief Load a pre-reduction from JSON descriptor.
 *
 * @param descriptor Pre-reduction step descriptor from JSON
 * @return `rfl::Result<ReductionStep>` Success or error message
 */
rfl::Result<ReductionStep> loadPreReductionFromDescriptor(
        PreReductionStepDescriptor const & descriptor);

/**
 * @brief Load a range reduction from JSON descriptor.
 *
 * @param descriptor Range reduction descriptor from JSON
 * @return `rfl::Result` containing `(name, params_any)` pair or error message
 */
rfl::Result<std::pair<std::string, std::any>> loadRangeReductionFromDescriptor(
        RangeReductionStepDescriptor const & descriptor);

/**
 * @brief Compile an in-memory `PipelineDescriptor` directly into an executable `TransformPipeline`.
 *
 * @param descriptor Parsed pipeline descriptor
 * @param allow_empty When `true`, accepts a 0-step identity descriptor without `range_reduction`
 * @return `rfl::Result<TransformPipeline>` Compiled pipeline or diagnostic error
 */
[[nodiscard]] rfl::Result<TransformPipeline> loadPipelineFromDescriptor(
        PipelineDescriptor const & descriptor,
        bool allow_empty = false);

/**
 * @brief Load a complete pipeline from a JSON string.
 *
 * @param json_str JSON string containing pipeline descriptor
 * @return `rfl::Result<TransformPipeline>` Loaded pipeline or error
 */
rfl::Result<TransformPipeline> loadPipelineFromJson(std::string const & json_str);

/**
 * @brief Load pipeline from a JSON file.
 *
 * @param filepath Path to JSON file
 * @return `rfl::Result<TransformPipeline>` Loaded pipeline or error
 */
rfl::Result<TransformPipeline> loadPipelineFromFile(std::string const & filepath);

/**
 * @brief Save pipeline descriptor to a JSON string.
 *
 * @param descriptor Pipeline descriptor to save
 * @return JSON representation
 */
std::string savePipelineToJson(PipelineDescriptor const & descriptor);

/**
 * @brief Save a pipeline descriptor to a JSON file.
 *
 * @param filepath Destination file path (parent directories are not created)
 * @param descriptor Pipeline descriptor to write
 * @return Success or error message
 */
rfl::Result<rfl::Nothing> savePipelineToFile(std::string const & filepath,
                                             PipelineDescriptor const & descriptor);

/**
 * @brief Load a pipeline descriptor from a JSON file (parse only; does not build `TransformPipeline`).
 *
 * @param filepath Path to JSON file
 * @return Parsed descriptor or error
 */
rfl::Result<PipelineDescriptor> loadPipelineDescriptorFromJsonFile(std::string const & filepath);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_PIPELINE_LOADER_HPP

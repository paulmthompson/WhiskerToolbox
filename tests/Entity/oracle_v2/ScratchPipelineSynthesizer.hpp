/**
 * @file ScratchPipelineSynthesizer.hpp
 * @brief Synthesizes type-compatible TransformsV2 pipeline JSON files and ForEachKey command
 *        payloads in ScratchArtifactPool for ShadowOracle command contract fuzzing.
 */

#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_SCRATCH_PIPELINE_SYNTHESIZER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_SCRATCH_PIPELINE_SYNTHESIZER_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

class DataManager;

namespace Neuralyzer::TestStochastic {
class ScratchArtifactPool;
}

namespace Neuralyzer::Entity::OracleV2 {

/// Optional predicate deciding whether a registered transform name is eligible for synthesis.
using TransformEligibilityFn = std::function<bool(std::string_view)>;

/**
 * @brief In-memory validated `TransformsV2` pipeline synthesized directly via `ElementRegistry`,
 *        `TypeChainResolver`, `SchemaParamSynthesizer`, and `loadStepFromDescriptor`.
 */
struct SynthesizedTransformPipeline {
    /// Compiled in-memory pipeline ready for direct `executePipeline()` / `executePipelineWithProvenance()`.
    Transforms::V2::TransformPipeline pipeline{};
    /// Serializable pipeline descriptor matching `pipeline`.
    Transforms::V2::Examples::PipelineDescriptor descriptor{};
    /// Resolved output container `DM_DataType` produced when feeding `input_data_type`.
    DM_DataType output_data_type{DM_DataType::Unknown};
    /// Ordered transform names composing the synthesized step chain.
    std::vector<std::string> step_names{};
};

/**
 * @brief Synthesized TransformsV2 pipeline artifact metadata written into a `ScratchArtifactPool`.
 */
struct SynthesizedScratchPipeline {
    /// Absolute path to the saved pipeline JSON file inside `ScratchArtifactPool::rootDir()`.
    std::string pipeline_filepath{};
    /// Resolved output container `DM_DataType` produced when feeding `input_data_type`.
    DM_DataType output_data_type{DM_DataType::Unknown};
    /// Ordered transform names composing the 1-to-3 step chain.
    std::vector<std::string> step_names{};
};

/**
 * @brief Synthesize an in-memory validated 1-to-@p max_steps single-input `TransformPipeline`
 *        compatible with @p input_data_type without writing any scratch files.
 */
[[nodiscard]] std::optional<SynthesizedTransformPipeline> synthesizeTransformPipeline(
        DM_DataType input_data_type,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        std::size_t max_steps = 3U,
        bool prefer_mergeable_output = false,
        TransformEligibilityFn const & eligibility_predicate = {});

/**
 * @brief Synthesize a 1-to-3 step single-input deterministic `TransformsV2` pipeline JSON file
 *        compatible with @p input_data_type inside @p scratch_pool.
 *
 * Uses `ElementRegistry`, `TypeChainResolver::resolveTypeChain`, `SchemaParamSynthesizer`, and
 * `loadStepFromDescriptor` so every synthesized step is schema-valid and loadable.
 *
 * @param input_data_type Input container data type in `DataManager`.
 * @param dm Live workspace `DataManager`.
 * @param scratch_pool Per-seed RAII `/tmp` scratch pool owning the written JSON file.
 * @param rng Seeded PRNG.
 * @param next_symbol_serial Monotonic symbol counter for unique filenames.
 * @param prefer_mergeable_output When true, prefers chains whose output is `Points`, `Line`, or `Mask`.
 * @return Synthesized pipeline file path, output `DM_DataType`, and step chain.
 */
[[nodiscard]] SynthesizedScratchPipeline synthesizeScratchPipeline(
        DM_DataType input_data_type,
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        bool prefer_mergeable_output = false);

/**
 * @brief Convenience wrapper returning the synthesized `TransformsV2` pipeline JSON file path.
 */
[[nodiscard]] std::string synthesizeScratchPipelineJsonFile(
        DM_DataType input_data_type,
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial);

/**
 * @brief Synthesize a JSON parameter string for `RunTransformsV2Pipeline` or
 *        `RunTransformsV2PipelineAtTime` (including controlled negative failure-atomicity draws).
 */
[[nodiscard]] std::string synthesizeRunTransformsPipelineCommandJson(
        bool single_frame_at_time,
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double negative_fault_probability);

/**
 * @brief Synthesize a JSON parameter string for `ForEachKey` exercising multi-item `${variable}`
 *        expansion across undoable, mutating, persistence, and transform sub-commands (plus
 *        controlled negative failure-atomicity draws).
 */
[[nodiscard]] std::string synthesizeForEachKeyCommandJson(
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double negative_fault_probability);

/**
 * @brief Synthesize a JSON parameter string for `BuildTensorDesign` across `design_json_path`,
 *        `inline_design`, and `inline_design_json` payloads (reusing `TensorDesignFuzzFixtures`
 *        plus controlled negative failure-atomicity draws).
 *
 * @param allowed_row_kind_mask Bitmask restricting positive row-source kinds for Swarm Testing:
 *        bit 0 = `DataContainer`, bit 1 = `TimeFrame`, bit 2 = `EntityGroup` (`0x07` = all).
 */
[[nodiscard]] std::string synthesizeBuildTensorDesignCommandJson(
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double negative_fault_probability,
        std::uint8_t allowed_row_kind_mask = 0x07U);

/**
 * @brief Synthesize a JSON parameter string for `PropagateUncertainty` discovering live derived
 *        `AnalogTimeSeries` / 2D `TensorData` targets and reachable perturbable ancestor roots
 *        (exercising 2D summary, 3D draws, dual 2D+3D outputs, `shared_offset_sd`, `"ensemble"` /
 *        `"interval"` strategies, and controlled negative failure-atomicity draws).
 */
[[nodiscard]] std::string synthesizePropagateUncertaintyCommandJson(
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double negative_fault_probability);

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_SCRATCH_PIPELINE_SYNTHESIZER_HPP

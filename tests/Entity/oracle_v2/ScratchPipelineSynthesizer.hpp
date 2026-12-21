/**
 * @file ScratchPipelineSynthesizer.hpp
 * @brief Synthesizes type-compatible TransformsV2 pipeline JSON files and ForEachKey command
 *        payloads in ScratchArtifactPool for ShadowOracle command contract fuzzing.
 */

#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_SCRATCH_PIPELINE_SYNTHESIZER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_SCRATCH_PIPELINE_SYNTHESIZER_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::TestStochastic {
class ScratchArtifactPool;
}

namespace Neuralyzer::Entity::OracleV2 {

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

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_SCRATCH_PIPELINE_SYNTHESIZER_HPP

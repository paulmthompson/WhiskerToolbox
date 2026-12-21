/**
 * @file SchemaParamSynthesizer.hpp
 * @brief Workspace-aware ParameterSchema argument synthesizer for ShadowOracle contract fuzzing
 *
 * Synthesizes schema-valid (and controlled failure-atomicity negative) JSON parameter objects
 * bound to live `DataManager`, `EntityRegistry`, and `EntityGroupManager` state with zero
 * command-specific hardcoding (`Phase S3` & `Phase S4` contract fuzzing).
 *
 * For local quasi-Monte Carlo (`SobolSequence`) parameter sensitivity perturbation (`Gotcha 9`),
 * see `Diagnostics/Sampling/ParameterPerturbation.hpp` in `WhiskerToolbox::Diagnostics`.
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP

#include "ParameterSchema/ParameterSchema.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::TestStochastic {

/**
 * @brief Options controlling `SchemaParamSynthesizer` JSON synthesis against a live `DataManager`.
 */
struct ContractFuzzSynthesisOptions {
    /// Probability in `[0.0, 1.0]` of injecting a valid-JSON domain/state fault (collision,
    /// missing key, cross-clock mismatch, inverted frame range, invalid bound) to test failure atomicity.
    double negative_fault_probability = 0.15;

    /// When true, `FrameIndex` fields occasionally emit `"${current_frame}"` / `"${mark_frame}"`
    /// template variables (`mark_frame <= current_frame`) for `commands::substituteVariables` testing.
    bool allow_runtime_frame_variables = false;

    /// Optional container keys excluded from being selected as primary targets (empty by default).
    std::vector<std::string> excluded_primary_keys{};
};

/**
 * @brief Single synthesized JSON parameter draw for contract fuzzing.
 */
struct SynthesizedParamDraw {
    /// Serialized JSON object string ready for `CommandRegistry::create` or `rfl::json::read`.
    std::string params_json{"{}"};

    /// True when the live workspace contained compatible containers/clocks for all required fields.
    bool workspace_satisfies_schema = true;

    /// True when a negative domain/collision fault was deliberately injected into `params_json`.
    bool injected_negative_fault = false;
};

/**
 * @brief `ParameterSchema`-driven JSON argument synthesizer for contract fuzzing.
 */
class SchemaParamSynthesizer {
public:
    /**
     * @brief Synthesize one JSON parameter object for @p schema bound to live @p dm state.
     */
    [[nodiscard]] static SynthesizedParamDraw synthesizeContractFuzz(
            ParameterSchema const & schema,
            DataManager & dm,
            std::mt19937_64 & rng,
            std::uint64_t & next_symbol_serial,
            ContractFuzzSynthesisOptions const & options = {});
};

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP

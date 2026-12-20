/**
 * @file SchemaParamSynthesizer.hpp
 * @brief Dual-mode ParameterSchema argument synthesizer (FullRangeContractFuzz + LocalSobolHypercube)
 *
 * Implements Phase S3 Step S3a of the ShadowOracle v2 roadmap:
 * 1. `FullRangeContractFuzz`: Synthesizes schema-valid (and controlled failure-atomicity negative)
 *    JSON parameter objects bound to live `DataManager`, `EntityRegistry`, and `EntityGroupManager`
 *    state with zero command-specific hardcoding.
 * 2. `LocalSobolHypercube`: Delegates to production `parameter_schema::generateSobolPerturbations`
 *    for low-discrepancy quasi-Monte Carlo `±x%` numeric knob sweeps (shared with Gotcha 9).
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP

#include "ParameterSchema/ParameterPerturbation.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::TestStochastic {

/**
 * @brief Operating mode of the dual-mode `SchemaParamSynthesizer`.
 */
enum class SchemaSamplingMode : std::uint8_t {
    FullRangeContractFuzz = 0,///< Full valid domain + live workspace binding + negative fault draws
    LocalSobolHypercube = 1   ///< Low-discrepancy Sobol ±x% neighborhood around a baseline JSON
};

/**
 * @brief Options controlling `FullRangeContractFuzz` JSON synthesis against a live `DataManager`.
 */
struct ContractFuzzSynthesisOptions {
    /// Probability in `[0.0, 1.0]` of injecting a valid-JSON domain/state fault (collision,
    /// missing key, cross-clock mismatch, missing group/entity selection) to test failure atomicity.
    double negative_fault_probability = 0.15;

    /// Optional container keys excluded from being selected as primary targets (e.g. to preserve
    /// a sentinel container if desired; empty by default).
    std::vector<std::string> excluded_primary_keys{};
};

/**
 * @brief Single synthesized JSON parameter draw from `FullRangeContractFuzz`.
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
 * @brief Dual-mode `ParameterSchema`-driven JSON argument synthesizer.
 */
class SchemaParamSynthesizer {
public:
    /**
     * @brief Synthesize one JSON parameter object for @p schema bound to live @p dm state
     *        (`SchemaSamplingMode::FullRangeContractFuzz`).
     */
    [[nodiscard]] static SynthesizedParamDraw synthesizeContractFuzz(
            ParameterSchema const & schema,
            DataManager & dm,
            std::mt19937_64 & rng,
            std::uint64_t & next_symbol_serial,
            ContractFuzzSynthesisOptions const & options = {});

    /**
     * @brief Generate quasi-random Sobol `±x%` perturbations around @p baseline_json
     *        (`SchemaSamplingMode::LocalSobolHypercube`).
     */
    [[nodiscard]] static std::vector<std::string> synthesizeSobolHypercube(
            ParameterSchema const & schema,
            std::string const & baseline_json,
            parameter_schema::SobolPerturbationOptions const & options = {});
};

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP

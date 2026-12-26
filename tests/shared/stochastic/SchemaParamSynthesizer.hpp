/**
 * @file SchemaParamSynthesizer.hpp
 * @brief Workspace-aware ParameterSchema argument synthesizer for ShadowOracle contract fuzzing
 *
 * Synthesizes schema-valid (and controlled failure-atomicity negative) JSON parameter objects
 * bound to live `DataManager`, `EntityRegistry`, and `EntityGroupManager` state via externally
 * injected `FuzzFieldBindingMap` policies — keeping `ParameterSchema` completely free of
 * fuzzer-specific enums or relational rules.
 *
 * For local quasi-Monte Carlo (`SobolSequence`) parameter sensitivity perturbation (`Gotcha 9`),
 * see `Diagnostics/Sampling/ParameterPerturbation.hpp` in `WhiskerToolbox::Diagnostics`.
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

class DataManager;

namespace Neuralyzer::TestStochastic {

class ScratchArtifactPool;

/**
 * @brief Test-side semantic binding role injected per field into `SchemaParamSynthesizer`.
 */
enum class FuzzFieldRole : std::uint8_t {
    PlainValue = 0,         ///< Numeric/bool/enum/string synthesized from min/max/allowed_values
    ExistingDataKey = 1,    ///< Bind to a live DataManager key (filtered by allowed_data_types)
    TargetDataKey = 2,      ///< Bind to a compatible existing target key or fresh output key
    ExistingTimeKey = 3,    ///< Bind to a registered TimeKey in DataManager
    NewTimeKey = 4,         ///< Mint a fresh non-colliding TimeKey name (or occasional collision test)
    EntityGroupId = 5,      ///< Bind to a live GroupId in EntityGroupManager
    EntityIdList = 6,       ///< Sample live EntityIds from the bound container
    FrameIndex = 7,         ///< Synthesize within active TimeFrame range [0, max_frame]
    ScratchFilePath = 8,    ///< Bind to an ephemeral /tmp scratch path (SaveData / LoadData)
    GeneratorName = 9,      ///< Registered DataSynthesizer generator identifier
    FormatIdentifier = 10,  ///< Registered IO format identifier (e.g. "csv", "uint16_length")
    DataTypeIdentifier = 11,///< Canonical DataObject / TimeFrame type name
    DynamicSubParams = 12   ///< rfl::Generic sub-parameter object synthesized from sibling generator/format
};

/**
 * @brief External test-side binding rules for a single `ParameterSchema` field.
 */
struct FuzzFieldBinding {
    FuzzFieldRole role = FuzzFieldRole::PlainValue;
    std::vector<DM_DataType> allowed_data_types{};
    std::string related_field{};
    bool target_must_not_exist = false;
    bool prefer_distinct_from_related = false;
    std::string cross_clock_flag_field{};
    std::vector<std::string> allowed_values_override{};
    std::optional<double> min_value_override{};
    std::optional<double> max_value_override{};
};

/// Map from reflected field name -> external fuzz binding rule.
using FuzzFieldBindingMap = std::unordered_map<std::string, FuzzFieldBinding>;

/**
 * @brief Lightweight pre-extracted generator descriptor passed into `SchemaParamSynthesizer`
 *        for dynamic `SynthesizeData` sub-schema parameter generation without coupling
 *        `SchemaParamSynthesizer` to `DataSynthesizer` link dependencies.
 */
struct DynamicGeneratorSpec {
    std::string generator_name;
    std::string output_type;
    ParameterSchema parameter_schema;
    FuzzFieldBindingMap field_bindings{};
};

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

    /// Optional external field-binding map for the top-level schema (`nullptr` => all `PlainValue`).
    FuzzFieldBindingMap const * field_bindings = nullptr;

    /// Optional per-seed RAII `/tmp` scratch pool pairing `SaveData` outputs with `LoadData` inputs.
    ScratchArtifactPool * scratch_pool = nullptr;

    /// Optional catalog of registered `DataSynthesizer` generators for `GeneratorName` / `DynamicSubParams`.
    std::vector<DynamicGeneratorSpec> const * available_generators = nullptr;

    /// Internal flag enabled automatically when synthesizing nested `GeneratorRegistry` parameter structs.
    bool use_compact_generator_defaults = false;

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
 * @brief Deterministic FuzzTest/property-test knob streams mapped onto a `ParameterSchema`
 *        without requiring a live `DataManager` or `std::mt19937_64`.
 */
struct DeterministicKnobSlice {
    std::span<double const> numeric_knobs{};
    std::span<std::uint8_t const> choice_knobs{};
    std::uint16_t fallback_seed = 0U;
    bool allow_out_of_range = false;
};

/**
 * @brief `ParameterSchema`-driven JSON argument synthesizer for contract and coverage-guided fuzzing.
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

    /**
     * @brief Synthesize a deterministic JSON parameter object string from coverage-guided
     *        numeric and discrete knob spans (passing in-range finite values through verbatim
     *        to preserve `trace-cmp` feedback).
     */
    [[nodiscard]] static std::string synthesizeJsonFromKnobs(
            ParameterSchema const & schema,
            DeterministicKnobSlice const & knobs);
};

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_SCHEMA_PARAM_SYNTHESIZER_HPP

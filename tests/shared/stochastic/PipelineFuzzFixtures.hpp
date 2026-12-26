/**
 * @file PipelineFuzzFixtures.hpp
 * @brief Framework-agnostic `TransformsV2` typed pipeline decoders, seed collectors, and
 *        $O(M)$ output/provenance invariant verifiers shared across property and fuzz suites.
 *
 * Container synthesis lives in `StochasticDataBuilders.hpp`; this header owns only
 * `TransformsV2` pipeline step/pre-reduction decoding (`ElementRegistry`, `TypeChainResolver`,
 * `SchemaParamSynthesizer`) and `PipelineExecutionProvenance` invariant verification.
 *
 * @note Test-only shared utility under `tests/shared/stochastic/`; takes zero dependency on
 *       Catch2 or GoogleTest/FuzzTest.
 */

#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "stochastic/StochasticDataBuilders.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Single pipeline step specification decoded via `ElementRegistry` and `SchemaParamSynthesizer`.
 */
struct FuzzStepSpec {
    std::uint16_t transform_selector = 0;
    bool allow_out_of_range_params = false;
    std::vector<double> numeric_knobs;
    std::vector<std::uint8_t> choice_knobs;
};

/**
 * @brief Pre-execution reduction specification feeding `PipelineValueStore` -> `param_bindings`.
 */
struct FuzzPreReductionSpec {
    std::uint16_t reduction_selector = 0;
    std::uint8_t target_field_selector = 0;
    std::vector<double> reduction_knobs;
};

/**
 * @brief Decode `1..N` step specs (and optional pre-reduction bindings) into a type-valid
 *        `PipelineDescriptor` starting from @p input's container type.
 */
[[nodiscard]] std::optional<Transforms::V2::Examples::PipelineDescriptor>
decodeTypedPipelineDescriptor(
        DataTypeVariant const & input,
        std::vector<FuzzStepSpec> const & step_specs,
        std::vector<FuzzPreReductionSpec> const & pre_reduction_specs = {});

/**
 * @brief Build deterministic seed `(pipeline_json, FuzzContainerSpec)` pairs covering every
 *        registered unary transform (plus a pre-reduction `ZScoreNormalizeV2` pipeline).
 */
[[nodiscard]] std::vector<std::tuple<std::string, FuzzContainerSpec>>
collectRegisteredUnaryPipelineJsonSeeds();

/**
 * @brief Check $O(M)$ output container invariants and `PipelineExecutionProvenance` index bounds.
 *
 * @return `std::nullopt` when all invariants hold, or a diagnostic description of the first violation.
 */
[[nodiscard]] std::optional<std::string> verifyPipelineOutputAndProvenance(
        DataTypeVariant const & input,
        DataTypeVariant const & output,
        Transforms::V2::PipelineExecutionProvenance const & provenance);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP

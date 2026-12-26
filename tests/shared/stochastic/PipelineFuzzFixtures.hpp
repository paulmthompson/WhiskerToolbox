/**
 * @file PipelineFuzzFixtures.hpp
 * @brief Framework-agnostic `TransformsV2` container builders, typed pipeline decoders, and
 *        $O(M)$ output/provenance invariant verifiers shared across property and fuzz suites.
 *
 * Keyed directly by `DM_DataType` and backed by `DataTypeIndexBridge`, `TypeIndexMapper`,
 * `ElementRegistry::getCompatibleTransformsForContainer`, and `SchemaParamSynthesizer` so fuzz
 * targets remain thin domain adapters without duplicating registry or schema traversal logic.
 *
 * @note Test-only shared utility under `tests/shared/stochastic/`; takes zero dependency on
 *       Catch2 or GoogleTest/FuzzTest.
 */

#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace Neuralyzer::TestStochastic {

/// All 8 non-media pipeline container `DM_DataType` families.
inline constexpr std::array<DM_DataType, 8> kPipelineContainerDataTypes = {
        DM_DataType::Analog,
        DM_DataType::RaggedAnalog,
        DM_DataType::DigitalEvent,
        DM_DataType::DigitalInterval,
        DM_DataType::Points,
        DM_DataType::Line,
        DM_DataType::Mask,
        DM_DataType::Tensor};

/**
 * @brief Single element or row payload specification inside a synthetic test container.
 */
struct FuzzSamplePayload {
    std::int64_t time_offset = 0;///< Storage `TimeFrameIndex` offset in `[0, 560]`
    float primary = 0.0f;        ///< Sample value, point `x`, interval width seed, or cell value
    float secondary = 0.0f;      ///< Point `y`, polyline step delta, or mask `y` seed
    std::uint8_t sub_count = 1;  ///< Vertices per polyline or pixels per mask (`[0, 16]`)
};

/**
 * @brief Framework-agnostic specification of a small synthetic root container.
 */
struct FuzzContainerSpec {
    DM_DataType data_type = DM_DataType::Analog;
    std::uint8_t clock_mode = 0;           ///< Selects dense/sparse/disjoint/overlapping & clock stride
    std::uint8_t tensor_cols = 1;          ///< Column count `[1, 8]` for `DM_DataType::Tensor`
    std::vector<FuzzSamplePayload> samples;///< Bounded element/row payloads (`[0, 32]`)
};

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
 * @brief Materialize a `DataTypeVariant` (with an attached monotonic `TimeFrame`) from @p spec.
 */
[[nodiscard]] DataTypeVariant buildFuzzContainer(FuzzContainerSpec const & spec);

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

/**
 * @file PipelineFuzzFixtures.hpp
 * @brief Framework-agnostic `TransformsV2` typed pipeline decoders, seed collectors, and
 *        $O(M)$ output/provenance invariant verifiers shared across property and fuzz suites.
 *
 * Container synthesis lives in `StochasticDataBuilders.hpp`; this header owns only
 * `TransformsV2` pipeline step/pre-reduction/terminal-reduction decoding (`ElementRegistry`,
 * `RangeReductionRegistry`, `TypeChainResolver`, `SchemaParamSynthesizer`) and
 * `PipelineExecutionProvenance` invariant verification.
 *
 * @note Test-only shared utility under `tests/shared/stochastic/`; takes zero dependency on
 *       Catch2 or GoogleTest/FuzzTest.
 */

#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "stochastic/StochasticDataBuilders.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <typeindex>
#include <vector>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Single pipeline step specification decoded via `ElementRegistry` and `SchemaParamSynthesizer`.
 */
struct FuzzStepSpec {
    std::uint16_t transform_selector = 0;
    bool allow_out_of_range_params = false;
    std::vector<double> numeric_knobs{};
    std::vector<std::uint8_t> choice_knobs{};
};

/**
 * @brief Pre-execution reduction specification feeding `PipelineValueStore` -> `param_bindings`.
 */
struct FuzzPreReductionSpec {
    std::uint16_t reduction_selector = 0;
    std::uint8_t target_field_selector = 0;
    std::vector<double> reduction_knobs{};
};

/**
 * @brief Result of building a type-validated single-input `TransformsV2` transform chain.
 */
struct TypedTransformChain {
    std::vector<std::string> step_names{};
    std::type_index output_container_type{typeid(void)};
};

/**
 * @brief Policy controlling candidate filtering and step-index selection in `buildTypedTransformChain()`.
 */
struct TypedTransformChainOptions {
    /// Maximum number of steps to chain.
    std::size_t max_steps = 1U;
    /// Reject chains that include more than one transform marked `is_expensive`.
    bool allow_at_most_one_expensive_step = false;
    /// Require the resolved output container type to map to a valid `DM_DataType`.
    bool require_dm_data_type_output = false;
    /// Optional predicate filtering eligible transform names (empty = allow all single-input transforms).
    std::function<bool(std::string_view)> eligibility_predicate{};
    /// Optional soft-preference predicate on valid candidate output container types (falls back to
    /// all candidates when none satisfy the preference).
    std::function<bool(std::type_index)> preferred_output_predicate{};
    /// Callback returning the starting probe index in `[0, pool_size)` for step `step_idx` (defaults to `0`).
    std::function<std::size_t(std::size_t step_idx, std::size_t pool_size)> pick_start_index{};
};

/**
 * @brief Build a `1..max_steps` single-input `TransformsV2` transform chain starting from
 *        @p start_container via `ElementRegistry` and `resolveTypeChain()`.
 */
[[nodiscard]] TypedTransformChain buildTypedTransformChain(
        std::type_index start_container,
        TypedTransformChainOptions const & options);

/**
 * @brief Decode `1..N` step specs (and optional pre-reduction bindings) into a type-valid
 *        `PipelineDescriptor` starting from @p start_container.
 */
[[nodiscard]] std::optional<Transforms::V2::Examples::PipelineDescriptor>
decodeTypedPipelineDescriptorForContainerType(
        std::type_index start_container,
        std::span<FuzzStepSpec const> step_specs,
        std::span<FuzzPreReductionSpec const> pre_reduction_specs = {});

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
 * @brief Decode `0..N` deterministic single-input steps plus a compatible terminal
 *        `RangeReductionStepDescriptor` reducing @p start_container to a `float` scalar.
 */
[[nodiscard]] std::optional<Transforms::V2::Examples::PipelineDescriptor>
decodeTypedContainerToScalarDescriptor(
        std::type_index start_container,
        std::span<FuzzStepSpec const> step_specs,
        std::uint16_t reduction_selector);

/**
 * @brief Decode a deterministic `1..2`-step row-anchored `PipelineDescriptor` mapping @p row_input
 *        to @p target_output_type (`typeid(float)`, `typeid(ClockTicksInterval)`, or
 *        `typeid(TensorData)`), binding `SampleAtTick` steps to @p sample_target_keys when present.
 */
[[nodiscard]] std::optional<Transforms::V2::Examples::PipelineDescriptor>
decodeTypedRowPipelineDescriptor(
        Transforms::V2::RowInputDescriptor const & row_input,
        std::span<FuzzStepSpec const> step_specs,
        std::type_index target_output_type,
        std::span<std::string const> sample_target_keys = {});

/**
 * @brief Build deterministic seed `(pipeline_json, FuzzContainerSpec)` pairs covering every
 *        registered single-input transform plus a `PipelineValueStore` pre-reduction seed.
 */
[[nodiscard]] std::vector<std::tuple<std::string, FuzzContainerSpec>>
collectRegisteredUnaryPipelineJsonSeeds();

/**
 * @brief Audit structural container invariants and $O(1)$/endpoint `MappingDescriptor` bounds
 *        after a successful `executePipelineWithProvenance()` invocation.
 *
 * @return `std::nullopt` when all invariants hold, or a diagnostic description of the violation.
 */
[[nodiscard]] std::optional<std::string> verifyPipelineOutputAndProvenance(
        DataTypeVariant const & input,
        DataTypeVariant const & output,
        Transforms::V2::PipelineExecutionProvenance const & provenance);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_PIPELINE_FUZZ_FIXTURES_HPP

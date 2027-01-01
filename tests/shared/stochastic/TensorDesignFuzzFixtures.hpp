/**
 * @file TensorDesignFuzzFixtures.hpp
 * @brief Shared stochastic `DesignSpec` workspace seeder, registry-driven recipe decoder, JSON
 *        seed collector, and 3-way lazy/eager/shadow-replay invariant oracle.
 *
 * Composes `StochasticWorkspaceSeeder` and `PipelineFuzzFixtures` (`ElementRegistry`,
 * `RangeReductionRegistry`, `SchemaParamSynthesizer`) so Google `FuzzTest`
 * (`fuzz_tensor_design_registry`), Catch2 property suites, and `ShadowOracle` v2 share one
 * framework-agnostic `TensorDesign` generator and invariant checker without hardcoding transform
 * names or container keys.
 *
 * @note Test-only shared utility under `tests/shared/stochastic/`; takes zero dependency on
 *       Catch2 or GoogleTest/FuzzTest.
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP

#include "TensorDesign/TensorDesignSpec.hpp"
#include "stochastic/PipelineFuzzFixtures.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class DataManager;
class TensorData;

namespace Neuralyzer::TensorDesign {
class CompiledTensorDesignPlan;
}

namespace Neuralyzer::TestStochastic {

/**
 * @brief Compact fuzzer knobs describing one `ColumnSpec` decoded via `PipelineFuzzFixtures`.
 */
struct FuzzColumnPipelineSpec {
    std::uint8_t projection_selector = 0;///< Direct `$row`/cohort/block, `GatherResult` window slice, or bulk `ClockTicks` / external block
    std::uint8_t target_slot_selector = 0;
    bool use_window_pipeline = true;
    bool half_open = false;
    bool allow_type_mismatch = false;///< Controlled negative fuzzing of `TypeChainResolver` rejections
    std::vector<FuzzStepSpec> window_steps{};
    std::vector<FuzzStepSpec> pipeline_steps{};
    std::uint16_t reduction_selector = 0;
};

/**
 * @brief Multi-clock, multi-family, group- and 1-hop-enriched workspace configuration.
 */
struct FuzzTensorDesignWorkspaceSpec {
    std::uint64_t rng_seed = 1ULL;
    std::uint8_t extra_clock_mode = 0; ///< `0`: none, `1`: 0-frame `"stub_clk"`, `2`: non-uniform `"offset_clk"` + `"ana_offset"`
    std::uint8_t upstream_hop_mode = 0;///< `0`: none, `1..N`: registry-synthesized 1-hop `TransformsV2` derived container
};

/**
 * @brief Compact fuzzer input decoded against any live `DataManager` into a `TensorDesign::DesignSpec`.
 */
struct FuzzTensorDesignInput {
    std::uint8_t row_kind_selector = 0;///< `DataContainer`, `TimeFrame`, `EntityGroup`, or controlled negative `None`
    std::uint8_t row_source_selector = 0;
    bool explicit_output_time_key = false;
    std::vector<FuzzColumnPipelineSpec> columns{};
};

/**
 * @brief Populate @p dm with 2–3 clocks, all 7 container families, cross-clock series,
 *        `ElementGroup` + `ContainerCohort` groups, and an optional 1-hop `TransformsV2` derived container.
 */
void populateFuzzTensorDesignWorkspace(
        DataManager & dm,
        FuzzTensorDesignWorkspaceSpec const & ws_spec);

/**
 * @brief Decode @p input against the live containers, clocks, and groups in @p dm into a `DesignSpec`.
 */
[[nodiscard]] TensorDesign::DesignSpec decodeFuzzTensorDesignSpec(
        DataManager & dm,
        FuzzTensorDesignInput const & input);

/**
 * @brief Collect canonical `(DesignSpec JSON, FuzzTensorDesignWorkspaceSpec)` seed corpus entries
 *        spanning all 3 `RowSourceKind`s and all column execution shapes.
 */
[[nodiscard]] std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>>
collectTensorDesignJsonSeeds();

/**
 * @brief Verify output shape, derived `RowDescriptor` contract, and 3-way bit-exact parity
 *        (`buildLazy` vs. `materialize(dm)` vs. `CompiledTensorDesignShadowOp::evaluate(overlay)`).
 *
 * When @p precompiled_plan is supplied, reuses it instead of re-compiling @p spec.
 * When @p keep_registered_key is non-null and non-empty, leaves the registered materialized
 * tensor in @p dm under `*keep_registered_key` so callers can immediately run downstream
 * lineage checks without re-compiling or re-materializing.
 *
 * @return `std::nullopt` when all invariants hold, or a diagnostic description of the first violation.
 */
[[nodiscard]] std::optional<std::string> verifyDesignedTensorInvariants(
        DataManager & dm,
        TensorDesign::DesignSpec const & spec,
        TensorData & lazy_tensor,
        TensorDesign::CompiledTensorDesignPlan const * precompiled_plan = nullptr,
        std::string const * keep_registered_key = nullptr);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP

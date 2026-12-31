/**
 * @file test_tensor_design_fuzz_fixtures.cpp
 * @brief Deterministic property tests for shared `TensorDesignFuzzFixtures` workspace seeding,
 *        registry-driven `DesignSpec` decoding, JSON seed corpus coverage, and 3-way
 *        lazy/eager/shadow-replay invariant verification.
 */
#include "stochastic/TensorDesignFuzzFixtures.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

using Neuralyzer::TensorDesign::ColumnSpec;
using Neuralyzer::TensorDesign::CompiledTensorDesignPlan;
using Neuralyzer::TensorDesign::DesignSpec;
using Neuralyzer::TensorDesign::RowSourceKind;
using Neuralyzer::TestStochastic::collectTensorDesignJsonSeeds;
using Neuralyzer::TestStochastic::decodeFuzzTensorDesignSpec;
using Neuralyzer::TestStochastic::FuzzColumnPipelineSpec;
using Neuralyzer::TestStochastic::FuzzStepSpec;
using Neuralyzer::TestStochastic::FuzzTensorDesignInput;
using Neuralyzer::TestStochastic::FuzzTensorDesignWorkspaceSpec;
using Neuralyzer::TestStochastic::populateFuzzTensorDesignWorkspace;
using Neuralyzer::TestStochastic::verifyDesignedTensorInvariants;

[[nodiscard]] FuzzStepSpec drawRandomStepSpec(std::mt19937_64 & rng) {
    FuzzStepSpec step;
    step.transform_selector = static_cast<std::uint16_t>(rng() & 0xFFFFU);
    step.numeric_knobs = {
            static_cast<double>(static_cast<int>(rng() % 21ULL) - 10),
            static_cast<double>(1ULL + (rng() % 15ULL))};
    step.choice_knobs = {static_cast<std::uint8_t>(rng() & 0xFFU)};
    return step;
}

[[nodiscard]] FuzzColumnPipelineSpec drawRandomColumnSpec(std::mt19937_64 & rng) {
    FuzzColumnPipelineSpec col;
    col.projection_selector = static_cast<std::uint8_t>(rng() & 0xFFU);
    col.target_slot_selector = static_cast<std::uint8_t>(rng() & 0xFFU);
    col.use_window_pipeline = (rng() & 1ULL) != 0ULL;
    col.half_open = (rng() & 1ULL) != 0ULL;
    col.window_steps = {drawRandomStepSpec(rng), drawRandomStepSpec(rng)};
    std::size_t const num_steps = 1U + (rng() % 2ULL);
    for (std::size_t s = 0U; s < num_steps; ++s) {
        col.pipeline_steps.push_back(drawRandomStepSpec(rng));
    }
    col.reduction_selector = static_cast<std::uint16_t>(rng() & 0xFFFFU);
    return col;
}

}// namespace

TEST_CASE("TensorDesignFuzzFixtures canonical JSON seed corpus satisfies 3-way invariants",
          "[tensor_design][fuzz_fixtures]") {
    auto const seeds = collectTensorDesignJsonSeeds();
    REQUIRE(seeds.size() >= 12U);

    bool saw_data_container = false;
    bool saw_time_frame = false;
    bool saw_entity_group = false;

    for (auto const & [json_str, ws_spec]: seeds) {
        DataManager dm;
        populateFuzzTensorDesignWorkspace(dm, ws_spec);

        auto const parsed = Neuralyzer::TensorDesign::parseDesignSpecJson(json_str);
        INFO(json_str);
        REQUIRE(parsed.has_value());

        saw_data_container =
                saw_data_container || (parsed->row_source.kind == RowSourceKind::DataContainer);
        saw_time_frame =
                saw_time_frame || (parsed->row_source.kind == RowSourceKind::TimeFrame);
        saw_entity_group =
                saw_entity_group || (parsed->row_source.kind == RowSourceKind::EntityGroup);

        auto const plan = CompiledTensorDesignPlan::compile(dm, *parsed);
        REQUIRE(plan.has_value());

        auto lazy = plan->buildLazy(dm);
        REQUIRE(lazy.has_value());

        auto const err = verifyDesignedTensorInvariants(dm, *parsed, *lazy);
        INFO(err.value_or(""));
        CHECK_FALSE(err.has_value());
    }

    CHECK(saw_data_container);
    CHECK(saw_time_frame);
    CHECK(saw_entity_group);
}

TEST_CASE("TensorDesignFuzzFixtures deterministic stochastic sweep covers all row sources and column shapes",
          "[tensor_design][fuzz_fixtures]") {
    std::mt19937_64 rng(0x5EED4A10ULL);// NOLINT(cert-msc51-cpp) deterministic property-test seed

    std::size_t compiled_count = 0U;
    std::size_t discrete_container_hits = 0U;
    std::size_t analog_container_hits = 0U;
    std::size_t tensor_container_hits = 0U;
    std::size_t derived_hop_hits = 0U;
    std::size_t timeframe_hits = 0U;
    std::size_t element_group_hits = 0U;
    std::size_t cohort_group_hits = 0U;

    std::size_t direct_row_col_hits = 0U;
    std::size_t external_source_col_hits = 0U;
    std::size_t multi_col_block_hits = 0U;

    for (std::uint8_t hop = 0U; hop < 4U; ++hop) {
        for (std::uint8_t clk_mode = 0U; clk_mode < 3U; ++clk_mode) {
            FuzzTensorDesignWorkspaceSpec const ws_spec{
                    .rng_seed = 100ULL + static_cast<std::uint64_t>(hop * 7U + clk_mode),
                    .extra_clock_mode = clk_mode,
                    .upstream_hop_mode = hop};
            DataManager dm;
            populateFuzzTensorDesignWorkspace(dm, ws_spec);

            for (std::size_t draw = 0U; draw < 28U; ++draw) {
                FuzzTensorDesignInput input;
                input.row_kind_selector = static_cast<std::uint8_t>(draw % 5U);
                input.row_source_selector = static_cast<std::uint8_t>(draw + (rng() % 23ULL));
                input.explicit_output_time_key = (rng() & 1ULL) != 0ULL;

                std::size_t const num_cols = 1U + (draw % 3U);
                for (std::size_t c = 0U; c < num_cols; ++c) {
                    input.columns.push_back(drawRandomColumnSpec(rng));
                }

                DesignSpec const spec = decodeFuzzTensorDesignSpec(dm, input);
                auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
                if (!plan.has_value()) {
                    continue;
                }
                ++compiled_count;

                auto lazy = plan->buildLazy(dm);
                REQUIRE(lazy.has_value());

                if (spec.row_source.kind == RowSourceKind::DataContainer) {
                    DM_DataType const dt = dm.getType(spec.row_source.data_key);
                    if (dt == DM_DataType::Analog) {
                        ++analog_container_hits;
                    } else if (dt == DM_DataType::Tensor) {
                        ++tensor_container_hits;
                    } else {
                        ++discrete_container_hits;
                    }
                    if (spec.row_source.data_key == "hop_derived") {
                        ++derived_hop_hits;
                    }
                } else if (spec.row_source.kind == RowSourceKind::TimeFrame) {
                    ++timeframe_hits;
                } else if (spec.row_source.kind == RowSourceKind::EntityGroup) {
                    auto const desc =
                            dm.getEntityRegistry()->groupManager().getGroupDescriptor(
                                    GroupId{spec.row_source.group_id});
                    if (desc.has_value() && desc->role == GroupRole::ContainerCohort) {
                        ++cohort_group_hits;
                    } else {
                        ++element_group_hits;
                    }
                }

                for (ColumnSpec const & col: spec.columns) {
                    if (col.source_key.empty()) {
                        ++direct_row_col_hits;
                    } else {
                        ++external_source_col_hits;
                    }
                }
                if (lazy->numColumns() > spec.columns.size()) {
                    ++multi_col_block_hits;
                }

                auto const err = verifyDesignedTensorInvariants(dm, spec, *lazy);
                INFO("spec JSON: " << Neuralyzer::TensorDesign::serializeDesignSpecJson(spec));
                INFO("invariant error: " << err.value_or(""));
                REQUIRE_FALSE(err.has_value());
            }
        }
    }

    CHECK(compiled_count >= 180U);
    CHECK(discrete_container_hits > 0U);
    CHECK(analog_container_hits > 0U);
    CHECK(tensor_container_hits > 0U);
    CHECK(derived_hop_hits > 0U);
    CHECK(timeframe_hits > 0U);
    CHECK(element_group_hits > 0U);
    CHECK(cohort_group_hits > 0U);
    CHECK(direct_row_col_hits > 0U);
    CHECK(external_source_col_hits > 0U);
    CHECK(multi_col_block_hits > 0U);
}

TEST_CASE("TensorDesignFuzzFixtures negative type mismatches and degenerate row sources reject cleanly",
          "[tensor_design][fuzz_fixtures]") {
    DataManager dm;
    populateFuzzTensorDesignWorkspace(
            dm,
            FuzzTensorDesignWorkspaceSpec{
                    .rng_seed = 77ULL,
                    .extra_clock_mode = 1U,
                    .upstream_hop_mode = 0U});

    SECTION("RowSourceKind::None rejects with PipelineError") {
        FuzzTensorDesignInput const input{
                .row_kind_selector = 15U,
                .columns = {FuzzColumnPipelineSpec{}}};
        DesignSpec const spec = decodeFuzzTensorDesignSpec(dm, input);
        CHECK(spec.row_source.kind == RowSourceKind::None);
        CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, spec).has_value());
    }

    SECTION("Zero-column DesignSpec rejects with PipelineError") {
        FuzzTensorDesignInput const input{
                .row_kind_selector = 0U,
                .row_source_selector = 0U,
                .columns = {}};
        DesignSpec const spec = decodeFuzzTensorDesignSpec(dm, input);
        CHECK(spec.columns.empty());
        CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, spec).has_value());
    }

    SECTION("0-frame stub_clk TimeFrame row source rejects cleanly") {
        DesignSpec spec;
        spec.tensor_key = "empty_clock_tensor";
        spec.row_source = {.kind = RowSourceKind::TimeFrame, .time_key = "stub_clk"};
        ColumnSpec col;
        col.name = "c0";
        col.source_key = "ana_dense";
        spec.columns.push_back(std::move(col));
        CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, spec).has_value());
    }

    SECTION("Controlled allow_type_mismatch columns fail TypeChainResolver cleanly") {
        for (std::uint8_t src = 0U; src < 4U; ++src) {
            FuzzTensorDesignInput const input{
                    .row_kind_selector = 0U,
                    .row_source_selector = src,
                    .columns = {FuzzColumnPipelineSpec{.allow_type_mismatch = true}}};
            DesignSpec const spec = decodeFuzzTensorDesignSpec(dm, input);
            CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, spec).has_value());
        }
    }
}

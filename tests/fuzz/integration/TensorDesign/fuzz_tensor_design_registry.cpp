/**
 * @file fuzz_tensor_design_registry.cpp
 * @brief Coverage-guided Google `FuzzTest` suite for `TensorDesign` compilation, 3-way
 *        lazy/eager/shadow-replay parity, counterfactual cell lineage, and JSON/preset parsing.
 *
 * Thin `FuzzTest` domain adapter over `tests/shared/stochastic/TensorDesignFuzzFixtures` and
 * `tests/Entity/oracle_v2/MetamorphicLineageVerifier` exercising `CompiledTensorDesignPlan`,
 * `TensorDesignBuilder`, and `CompiledTensorDesignShadowOp` under SanitizerCoverage + ASan.
 *
 * @note Test-only fuzz target; all workspace seeding, registry-driven `DesignSpec` synthesis,
 *       and oracle logic live in shared test libraries.
 */

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "oracle_v2/MetamorphicLineageVerifier.hpp"
#include "stochastic/TensorDesignFuzzFixtures.hpp"

#include <fuzztest/fuzztest.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace Neuralyzer::TestStochastic;
using Neuralyzer::Entity::OracleV2::verifyTensorDesignMetamorphicLineage;
using Neuralyzer::TensorDesign::ColumnSpec;
using Neuralyzer::TensorDesign::CompiledTensorDesignPlan;
using Neuralyzer::TensorDesign::DesignSpec;
using Neuralyzer::TensorDesign::parseAndExpandDesignSpecJson;
using Neuralyzer::TensorDesign::populateDataManager;
using Neuralyzer::TensorDesign::RowSourceKind;
using Neuralyzer::TensorDesign::serializeDesignSpecJson;
using Neuralyzer::Transforms::V2::ElementRegistry;
using Neuralyzer::Transforms::V2::Examples::PipelineDescriptor;

[[nodiscard]] bool isDeterministicPipelineDescriptor(PipelineDescriptor const & desc) {
    auto const & reg = ElementRegistry::instance();
    return std::ranges::all_of(desc.steps, [&reg](auto const & step) {
        if (auto const * cm = reg.getContainerMetadata(step.transform_name)) {
            return cm->is_deterministic;
        }
        if (auto const * em = reg.getMetadata(step.transform_name)) {
            return em->is_deterministic;
        }
        return true;
    });
}

[[nodiscard]] bool isDeterministicDesignSpec(DesignSpec const & spec) {
    return std::ranges::all_of(spec.columns, [](ColumnSpec const & col) {
        if (col.window_pipeline.has_value() &&
            !isDeterministicPipelineDescriptor(*col.window_pipeline)) {
            return false;
        }
        return isDeterministicPipelineDescriptor(col.pipeline);
    });
}

[[nodiscard]] std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>>
collectFuzzerJsonSeeds() {
    auto seeds = collectTensorDesignJsonSeeds();

    FuzzTensorDesignWorkspaceSpec const ws{
            .rng_seed = 99ULL,
            .extra_clock_mode = 2U,
            .upstream_hop_mode = 0U};
    DataManager dm;
    populateFuzzTensorDesignWorkspace(dm, ws);

    auto const iv_keys = dm.getKeys<DigitalIntervalSeries>();
    auto const ev_keys = dm.getKeys<DigitalEventSeries>();
    auto const pt_keys = dm.getKeys<PointData>();
    if (!iv_keys.empty() && !ev_keys.empty() && !pt_keys.empty()) {
        nlohmann::json preset_doc = {
                {"tensor_key", "preset_seed_tensor"},
                {"row_source", {{"kind", "DataContainer"}, {"data_key", iv_keys.front()}}},
                {"columns",
                 nlohmann::json::array(
                         {{{"preset", "event_count"},
                           {"row_modifier", "window_around_interval_start"},
                           {"parameters",
                            {{"source_key", ev_keys.front()},
                             {"output_name", "ev_cnt"},
                             {"pre", 5},
                             {"post", 10}}}},
                          {{"preset", "point_xy"},
                           {"row_modifier", "interval_start"},
                           {"parameters",
                            {{"source_key", pt_keys.front()}, {"name_prefix", "pt"}}}},
                          {{"preset", "trial_relative_event_count"},
                           {"row_modifier", "bind_interval_start"},
                           {"parameters",
                            {{"source_key", ev_keys.front()},
                             {"output_name", "rel_cnt"},
                             {"window_start", -5.0},
                             {"window_end", 15.0}}}}})}};
        std::string const dumped = preset_doc.dump();
        if (parseAndExpandDesignSpecJson(dumped).has_value()) {
            seeds.emplace_back(dumped, ws);
        }
    }
    return seeds;
}

auto stepSpecDomain() {
    return fuzztest::StructOf<FuzzStepSpec>(
            fuzztest::Arbitrary<std::uint16_t>(),
            fuzztest::Arbitrary<bool>(),
            fuzztest::VectorOf(fuzztest::Arbitrary<double>()).WithMaxSize(8),
            fuzztest::VectorOf(fuzztest::Arbitrary<std::uint8_t>()).WithMaxSize(8));
}

auto columnPipelineSpecDomain() {
    return fuzztest::StructOf<FuzzColumnPipelineSpec>(
            fuzztest::Arbitrary<std::uint8_t>(),
            fuzztest::Arbitrary<std::uint8_t>(),
            fuzztest::Arbitrary<bool>(),
            fuzztest::Arbitrary<bool>(),
            fuzztest::Arbitrary<bool>(),
            fuzztest::VectorOf(stepSpecDomain()).WithMaxSize(2),
            fuzztest::VectorOf(stepSpecDomain()).WithMaxSize(3),
            fuzztest::Arbitrary<std::uint16_t>());
}

auto workspaceSpecDomain() {
    return fuzztest::StructOf<FuzzTensorDesignWorkspaceSpec>(
            fuzztest::Arbitrary<std::uint64_t>(),
            fuzztest::InRange<std::uint8_t>(0, 2),
            fuzztest::Arbitrary<std::uint8_t>());
}

auto tensorDesignInputDomain() {
    return fuzztest::StructOf<FuzzTensorDesignInput>(
            fuzztest::Arbitrary<std::uint8_t>(),
            fuzztest::Arbitrary<std::uint8_t>(),
            fuzztest::Arbitrary<bool>(),
            fuzztest::VectorOf(columnPipelineSpecDomain()).WithMaxSize(4));
}

void FuzzTypedTensorDesignExecution(
        FuzzTensorDesignWorkspaceSpec const & ws_spec,
        FuzzTensorDesignInput const & input) {
    DataManager dm;
    populateFuzzTensorDesignWorkspace(dm, ws_spec);

    DesignSpec const spec = decodeFuzzTensorDesignSpec(dm, input);
    bool expected_compile_rejection =
            (spec.row_source.kind == RowSourceKind::None) || spec.columns.empty();
    for (std::size_t c = 0U; c < spec.columns.size() && c < input.columns.size(); ++c) {
        if (input.columns[c].allow_type_mismatch) {
            expected_compile_rejection = true;
            break;
        }
    }

    auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
    if (expected_compile_rejection) {
        EXPECT_FALSE(plan.has_value())
                << "Expected negative DesignSpec to fail compilation with PipelineError: "
                << serializeDesignSpecJson(spec);
        return;
    }
    if (!plan.has_value()) {
        return;
    }

    auto lazy = plan->buildLazy(dm);
    if (!lazy.has_value()) {
        return;
    }

    auto const inv_err = verifyDesignedTensorInvariants(dm, spec, *lazy);
    EXPECT_FALSE(inv_err.has_value())
            << inv_err.value_or("") << "\nSpec JSON: " << serializeDesignSpecJson(spec);
    if (inv_err.has_value()) {
        return;
    }

    DesignSpec lineage_spec = spec;
    lineage_spec.tensor_key = "__fuzz_td_lineage__";
    if (!populateDataManager(dm, lineage_spec, /*materialize=*/true)) {
        return;
    }
    EntityId const tensor_id = dm.resolveDataKey(lineage_spec.tensor_key);
    ASSERT_TRUE(tensor_id.isValid());

    std::mt19937_64 lineage_rng(ws_spec.rng_seed ^ 0x9E3779B97F4A7C15ULL);
    auto const report = verifyTensorDesignMetamorphicLineage(
            dm, tensor_id, lineage_rng, /*max_sampled_rows=*/6U);
    EXPECT_TRUE(report.ok) << report.formatReport()
                           << "\nSpec JSON: " << serializeDesignSpecJson(spec);
}
FUZZ_TEST(TensorDesignRegistryFuzz, FuzzTypedTensorDesignExecution)
        .WithDomains(workspaceSpecDomain(), tensorDesignInputDomain());

void FuzzArbitraryTensorDesignJson(
        std::string const & design_json,
        FuzzTensorDesignWorkspaceSpec const & ws_spec) {
    auto const spec_opt = parseAndExpandDesignSpecJson(design_json);
    if (!spec_opt.has_value()) {
        return;
    }

    DataManager dm;
    populateFuzzTensorDesignWorkspace(dm, ws_spec);

    auto const plan = CompiledTensorDesignPlan::compile(dm, *spec_opt);
    if (!plan.has_value()) {
        return;
    }

    auto lazy = plan->buildLazy(dm);
    if (!lazy.has_value()) {
        return;
    }

    if (!isDeterministicDesignSpec(*spec_opt)) {
        auto const flat = lazy->materializeFlat();
        EXPECT_EQ(flat.size(), lazy->numRows() * lazy->numColumns());
        if (auto const eager = plan->materialize(dm); eager.has_value()) {
            EXPECT_EQ(eager->numRows(), lazy->numRows());
            EXPECT_EQ(eager->numColumns(), lazy->numColumns());
        }
        return;
    }

    auto const inv_err = verifyDesignedTensorInvariants(dm, *spec_opt, *lazy);
    EXPECT_FALSE(inv_err.has_value()) << inv_err.value_or("");
}
FUZZ_TEST(TensorDesignRegistryFuzz, FuzzArbitraryTensorDesignJson)
        .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(4096), workspaceSpecDomain())
        .WithSeeds(collectFuzzerJsonSeeds);

}// namespace

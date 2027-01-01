/**
 * @file ImputeShortGaps.test.cpp
 * @brief Unit, provenance, and pipeline integration tests for `ImputeShortGaps` and
 *        `TensorImputeShortGaps`.
 */
#include "TransformsV2/algorithms/ImputeShortGaps/ImputeShortGaps.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/algorithms/AnalogDifference/AnalogDifference.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/ParameterIO.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;
using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::Lineage::PiecewiseRunMap;

namespace {

[[nodiscard]] std::shared_ptr<TimeFrame> makeUniformClock(
        std::size_t count,// NOLINT(bugprone-easily-swappable-parameters)
        int step) {
    std::vector<int> ticks(count);
    for (std::size_t i = 0U; i < count; ++i) {
        ticks[i] = static_cast<int>(i) * step;
    }
    return std::make_shared<TimeFrame>(std::move(ticks));
}

}// namespace

TEST_CASE("ImputeShortGaps bridges short sparse ClockTicks gaps and leaves long gaps untouched",
          "[transforms][v2][impute_short_gaps]") {
    ComputeContext const ctx;
    // Uniform 10-tick clock covering frames 0..20
    auto const tf = makeUniformClock(21U, 10);

    // Observed frames: 0, 1, 3, 4 (gap of 20 ticks = 2 frames across missing frame 2),
    // then large gap to 10, 11 (gap of 60 ticks = 6 frames).
    std::vector<float> const vals = {0.0f, 10.0f, 30.0f, 40.0f, 100.0f, 110.0f};
    std::vector<TimeFrameIndex> const times = {
            TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3},
            TimeFrameIndex{4}, TimeFrameIndex{10}, TimeFrameIndex{11}};
    auto const input = std::make_shared<AnalogTimeSeries>(vals, times);
    input->setTimeFrame(tf);

    SECTION("Linear method bridges frame 2 and emits exact PiecewiseRunMap") {
        ImputeShortGapsParams params;
        params.method = TemporalImputationMethod::Linear;
        params.max_bridge_ticks = 20;// auto (0) also resolves to 2 * 10 = 20

        auto const res = imputeShortGapsWithProvenance(*input, params, ctx);
        REQUIRE(res.series != nullptr);
        REQUIRE(res.series->getNumSamples() == 7U);

        auto const out_t = res.series->getTimeSeries();
        auto const out_v = res.series->getAnalogTimeSeries();
        CHECK(out_t == std::vector<TimeFrameIndex>{
                               TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2},
                               TimeFrameIndex{3}, TimeFrameIndex{4}, TimeFrameIndex{10},
                               TimeFrameIndex{11}});
        CHECK(out_v[2] == Catch::Approx(20.0f));

        // Observed runs: dst [0..2) -> src [0..2), dst [3..7) -> src [2..6)
        REQUIRE(res.provenance_map.runCount() == 2U);
        CHECK(res.provenance_map.runs()[0].dst_start == 0U);
        CHECK(res.provenance_map.runs()[0].src_start == 0U);
        CHECK(res.provenance_map.runs()[0].count == 2U);
        CHECK(res.provenance_map.runs()[1].dst_start == 3U);
        CHECK(res.provenance_map.runs()[1].src_start == 2U);
        CHECK(res.provenance_map.runs()[1].count == 4U);

        // Simulated sample dst=2 maps to exact bracketing observations {src=1, src=2}
        std::vector<std::size_t> roots;
        res.provenance_map.mapDstToSrc(2U, roots);
        CHECK(roots == std::vector<std::size_t>{1U, 2U});
    }

    SECTION("ZeroOrderHold is strictly causal with single left-bracket outlier") {
        ImputeShortGapsParams params;
        params.method = TemporalImputationMethod::ZeroOrderHold;
        params.max_bridge_ticks = 0;// auto = 2 * nominal_step (20 ticks)

        auto const res = imputeShortGapsWithProvenance(*input, params, ctx);
        REQUIRE(res.series != nullptr);
        REQUIRE(res.series->getNumSamples() == 7U);
        CHECK(res.series->getAnalogTimeSeries()[2] == Catch::Approx(10.0f));

        std::vector<std::size_t> roots;
        res.provenance_map.mapDstToSrc(2U, roots);
        CHECK(roots == std::vector<std::size_t>{1U});
    }

    SECTION("Nearest selects closest observation in physical ClockTicks on non-uniform clock") {
        // Non-uniform ticks: frame 0=0, frame 1=10, frame 2=28 (closer to 30), frame 3=30, frame 4=40
        auto const non_unif = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 28, 30, 40});
        auto const sparse = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{0.0f, 10.0f, 30.0f, 40.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{4}});
        sparse->setTimeFrame(non_unif);

        ImputeShortGapsParams params;
        params.method = TemporalImputationMethod::Nearest;
        params.max_bridge_ticks = 25;

        auto const res = imputeShortGapsWithProvenance(*sparse, params, ctx);
        REQUIRE(res.series != nullptr);
        REQUIRE(res.series->getNumSamples() == 5U);
        // Frame 2 is at tick 28: distance 18 from left (10), distance 2 from right (30) -> picks right (30.0f)
        CHECK(res.series->getAnalogTimeSeries()[2] == Catch::Approx(30.0f));

        std::vector<std::size_t> roots;
        res.provenance_map.mapDstToSrc(2U, roots);
        CHECK(roots == std::vector<std::size_t>{2U});
    }

    SECTION("CubicSpline uses local PCHIP 4-point brackets and preserves monotonicity") {
        // Monotonic quadratic curve y = t^2 at frames {0, 1, 3, 4} -> missing frame 2 (y = 4)
        auto const quad = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{0.0f, 1.0f, 9.0f, 16.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{4}});
        quad->setTimeFrame(tf);

        ImputeShortGapsParams params;
        params.method = TemporalImputationMethod::CubicSpline;
        params.max_bridge_ticks = 25;

        auto const res = imputeShortGapsWithProvenance(*quad, params, ctx);
        REQUIRE(res.series != nullptr);
        REQUIRE(res.series->getNumSamples() == 5U);
        float const v2 = res.series->getAnalogTimeSeries()[2];
        CHECK(v2 > 1.0f);
        CHECK(v2 < 9.0f);
        CHECK(v2 == Catch::Approx(4.0f).margin(0.6f));

        // All 4 local bracketing source indices {0, 1, 2, 3} recorded as outliers for dst=2
        std::vector<std::size_t> roots;
        res.provenance_map.mapDstToSrc(2U, roots);
        CHECK(roots == std::vector<std::size_t>{0U, 1U, 2U, 3U});
    }
}

TEST_CASE("ImputeShortGaps handles dense NaN runs without altering leading/trailing or long NaN runs",
          "[transforms][v2][impute_short_gaps][nan]") {
    ComputeContext const ctx;
    float const nan_val = std::numeric_limits<float>::quiet_NaN();
    auto const tf = makeUniformClock(10U, 10);

    // Dense 10 samples:
    //   0: NaN (leading - must stay NaN)
    //   1: 10.0
    //   2: NaN (1-sample interior NaN run, span 20 ticks <= 20 -> imputed to 20.0)
    //   3: 30.0
    //   4,5,6: NaN (3-sample interior NaN run, span 40 ticks > 20 -> stays NaN)
    //   7: 70.0
    //   8: 80.0
    //   9: NaN (trailing - must stay NaN)
    std::vector<float> const vals = {
            nan_val, 10.0f, nan_val, 30.0f, nan_val, nan_val, nan_val, 70.0f, 80.0f, nan_val};
    auto const input = std::make_shared<AnalogTimeSeries>(vals, 10U);
    input->setTimeFrame(tf);

    ImputeShortGapsParams params;
    params.method = TemporalImputationMethod::Linear;
    params.max_bridge_ticks = 20;
    params.impute_nan_values = true;

    auto const res = imputeShortGapsWithProvenance(*input, params, ctx);
    REQUIRE(res.series != nullptr);
    REQUIRE(res.series->getNumSamples() == 10U);
    auto const out = res.series->getAnalogTimeSeries();

    CHECK(std::isnan(out[0]));
    CHECK(out[1] == Catch::Approx(10.0f));
    CHECK(out[2] == Catch::Approx(20.0f));
    CHECK(out[3] == Catch::Approx(30.0f));
    CHECK(std::isnan(out[4]));
    CHECK(std::isnan(out[5]));
    CHECK(std::isnan(out[6]));
    CHECK(out[7] == Catch::Approx(70.0f));
    CHECK(out[8] == Catch::Approx(80.0f));
    CHECK(std::isnan(out[9]));

    // Only dst=2 is in outliers(), mapped to {1, 3}
    std::vector<std::size_t> roots;
    res.provenance_map.mapDstToSrc(2U, roots);
    CHECK(roots == std::vector<std::size_t>{1U, 3U});
    CHECK(res.provenance_map.outlierCount() == 2U);

    // With impute_nan_values = false, dst=2 remains NaN with zero outliers
    params.impute_nan_values = false;
    auto const res_no_nan = imputeShortGapsWithProvenance(*input, params, ctx);
    REQUIRE(res_no_nan.series != nullptr);
    CHECK(std::isnan(res_no_nan.series->getAnalogTimeSeries()[2]));
    CHECK(res_no_nan.provenance_map.outlierCount() == 0U);
}

TEST_CASE("ImputeShortGaps commits PiecewiseRunMap into EntityRegistry and composes with AnalogDifference",
          "[transforms][v2][impute_short_gaps][lineage]") {
    DataManager dm;
    commands::CommandGuard const guard;
    auto const tf = makeUniformClock(10U, 10);
    dm.removeTime(TimeKey("time"));
    dm.setTime(TimeKey("time"), tf);

    // Observed at frames {0, 1, 3, 4} -> missing frame 2
    auto const raw = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{0.0f, 10.0f, 30.0f, 40.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{4}});
    raw->setTimeFrame(tf);
    auto const src_w = dm.writeData("raw_sig", raw, TimeKey("time"), ContainerWriteOptions{});
    REQUIRE(src_w.status == ContainerWriteStatus::Success);

    // 1. Standalone ImputeShortGaps via TransformPipeline
    TransformPipeline impute_pipe;
    impute_pipe.addStep(
            "ImputeShortGaps",
            ImputeShortGapsParams{.method = TemporalImputationMethod::Linear, .max_bridge_ticks = 20});

    PipelineExecutionProvenance prov;
    auto const out_var_res = executePipelineWithProvenance(DataTypeVariant{raw}, impute_pipe, prov);
    REQUIRE(out_var_res.has_value());
    auto const & out_var = *out_var_res;
    auto const * pm = std::get_if<PiecewiseRunMap>(&prov.mapping);
    REQUIRE(pm != nullptr);
    CHECK(pm->outlierCount() == 2U);

    auto const imp_w = dm.writeData(
            "imp_sig",
            out_var,
            TimeKey("time"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(imp_w.status == ContainerWriteStatus::Success);
    std::vector<OpInputEdge> const in_edges{OpInputEdge{
            .source = snapshotHostedContainerVersion(dm, "raw_sig"),
            .kind = OpInputKind::DataContainer,
            .input_slot_idx = 0U}};
    REQUIRE(commitHostedPipelineOpNode(dm, "imp_sig", in_edges, prov, 0U) != 0U);

    // EntityRegistry::resolveElementToRoots resolves simulated dst=2 to {src=1, src=2}
    auto const * reg = dm.entityRegistry();
    auto const imp_vid = reg->versionedId(imp_w.container_id);
    auto const roots_imputed = reg->resolveElementToRoots(imp_vid, 2U);
    REQUIRE(roots_imputed.size() == 2U);
    CHECK(roots_imputed[0].second == 1U);
    CHECK(roots_imputed[1].second == 2U);

    auto const roots_observed = reg->resolveElementToRoots(imp_vid, 3U);
    REQUIRE(roots_observed.size() == 1U);
    CHECK(roots_observed[0].second == 2U);

    // 2. Chained ImputeShortGaps -> AnalogDifference produces continuous slope 1.0/tick everywhere
    TransformPipeline chain;
    chain.addStep(
            "ImputeShortGaps",
            ImputeShortGapsParams{.method = TemporalImputationMethod::Linear, .max_bridge_ticks = 20});
    chain.addStep(
            "AnalogDifference",
            AnalogDifferenceParams{
                    .method = DifferenceMethod::Central,
                    .window = 1,
                    .edge_policy = DifferenceEdgePolicy::Clamp});

    PipelineExecutionProvenance chain_prov;
    auto const diff_var_res = executePipelineWithProvenance(DataTypeVariant{raw}, chain, chain_prov);
    REQUIRE(diff_var_res.has_value());
    auto const diff_series = std::get<std::shared_ptr<AnalogTimeSeries>>(*diff_var_res);
    REQUIRE(diff_series != nullptr);
    REQUIRE(diff_series->getNumSamples() == 5U);
    for (float const slope: diff_series->getAnalogTimeSeries()) {
        CHECK(slope == Catch::Approx(1.0f));
    }
    REQUIRE(std::holds_alternative<PiecewiseRunMap>(chain_prov.mapping));
}

TEST_CASE("TensorImputeShortGaps handles mixed dense/NaN TensorData columns and sparse time rows",
          "[transforms][v2][impute_short_gaps][tensor]") {
    ComputeContext const ctx;
    float const nan_val = std::numeric_limits<float>::quiet_NaN();
    auto const tf = makeUniformClock(10U, 10);

    SECTION("Mixed dense column + NaN-run column (TensorDesign alignment shape)") {
        // 5 rows (t = 0..4), 2 columns:
        //   col 0 (dense LFP):     [1, 2, 3, 4, 5]
        //   col 1 (sparse whisker): [10, NaN, 30, 40, 50]
        std::vector<float> const flat = {
                1.0f, 10.0f,
                2.0f, nan_val,
                3.0f, 30.0f,
                4.0f, 40.0f,
                5.0f, 50.0f};
        auto const ts = TimeIndexStorageFactory::createDenseFromZero(5U);
        auto const tensor = std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(flat, 5U, 2U, ts, tf, {"lfp", "whisker"}));
        tensor->setTimeFrame(tf);

        ImputeShortGapsParams params;
        params.method = TemporalImputationMethod::Linear;
        params.max_bridge_ticks = 20;

        auto const res = tensorImputeShortGapsWithProvenance(*tensor, params, ctx);
        REQUIRE(res.tensor != nullptr);
        REQUIRE(res.tensor->numRows() == 5U);
        REQUIRE(res.tensor->numColumns() == 2U);
        CHECK(res.tensor->at(std::array<std::size_t, 2>{1U, 0U}) == Catch::Approx(2.0f));
        CHECK(res.tensor->at(std::array<std::size_t, 2>{1U, 1U}) == Catch::Approx(20.0f));

        // Row 1 had col 0 observed (src=1) and col 1 imputed from {src=0, src=2} -> ancestors {0, 1, 2}
        std::vector<std::size_t> roots;
        res.provenance_map.mapDstToSrc(1U, roots);
        CHECK(roots == std::vector<std::size_t>{0U, 1U, 2U});
    }

    SECTION("Sparse TimeFrameIndex TensorData inserts missing frame row across columns") {
        // Rows at frames {0, 1, 3, 4}, 2 columns
        std::vector<float> const flat = {
                0.0f, 100.0f,
                10.0f, 110.0f,
                30.0f, 130.0f,
                40.0f, 140.0f};
        auto const ts = TimeIndexStorageFactory::createFromTimeIndices(
                {TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{4}});
        auto const tensor = std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(flat, 4U, 2U, ts, tf, {"c0", "c1"}));
        tensor->setTimeFrame(tf);

        ImputeShortGapsParams params;
        params.method = TemporalImputationMethod::Linear;
        params.max_bridge_ticks = 20;

        auto const res = tensorImputeShortGapsWithProvenance(*tensor, params, ctx);
        REQUIRE(res.tensor != nullptr);
        REQUIRE(res.tensor->numRows() == 5U);
        CHECK(res.tensor->at(std::array<std::size_t, 2>{2U, 0U}) == Catch::Approx(20.0f));
        CHECK(res.tensor->at(std::array<std::size_t, 2>{2U, 1U}) == Catch::Approx(120.0f));

        std::vector<std::size_t> roots;
        res.provenance_map.mapDstToSrc(2U, roots);
        CHECK(roots == std::vector<std::size_t>{1U, 2U});
    }

    SECTION("ParameterSchema UI annotations and JSON validation") {
        auto const * schema = ElementRegistry::instance().getParameterSchema("ImputeShortGaps");
        REQUIRE(schema != nullptr);
        auto const * method_f = schema->field("method");
        REQUIRE(method_f != nullptr);
        CHECK(method_f->display_name == "Imputation Method");

        auto const * max_f = schema->field("max_bridge_ticks");
        REQUIRE(max_f != nullptr);
        CHECK(max_f->display_name == "Max Bridge (ClockTicks)");

        REQUIRE_FALSE(loadParametersFromJson<ImputeShortGapsParams>(R"({"max_bridge_ticks": -5})"));
        auto const parsed = loadParametersFromJson<ImputeShortGapsParams>(
                R"({"method": "CubicSpline", "max_bridge_ticks": 30, "impute_nan_values": false})");
        REQUIRE(parsed);
        CHECK(parsed.value().method == TemporalImputationMethod::CubicSpline);
        CHECK(parsed.value().max_bridge_ticks.value() == 30);
        CHECK_FALSE(parsed.value().impute_nan_values);
    }

    SECTION("Pipeline provenance promotes WindowStencil to GlobalMomentCoupling on RowType::Ordinal") {
        TransformPipeline pipe;
        pipe.addStep(
                "TensorImputeShortGaps",
                ImputeShortGapsParams{
                        .method = TemporalImputationMethod::ZeroOrderHold,
                        .max_bridge_ticks = 4,
                        .impute_nan_values = true});

        // 1. TimeFrameIndex input keeps bounded physical ClockTicks WindowStencil
        std::vector<float> const flat = {1.0f, nan_val, 3.0f, 4.0f};
        auto const ts = TimeIndexStorageFactory::createDenseFromZero(4U);
        auto const timed_tensor = std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(flat, 4U, 1U, ts, tf, {"c0"}));
        timed_tensor->setTimeFrame(tf);

        PipelineExecutionProvenance timed_prov;
        auto const timed_out =
                executePipelineWithProvenance(DataTypeVariant{timed_tensor}, pipe, timed_prov, ctx);
        REQUIRE(timed_out.has_value());
        CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::WindowStencil>(timed_prov.stencil));

        // 2. Ordinal input promotes WindowStencil to GlobalMomentCoupling because ordinal
        //    row-index spacing has no upper bound in upstream physical ClockTicks
        auto const ord_tensor = std::make_shared<TensorData>(
                TensorData::createOrdinal2D(flat, 4U, 1U, {"c0"}));
        PipelineExecutionProvenance ord_prov;
        auto const ord_out =
                executePipelineWithProvenance(DataTypeVariant{ord_tensor}, pipe, ord_prov, ctx);
        REQUIRE(ord_out.has_value());
        CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::GlobalMomentCoupling>(
                ord_prov.stencil));
    }
}

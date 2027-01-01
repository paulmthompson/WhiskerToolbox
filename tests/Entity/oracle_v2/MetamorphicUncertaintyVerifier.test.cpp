/**
 * @file MetamorphicUncertaintyVerifier.test.cpp
 * @brief Catch2 verification suite for Laws U1-U4 across single- and multi-clock shadow-DAG subgraphs.
 */

#include "oracle_v2/MetamorphicUncertaintyVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/EntityInvariantChecker.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "oracle_v2/CommandFuzzCatalog.hpp"
#include "oracle_v2/ScratchPipelineSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <cmath>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

void dispatchCommandJson(
        DataManager & dm,
        std::string const & cmd_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & raw_json) {
    auto parsed = rfl::json::read<rfl::Generic>(raw_json);
    REQUIRE(parsed);
    commands::CommandSequenceDescriptor seq;
    seq.commands.push_back(commands::CommandDescriptor{
            .command_name = cmd_name,
            .parameters = std::move(parsed.value())});
    commands::CommandContext ctx;
    ctx.data_manager = std::shared_ptr<DataManager>(&dm, [](DataManager *) {});
    auto const res = commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
    INFO("Command " << cmd_name << " error: " << res.result.error_message);
    REQUIRE(res.result.success);
}

}// namespace

TEST_CASE("ShadowOracle - Laws U1-U3 on multi-clock 3-keypoint BuildTensorDesign -> TensorThreePointAngle & TensorCAR subgraphs",
          "[entity][oracle_v2][uncertainty][laws_u1_u3]") {
    using Neuralyzer::Entity::OracleV2::registerAllEnrolledCommandLibraries;
    using Neuralyzer::Entity::OracleV2::verifySubgraphUncertaintyLaws;

    registerAllEnrolledCommandLibraries();

    DataManager dm;
    {
        commands::CommandGuard const seed_guard;
        // Two heterogeneous clocks: cam_slow (10 ticks/frame) and cam_fast (5 ticks/frame)
        auto const tf_slow =
                std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50});
        auto const tf_fast = std::make_shared<TimeFrame>(
                std::vector<int>{0, 5, 10, 15, 20, 25, 30, 35, 40, 45, 50});
        REQUIRE(dm.setTime(TimeKey("cam_slow"), tf_slow, /*overwrite=*/true));
        REQUIRE(dm.setTime(TimeKey("cam_fast"), tf_fast, /*overwrite=*/true));

        auto kp1_b = PointData::builder();
        auto kp2_b = PointData::builder();
        auto kp3_b = PointData::builder();

        std::vector<double> const angles_deg{35.0, 55.0, 75.0, 95.0, 120.0, 140.0};
        float const vx = 100.0f;
        float const vy = 100.0f;
        float const lever = 50.0f;

        for (std::size_t i = 0U; i < angles_deg.size(); ++i) {
            double const rad = angles_deg[i] * (std::numbers::pi / 180.0);
            kp1_b.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{vx + lever, vy});
            kp3_b.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    Point2D<float>{
                            vx + static_cast<float>(lever * std::cos(rad)),
                            vy + static_cast<float>(lever * std::sin(rad))});
        }
        // Populate kp2 on the 2x faster clock across all 11 ticks
        for (std::size_t j = 0U; j <= 10U; ++j) {
            kp2_b.append(
                    TimeFrameIndex{static_cast<std::int64_t>(j)},
                    Point2D<float>{vx, vy});
        }

        dm.setData("kp1", std::move(kp1_b).build(tf_slow), TimeKey("cam_slow"));
        dm.setData("kp2", std::move(kp2_b).build(tf_fast), TimeKey("cam_fast"));
        dm.setData("kp3", std::move(kp3_b).build(tf_slow), TimeKey("cam_slow"));
    }

    std::string const build_kp_design = R"({
        "output_key": "keypoints_table",
        "materialize": true,
        "inline_design": {
            "row_source": {"kind": "TimeFrame", "time_key": "cam_slow"},
            "columns": [
                {"name": "kp1_x", "source_key": "kp1", "pipeline": {"steps": [{"step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "X", "reduction": "First"}}]}},
                {"name": "kp1_y", "source_key": "kp1", "pipeline": {"steps": [{"step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "Y", "reduction": "First"}}]}},
                {"name": "kp2_x", "source_key": "kp2", "pipeline": {"steps": [{"step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "X", "reduction": "First"}}]}},
                {"name": "kp2_y", "source_key": "kp2", "pipeline": {"steps": [{"step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "Y", "reduction": "First"}}]}},
                {"name": "kp3_x", "source_key": "kp3", "pipeline": {"steps": [{"step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "X", "reduction": "First"}}]}},
                {"name": "kp3_y", "source_key": "kp3", "pipeline": {"steps": [{"step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "Y", "reduction": "First"}}]}}
            ]
        }
    })";
    dispatchCommandJson(dm, "BuildTensorDesign", build_kp_design);

    // Target A: 2-hop multi-clock nonlinear AnalogTimeSeries ("joint_angle")
    std::string const angle_pipe = R"({
        "input_key": "keypoints_table",
        "output_key": "joint_angle",
        "inline_pipeline": {
            "steps": [{
                "step_id": "angle",
                "transform_name": "TensorThreePointAngle",
                "parameters": {
                    "x1_column": "kp1_x", "y1_column": "kp1_y",
                    "x2_column": "kp2_x", "y2_column": "kp2_y",
                    "x3_column": "kp3_x", "y3_column": "kp3_y",
                    "signed_angle": false
                }
            }]
        }
    })";
    dispatchCommandJson(dm, "RunTransformsV2Pipeline", angle_pipe);

    // Target B: 2-hop multi-clock linear 2D TensorData ("keypoints_car")
    std::string const car_pipe = R"({
        "input_key": "keypoints_table",
        "output_key": "keypoints_car",
        "inline_pipeline": {
            "steps": [{"step_id": "car", "transform_name": "TensorCAR"}]
        }
    })";
    dispatchCommandJson(dm, "RunTransformsV2Pipeline", car_pipe);

    std::vector<EntityId> const roots{
            dm.resolveDataKey("kp1"),
            dm.resolveDataKey("kp2"),
            dm.resolveDataKey("kp3")};

    std::mt19937_64 rng(0x554E'435F'5531'3301ULL);// NOLINT(cert-msc51-cpp)

    auto const rep_angle =
            verifySubgraphUncertaintyLaws(dm, dm.resolveDataKey("joint_angle"), roots, rng);
    INFO(rep_angle.formatReport());
    REQUIRE(rep_angle.ok);
    CHECK(rep_angle.law_u1_zero_noise_checks == 1U);
    CHECK(rep_angle.law_u2_rename_bystander_checks == 1U);
    CHECK(rep_angle.law_u3_delta_mc_convergence_checks == 2U);
    CHECK(rep_angle.law_u4_non_pointwise_guard_checks == 0U);

    auto const rep_car =
            verifySubgraphUncertaintyLaws(dm, dm.resolveDataKey("keypoints_car"), roots, rng);
    INFO(rep_car.formatReport());
    REQUIRE(rep_car.ok);
    CHECK(rep_car.law_u3_delta_mc_convergence_checks == 2U);

    // Target C: PointData RowSourceKind::DataContainer (`RowType::EntityId`) + EntityTimestamp -> SampleAtTick column
    // (regression gate ensuring counterfactual PointData perturbations preserve 1:1 element EntityIds)
    std::string const entity_row_design = R"({
        "output_key": "kp1_entity_rows_td",
        "materialize": true,
        "inline_design": {
            "row_source": {"kind": "DataContainer", "data_key": "kp1"},
            "columns": [
                {"name": "angle_at_kp1", "pipeline": {"steps": [
                    {"step_id": "ts", "transform_name": "EntityTimestamp"},
                    {"step_id": "s", "transform_name": "SampleAtTick", "parameters": {"source_key": "joint_angle"}}
                ]}},
                {"name": "x", "pipeline": {"steps": [{"step_id": "px", "transform_name": "PointCoordinate", "parameters": {"coordinate": "X"}}]}},
                {"name": "y", "pipeline": {"steps": [{"step_id": "py", "transform_name": "PointCoordinate", "parameters": {"coordinate": "Y"}}]}}
            ]
        }
    })";
    dispatchCommandJson(dm, "BuildTensorDesign", entity_row_design);

    std::vector<EntityId> const kp1_only{dm.resolveDataKey("kp1")};
    auto const rep_entity_rows = verifySubgraphUncertaintyLaws(
            dm, dm.resolveDataKey("kp1_entity_rows_td"), kp1_only, rng);
    INFO(rep_entity_rows.formatReport());
    REQUIRE(rep_entity_rows.ok);
    CHECK(rep_entity_rows.law_u3_delta_mc_convergence_checks == 2U);

    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(dm).ok());
}

TEST_CASE("ShadowOracle - Laws U1, U2, & U4 non-pointwise CouplingStencil guard across WindowStencil, IntervalWindowCoupling, & GlobalMomentCoupling",
          "[entity][oracle_v2][uncertainty][law_u4]") {
    using Neuralyzer::Entity::OracleV2::registerAllEnrolledCommandLibraries;
    using Neuralyzer::Entity::OracleV2::verifySubgraphUncertaintyLaws;

    registerAllEnrolledCommandLibraries();

    DataManager dm;
    {
        commands::CommandGuard const seed_guard;
        auto const tf = std::make_shared<TimeFrame>(
                std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70, 80, 90});
        REQUIRE(dm.setTime(TimeKey("time"), tf, /*overwrite=*/true));

        auto sig_a = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0f, 2.5f, 4.0f, 3.0f, 6.5f, 8.0f, 5.5f, 9.0f, 11.0f, 10.0f},
                std::size_t{10U});
        auto sig_b = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{2.0f, 1.0f, 3.5f, 5.0f, 4.0f, 7.0f, 6.0f, 8.5f, 7.5f, 12.0f},
                std::size_t{10U});
        dm.setData("sig_a", sig_a, TimeKey("time"));
        dm.setData("sig_b", sig_b, TimeKey("time"));

        auto trials = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{3}},
                TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{8}}});
        dm.setData("trials", trials, TimeKey("time"));
    }

    // 1. WindowStencil (past/future > 0): AnalogDifference
    dispatchCommandJson(
            dm,
            "RunTransformsV2Pipeline",
            R"({"input_key":"sig_a","output_key":"sig_diff","inline_pipeline":{"steps":[{"step_id":"diff","transform_name":"AnalogDifference"}]}})");

    // 2. GlobalMomentCoupling: ZScoreNormalizeV2 with pre_reductions (MeanValueRaw + StdValueRaw)
    dispatchCommandJson(
            dm,
            "RunTransformsV2Pipeline",
            R"({
                "input_key": "sig_a",
                "output_key": "sig_zscore",
                "inline_pipeline": {
                    "pre_reductions": [
                        {"reduction_name": "MeanValueRaw", "output_key": "mu"},
                        {"reduction_name": "StdValueRaw", "output_key": "sigma"}
                    ],
                    "steps": [{
                        "step_id": "z",
                        "transform_name": "ZScoreNormalizeV2",
                        "param_bindings": {"mean": "mu", "std_dev": "sigma"}
                    }]
                }
            })");

    // 3. IntervalWindowCoupling: BuildTensorDesign gathering AnalogTimeSeries over DigitalIntervalSeries rows with MeanValue
    dispatchCommandJson(
            dm,
            "BuildTensorDesign",
            R"({
                "output_key": "trial_mean_td",
                "materialize": true,
                "inline_design": {
                    "row_source": {"kind": "DataContainer", "data_key": "trials"},
                    "columns": [{
                        "name": "mean_sig_a",
                        "source_key": "sig_a",
                        "pipeline": {
                            "range_reduction": {"reduction_name": "MeanValue"}
                        }
                    }, {
                        "name": "mean_sig_b",
                        "source_key": "sig_b",
                        "pipeline": {
                            "range_reduction": {"reduction_name": "MeanValue"}
                        }
                    }]
                }
            })");

    // 4. Multi-hop GlobalMomentCoupling on 2D TensorData: BuildTensorDesign -> TensorCentralDifference
    dispatchCommandJson(
            dm,
            "BuildTensorDesign",
            R"({
                "output_key": "two_chan_td",
                "materialize": true,
                "inline_design": {
                    "row_source": {"kind": "TimeFrame", "time_key": "time"},
                    "columns": [
                        {"name": "ch0", "source_key": "sig_a"},
                        {"name": "ch1", "source_key": "sig_b"}
                    ]
                }
            })");
    dispatchCommandJson(
            dm,
            "RunTransformsV2Pipeline",
            R"({"input_key":"two_chan_td","output_key":"two_chan_cdiff","inline_pipeline":{"steps":[{"step_id":"cdiff","transform_name":"TensorCentralDifference"}]}})");

    std::mt19937_64 rng(0x554E'435F'5534'0002ULL);// NOLINT(cert-msc51-cpp)
    EntityId const sig_a_id = dm.resolveDataKey("sig_a");
    EntityId const sig_b_id = dm.resolveDataKey("sig_b");
    std::vector<EntityId> const single_root{sig_a_id};
    std::vector<EntityId> const dual_roots{sig_a_id, sig_b_id};

    for (char const * target_key: {"sig_diff", "sig_zscore"}) {
        INFO("Verifying Laws U1, U2, & U4 on " << target_key);
        auto const rep =
                verifySubgraphUncertaintyLaws(dm, dm.resolveDataKey(target_key), single_root, rng);
        INFO(rep.formatReport());
        REQUIRE(rep.ok);
        CHECK(rep.law_u1_zero_noise_checks == 1U);
        CHECK(rep.law_u2_rename_bystander_checks == 1U);
        CHECK(rep.law_u4_non_pointwise_guard_checks == 1U);
    }

    for (char const * target_key: {"trial_mean_td", "two_chan_cdiff"}) {
        INFO("Verifying Laws U1, U2, & U4 on multi-input " << target_key);
        auto const rep =
                verifySubgraphUncertaintyLaws(dm, dm.resolveDataKey(target_key), dual_roots, rng);
        INFO(rep.formatReport());
        REQUIRE(rep.ok);
        CHECK(rep.law_u1_zero_noise_checks == 1U);
        CHECK(rep.law_u2_rename_bystander_checks == 1U);
        CHECK(rep.law_u4_non_pointwise_guard_checks == 1U);
    }

    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(dm).ok());
}

TEST_CASE("ShadowOracle - Randomized multi-seed BuildTensorDesign + TransformsV2 subgraph uncertainty verification",
          "[entity][oracle_v2][uncertainty][fuzz]") {
    using Neuralyzer::Entity::OracleV2::registerAllEnrolledCommandLibraries;
    using Neuralyzer::Entity::OracleV2::synthesizeBuildTensorDesignCommandJson;
    using Neuralyzer::Entity::OracleV2::UncertaintyLawCheckOptions;
    using Neuralyzer::Entity::OracleV2::verifySubgraphUncertaintyLaws;
    using Neuralyzer::TestStochastic::HostedDataSlot;
    using Neuralyzer::TestStochastic::ScratchArtifactPool;
    using Neuralyzer::TestStochastic::seedAllWorkspaceFamilies;

    registerAllEnrolledCommandLibraries();

    ScratchArtifactPool scratch("metamorphic_unc_fuzz", /*seed_baseline=*/false);
    std::size_t verified_subgraphs = 0U;

    for (std::uint64_t seed = 1ULL; seed <= 32ULL; ++seed) {
        std::mt19937_64 rng(0x5344'554E'0000'0000ULL + seed);
        std::uint64_t serial = 1ULL;

        auto dm = std::make_shared<DataManager>();
        {
            commands::CommandGuard const seed_guard;
            std::vector<HostedDataSlot> slots;
            (void) seedAllWorkspaceFamilies(*dm, rng, serial, slots);
        }

        commands::CommandContext ctx;
        ctx.data_manager = dm;

        std::string const raw_td = synthesizeBuildTensorDesignCommandJson(
                *dm, scratch, rng, serial, /*negative_fault_probability=*/0.0);
        auto parsed = rfl::json::read<rfl::Generic>(raw_td);
        REQUIRE(parsed);
        commands::CommandSequenceDescriptor seq;
        seq.commands.push_back(commands::CommandDescriptor{
                .command_name = "BuildTensorDesign",
                .parameters = std::move(parsed.value())});
        auto const res = commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
        if (!res.result.success || res.result.affected_keys.empty()) {
            continue;
        }

        EntityId const target_id = dm->resolveDataKey(res.result.affected_keys.front());
        auto const target_td = dm->getData<TensorData>(target_id);
        EntityRegistry const * reg = dm->getEntityRegistry();
        if (target_td == nullptr || target_td->ndim() != 2U || target_td->numRows() == 0U ||
            target_td->numColumns() == 0U || reg == nullptr) {
            continue;
        }

        auto const prod = reg->findProducerOp(
                VersionedEntityId{.id = target_id, .version = 0U});
        if (!prod.has_value()) {
            continue;
        }

        std::vector<EntityId> perturbable_roots;
        for (auto const & in_edge: prod->inputs) {
            if (in_edge.kind != Neuralyzer::Entity::Lineage::OpInputKind::DataContainer) {
                continue;
            }
            EntityId const cid = in_edge.source.id;
            DM_DataType const dt = dm->getType(cid);
            bool ok_root = false;
            if (dt == DM_DataType::Points) {
                auto const p = dm->getData<PointData>(cid);
                ok_root = (p != nullptr && p->getTotalEntryCount() > 0U);
            } else if (dt == DM_DataType::Analog) {
                auto const a = dm->getData<AnalogTimeSeries>(cid);
                ok_root = (a != nullptr && a->getNumSamples() > 0U);
            } else if (dt == DM_DataType::Tensor) {
                auto const t = dm->getData<TensorData>(cid);
                ok_root = (t != nullptr && t->ndim() == 2U && t->numRows() > 0U &&
                           t->numColumns() > 0U);
            }
            if (ok_root && std::ranges::find(perturbable_roots, cid) == perturbable_roots.end()) {
                perturbable_roots.push_back(cid);
            }
        }
        if (perturbable_roots.empty()) {
            continue;
        }

        // Lazy (`materialize == false`) designs defer column evaluation past BuildTensorDesign;
        // confirm the nominal unperturbed DAG evaluates cleanly before auditing metamorphic laws.
        auto const probe_dag = Neuralyzer::Diagnostics::CompiledShadowDag::compile(
                *dm, VersionedEntityId{.id = target_id, .version = 0U}, perturbable_roots);
        if (!probe_dag.has_value()) {
            continue;
        }
        OverlayPayloadProvider nominal_probe(dm.get());
        if (!probe_dag->evaluateOnce(nominal_probe).has_value()) {
            continue;
        }

        // Arbitrary synthesized TensorDesign pipelines can include threshold/quantile/count steps,
        // so check Laws U1, U2, and (when temporal/window/global) Law U4 across all synthesized designs!
        UncertaintyLawCheckOptions opts;
        opts.zero_noise_draws = 6U;
        opts.check_law_u3_convergence = false;

        auto const rep = verifySubgraphUncertaintyLaws(*dm, target_id, perturbable_roots, rng, opts);
        INFO("Seed=" << seed << "\n"
                     << rep.formatReport());
        REQUIRE(rep.ok);
        REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
        ++verified_subgraphs;
    }

    CHECK(verified_subgraphs >= 8U);
}

TEST_CASE("ShadowOracle Uncertainty - Law U1 rejects NaN standard error when nominal is finite",
          "[Entity][ShadowOracle][Uncertainty][Metamorphic]") {
    using Neuralyzer::Diagnostics::EnsembleTensor;
    using Neuralyzer::Diagnostics::PropagatedUncertainty;
    using Neuralyzer::Entity::OracleV2::auditZeroNoiseUncertaintySummaries;

    // K = 1 draw matches nominal exactly for bounds, while sample standard error is NaN (0 / (K - 1)).
    // Law U1 must reject non-finite SE on finite nominal rows rather than vacuously passing.
    auto nominal = std::make_shared<TensorData>(
            TensorData::createOrdinal2D(std::vector<float>{2.0f, 3.0f}, 2U, 1U, {"f0"}));
    auto draws_1 = std::make_shared<TensorData>(TensorData::createND(
            std::vector<float>{2.0f, 3.0f},
            std::vector<AxisDescriptor>{
                    AxisDescriptor{.name = "draw", .size = 1U},
                    AxisDescriptor{.name = "row", .size = 2U},
                    AxisDescriptor{.name = "feature", .size = 1U}}));
    PropagatedUncertainty const nan_se_unc{EnsembleTensor{
            .draws = draws_1,
            .nominal = nominal,
            .n_degenerate_draws = 0U}};

    auto const bad_rep = auditZeroNoiseUncertaintySummaries(
            nan_se_unc, /*expect_bias_available=*/true, "MonteCarlo(K=1)");
    CHECK_FALSE(bad_rep.ok);
    REQUIRE_FALSE(bad_rep.violations.empty());
    CHECK(bad_rep.violations.front().find("zero-noise SE") != std::string::npos);

    // K = 2 identical finite draws satisfy Law U1 cleanly.
    auto draws_2 = std::make_shared<TensorData>(TensorData::createND(
            std::vector<float>{2.0f, 3.0f, 2.0f, 3.0f},
            std::vector<AxisDescriptor>{
                    AxisDescriptor{.name = "draw", .size = 2U},
                    AxisDescriptor{.name = "row", .size = 2U},
                    AxisDescriptor{.name = "feature", .size = 1U}}));
    PropagatedUncertainty const ok_unc{EnsembleTensor{
            .draws = draws_2,
            .nominal = nominal,
            .n_degenerate_draws = 0U}};
    auto const ok_rep = auditZeroNoiseUncertaintySummaries(
            ok_unc, /*expect_bias_available=*/true, "MonteCarlo(K=2)");
    INFO(ok_rep.formatReport());
    CHECK(ok_rep.ok);
}

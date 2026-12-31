/**
 * @file DeltaIntervalPropagator.test.cpp
 * @brief Unit and Gate 5b integration tests for CoordinateShiftPerturbation and DeltaIntervalPropagator.
 */

#include "Diagnostics/Propagation/DeltaIntervalPropagator.hpp"
#include "Diagnostics/Consumers/UncertaintyConsumers.hpp"
#include "Diagnostics/Perturbations/CoordinateShiftPerturbation.hpp"
#include "Diagnostics/Propagation/MonteCarloPropagator.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/io/PipelineLibrary.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

using namespace Neuralyzer::Diagnostics;
using Catch::Matchers::WithinAbs;

namespace {

template<typename T>
[[nodiscard]] T requireExpected(std::expected<T, std::string> res) {
    INFO("Unexpected error: " << (res.has_value() ? std::string{} : res.error()));
    REQUIRE(res.has_value());
    return std::move(res.value());
}

template<typename T>
[[nodiscard]] T requireOptional(std::optional<T> opt) {
    REQUIRE(opt.has_value());
    if (opt.has_value()) {
        return std::move(opt.value());
    }
    return T{};
}

struct KeypointAngleFixture {
    std::shared_ptr<DataManager> dm;
    EntityId kp1_id{0};
    EntityId kp2_id{0};
    EntityId kp3_id{0};
    EntityId angle_id{0};
};

[[nodiscard]] KeypointAngleFixture buildKeypointAnglePipeline(
        std::vector<double> const & angles_deg,
        double lever_px = 40.0) {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    Neuralyzer::Transforms::V2::register_transformsv2_commands();

    auto dm = std::make_shared<DataManager>();
    std::vector<int> frame_times;
    frame_times.reserve(angles_deg.size());
    for (std::size_t i = 0; i < angles_deg.size(); ++i) {
        frame_times.push_back(static_cast<int>(i * 10));
    }
    auto const tf = std::make_shared<TimeFrame>(frame_times);
    REQUIRE(dm->setTime(TimeKey("cam"), tf, true));

    auto kp1_b = PointData::builder();
    auto kp2_b = PointData::builder();
    auto kp3_b = PointData::builder();

    for (std::size_t t = 0; t < angles_deg.size(); ++t) {
        double const rad = angles_deg[t] * (std::numbers::pi / 180.0);
        float const vx = 100.0f;
        float const vy = 100.0f;
        kp1_b.append(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{vx + static_cast<float>(lever_px), vy});
        kp2_b.append(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{vx, vy});
        kp3_b.append(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{
                        vx + static_cast<float>(lever_px * std::cos(rad)),
                        vy + static_cast<float>(lever_px * std::sin(rad))});
    }

    dm->setData<PointData>("kp1", std::move(kp1_b).build(tf), TimeKey("cam"));
    dm->setData<PointData>("kp2", std::move(kp2_b).build(tf), TimeKey("cam"));
    dm->setData<PointData>("kp3", std::move(kp3_b).build(tf), TimeKey("cam"));

    nlohmann::json const x_pipe = {
            {"steps", nlohmann::json::array({{
                              {"step_id", "x"},
                              {"transform_name", "PointCoordinateReduction"},
                              {"parameters", {{"coordinate", "X"}, {"reduction", "First"}}},
                      }})}};
    nlohmann::json const y_pipe = {
            {"steps", nlohmann::json::array({{
                              {"step_id", "y"},
                              {"transform_name", "PointCoordinateReduction"},
                              {"parameters", {{"coordinate", "Y"}, {"reduction", "First"}}},
                      }})}};
    nlohmann::json const design = {
            {"row_source", {{"kind", "TimeFrame"}, {"time_key", "cam"}}},
            {"columns", nlohmann::json::array({
                                {{"name", "kp1_x"}, {"source_key", "kp1"}, {"pipeline", x_pipe}},
                                {{"name", "kp1_y"}, {"source_key", "kp1"}, {"pipeline", y_pipe}},
                                {{"name", "kp2_x"}, {"source_key", "kp2"}, {"pipeline", x_pipe}},
                                {{"name", "kp2_y"}, {"source_key", "kp2"}, {"pipeline", y_pipe}},
                                {{"name", "kp3_x"}, {"source_key", "kp3"}, {"pipeline", x_pipe}},
                                {{"name", "kp3_y"}, {"source_key", "kp3"}, {"pipeline", y_pipe}},
                        })},
    };

    commands::CommandContext ctx;
    ctx.data_manager = dm;

    commands::BuildTensorDesignParams build_params;
    build_params.output_key = "keypoints_table";
    build_params.inline_design_json = design.dump();
    build_params.materialize = true;
    auto const build_res = commands::BuildTensorDesign(std::move(build_params)).execute(ctx);
    REQUIRE(build_res.success);

    auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto const tmp_dir = std::filesystem::temp_directory_path() /
                         ("wt_delta_interval_" + std::to_string(stamp));
    std::filesystem::create_directories(tmp_dir);
    auto const pipeline_path = tmp_dir / "angle_pipeline.json";

    using namespace Neuralyzer::Transforms::V2::Examples;
    PipelineDescriptor desc;
    desc.metadata = PipelineMetadata{.name = "Joint Angle", .version = "1.0"};
    desc.steps = std::vector<PipelineStepDescriptor>{
            PipelineStepDescriptor{
                    .step_id = "angle",
                    .transform_name = "TensorThreePointAngle",
                    .parameters = rfl::json::read<rfl::Generic>(R"({
                        "x1_column": "kp1_x",
                        "y1_column": "kp1_y",
                        "x2_column": "kp2_x",
                        "y2_column": "kp2_y",
                        "x3_column": "kp3_x",
                        "y3_column": "kp3_y",
                        "signed_angle": false
                    })")
                                          .value(),
                    .param_bindings = {}}};
    REQUIRE(savePipelineDescriptorToFile(pipeline_path, desc));

    REQUIRE(commands::RunTransformsV2Pipeline(commands::RunTransformsV2PipelineParams{
                                                      .input_key = "keypoints_table",
                                                      .output_key = "joint_angle",
                                                      .pipeline_path = pipeline_path.string()})
                    .execute(ctx)
                    .success);

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);

    return KeypointAngleFixture{
            .dm = dm,
            .kp1_id = dm->resolveDataKey("kp1"),
            .kp2_id = dm->resolveDataKey("kp2"),
            .kp3_id = dm->resolveDataKey("kp3"),
            .angle_id = dm->resolveDataKey("joint_angle"),
    };
}

}// namespace

TEST_CASE("CoordinateShiftPerturbation shifts PointData, AnalogTimeSeries, and 2D TensorData axes accurately",
          "[Diagnostics][Perturbations]") {
    PointData pts;
    pts.addAtTime(ClockTicks{0}, Point2D<float>{10.0f, 20.0f}, NotifyObservers::No);

    auto const sx = requireExpected(shiftPointDataAxis(pts, {.axis = 0, .delta = 0.25f}));
    auto const sy = requireExpected(shiftPointDataAxis(pts, {.axis = 1, .delta = -0.5f}));
    CHECK_THAT((*sx->elements().begin()).data().x, WithinAbs(10.25f, 1e-6f));
    CHECK_THAT((*sx->elements().begin()).data().y, WithinAbs(20.0f, 1e-6f));
    CHECK_THAT((*sy->elements().begin()).data().x, WithinAbs(10.0f, 1e-6f));
    CHECK_THAT((*sy->elements().begin()).data().y, WithinAbs(19.5f, 1e-6f));
    CHECK_FALSE(shiftPointDataAxis(pts, {.axis = 2, .delta = 1.0f}).has_value());

    AnalogTimeSeries const analog(std::vector<float>{1.0f, 2.0f}, 2);
    auto const sa = requireExpected(shiftAnalogAxis(analog, {.axis = 0, .delta = 3.0f}));
    CHECK_THAT(sa->getAnalogTimeSeries()[0], WithinAbs(4.0f, 1e-6f));
    CHECK_THAT(sa->getAnalogTimeSeries()[1], WithinAbs(5.0f, 1e-6f));

    auto const mat = TensorData::createOrdinal2D(std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);
    auto const sm = requireExpected(shiftTensor2DColumn(mat, {.axis = 1, .delta = 10.0f}));
    CHECK_THAT(sm->row(0)[0], WithinAbs(1.0f, 1e-6f));
    CHECK_THAT(sm->row(0)[1], WithinAbs(12.0f, 1e-6f));
    CHECK_THAT(sm->row(1)[1], WithinAbs(14.0f, 1e-6f));
    CHECK_FALSE(shiftTensor2DColumn(mat, {.axis = 2, .delta = 1.0f}).has_value());
}

TEST_CASE("DeltaIntervalPropagator matches exact analytical 3-keypoint angle SD and contrasts with EnsembleTensor near boundaries",
          "[Diagnostics][DeltaIntervalPropagator][Gate5b]") {
    // Row 0: 2 deg (near 0 boundary -> linearized IntervalTensor spills < 0, no bias; Ensemble stays >= 0 with positive bias!)
    // Row 1: 90 deg (analytical first-order SD = 2 * (sigma / L) * (180 / pi) = 5.729578 deg)
    // Row 2: 178 deg (near 180 boundary -> linearized IntervalTensor spills > 180)
    auto const fx = buildKeypointAnglePipeline({2.0, 90.0, 178.0}, 40.0);
    auto const * reg = fx.dm->getEntityRegistry();
    REQUIRE(reg != nullptr);

    std::size_t const slots_before = reg->slotCount();
    std::size_t const ops_before = reg->opNodeCount();

    DeltaIntervalConfig const delta_cfg{
            .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
            .perturbations = {
                    DeltaRootSpec{.root_container_id = fx.kp1_id, .isotropic_sd = 2.0},
                    DeltaRootSpec{.root_container_id = fx.kp2_id, .isotropic_sd = 2.0},
                    DeltaRootSpec{.root_container_id = fx.kp3_id, .isotropic_sd = 2.0},
            },
            .confidence_level = 0.95,
    };

    auto const delta_res = requireExpected(propagateDeltaInterval(*fx.dm, delta_cfg));

    // 3 2D keypoints -> 3 * 2 axes * 2 central-difference passes = 12 passes, 0 EntityRegistry allocations
    CHECK(delta_res.compiled_node_count == 2);
    CHECK(delta_res.evaluation_passes == 12);
    CHECK(reg->slotCount() == slots_before);
    CHECK(reg->opNodeCount() == ops_before);
    REQUIRE(isValid(delta_res.uncertainty));
    CHECK(std::holds_alternative<IntervalTensor>(delta_res.uncertainty));

    auto const interval_bounds = requireOptional(extractBounds(delta_res.uncertainty, 0, 0.95));
    auto const interval_sd = requireOptional(extractStandardError(delta_res.uncertainty, 0));
    CHECK_FALSE(estimateBias(delta_res.uncertainty, 0).has_value());

    // Exact analytical first-order SD at 90 deg: 2 * (2 / 40) * (180 / pi) = 5.729578 deg
    float const analytical_sd_90 = static_cast<float>(2.0 * (2.0 / 40.0) * (180.0 / std::numbers::pi));
    CHECK_THAT(interval_sd[1], WithinAbs(analytical_sd_90, 0.02f));

    // Near 2 deg and 178 deg: linearized symmetric bounds spill outside [0, 180]
    CHECK(interval_bounds.lower[0] < 0.0f);
    CHECK(interval_bounds.upper[2] > 180.0f);

    // Compare directly against EnsembleTensor on the exact same DAG
    MonteCarloConfig const mc_cfg{
            .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
            .perturbations = {
                    RootNoiseSpec{.root_container_id = fx.kp1_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
                    RootNoiseSpec{.root_container_id = fx.kp2_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
                    RootNoiseSpec{.root_container_id = fx.kp3_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
            },
            .num_draws = 128,
            .seed = 42,
    };
    auto const mc_res = requireExpected(propagateMonteCarlo(*fx.dm, mc_cfg));
    auto const mc_bounds = requireOptional(extractBounds(mc_res.uncertainty, 0, 0.95));
    auto const mc_bias = requireOptional(estimateBias(mc_res.uncertainty, 0));

    CHECK(mc_bounds.lower[0] >= 0.0f);
    CHECK(mc_bounds.upper[2] <= 180.0f);
    CHECK(mc_bias[0] > 1.0f);
    CHECK(mc_bias[2] < -1.0f);

    // RenameData invariance
    commands::CommandContext ctx;
    ctx.data_manager = fx.dm;
    REQUIRE(commands::RenameData(commands::RenameDataParams{"kp1", "kp1_moved"}).execute(ctx).success);
    REQUIRE(commands::RenameData(commands::RenameDataParams{"joint_angle", "elbow_angle"}).execute(ctx).success);

    auto const delta_after_rename = requireExpected(propagateDeltaInterval(*fx.dm, delta_cfg));
    CHECK(rawCubeTensor(delta_after_rename.uncertainty)->materializeFlat() ==
          rawCubeTensor(delta_res.uncertainty)->materializeFlat());
}

TEST_CASE("DeltaIntervalPropagator rejects temporal and global coupling subgraphs via CompiledShadowDag stencil guard",
          "[Diagnostics][Propagation][DeltaInterval][CouplingStencil]") {
    Neuralyzer::Transforms::V2::register_transformsv2_commands();

    auto const pointwise_fx = buildKeypointAnglePipeline({45.0, 90.0}, 40.0);
    std::vector<EntityId> const kp_roots{pointwise_fx.kp1_id, pointwise_fx.kp2_id, pointwise_fx.kp3_id};
    auto const pointwise_dag = requireExpected(CompiledShadowDag::compile(
            *pointwise_fx.dm, VersionedEntityId{.id = pointwise_fx.angle_id, .version = 0U}, kp_roots));
    CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::PointwiseCoupling>(
            pointwise_dag.composedPathStencil()));
    CHECK_FALSE(pointwise_dag.hasTemporalOrGlobalCoupling());

    auto dm = std::make_shared<DataManager>();
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40});
    REQUIRE(dm->setTime(TimeKey("cam"), tf, true));

    auto sig = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{1.0f, 3.0f, 6.0f, 10.0f, 15.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2},
                    TimeFrameIndex{3}, TimeFrameIndex{4}});
    sig->setTimeFrame(tf);
    dm->setData<AnalogTimeSeries>("sig", sig, TimeKey("cam"));
    EntityId const sig_id = dm->resolveDataKey("sig");

    commands::CommandContext ctx;
    ctx.data_manager = dm;

    SECTION("Temporal finite-difference WindowStencil is rejected by propagateDeltaInterval") {
        auto const diff_pipe = rfl::json::read<rfl::Generic>(R"({
            "steps": [{
                "step_id": "diff",
                "transform_name": "AnalogDifference",
                "parameters": {}
            }]
        })");
        REQUIRE(diff_pipe);
        REQUIRE(commands::RunTransformsV2Pipeline(commands::RunTransformsV2PipelineParams{
                                                          .input_key = "sig",
                                                          .output_key = "sig_diff",
                                                          .inline_pipeline = diff_pipe.value()})
                        .execute(ctx)
                        .success);

        EntityId const diff_id = dm->resolveDataKey("sig_diff");
        std::vector<EntityId> const roots{sig_id};
        auto const dag = requireExpected(CompiledShadowDag::compile(
                *dm, VersionedEntityId{.id = diff_id, .version = 0U}, roots));
        CHECK(dag.hasTemporalOrGlobalCoupling());

        auto const delta_res = propagateDeltaInterval(
                dag,
                *dm,
                DeltaIntervalConfig{
                        .target = dag.targetVid(),
                        .perturbations = {DeltaRootSpec{.root_container_id = sig_id, .isotropic_sd = 1.0}},
                });
        CHECK_FALSE(delta_res.has_value());

        // Monte Carlo succeeds on the same temporal subgraph and captures non-zero derivative noise
        auto const mc_res = requireExpected(propagateMonteCarlo(
                dag,
                *dm,
                MonteCarloConfig{
                        .target = dag.targetVid(),
                        .perturbations = {RootNoiseSpec{
                                .root_container_id = sig_id,
                                .model = IsotropicGaussianNoise{.sd = 1.0}}},
                        .num_draws = 64,
                        .seed = 7,
                }));
        auto const mc_sd = requireOptional(extractStandardError(mc_res.uncertainty, 0));
        CHECK(mc_sd[2] > 0.01f);
    }

    SECTION("Whole-series GlobalMomentCoupling is rejected by propagateDeltaInterval") {
        auto const z_pipe = rfl::json::read<rfl::Generic>(R"({
            "steps": [{
                "step_id": "z",
                "transform_name": "ZScoreNormalizeV2",
                "parameters": {}
            }]
        })");
        REQUIRE(z_pipe);
        REQUIRE(commands::RunTransformsV2Pipeline(commands::RunTransformsV2PipelineParams{
                                                          .input_key = "sig",
                                                          .output_key = "sig_z",
                                                          .inline_pipeline = z_pipe.value()})
                        .execute(ctx)
                        .success);

        EntityId const z_id = dm->resolveDataKey("sig_z");
        std::vector<EntityId> const roots{sig_id};
        auto const dag = requireExpected(CompiledShadowDag::compile(
                *dm, VersionedEntityId{.id = z_id, .version = 0U}, roots));
        CHECK(dag.hasTemporalOrGlobalCoupling());

        auto const delta_res = propagateDeltaInterval(
                *dm,
                DeltaIntervalConfig{
                        .target = VersionedEntityId{.id = z_id, .version = 0U},
                        .perturbations = {DeltaRootSpec{.root_container_id = sig_id, .isotropic_sd = 1.0}},
                });
        CHECK_FALSE(delta_res.has_value());
    }
}

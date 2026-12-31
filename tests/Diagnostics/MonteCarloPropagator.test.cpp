/**
 * @file MonteCarloPropagator.test.cpp
 * @brief Unit and Gate 4 integration tests for CompiledShadowDag, GaussianPerturbation, and MonteCarloPropagator.
 */

#include "Diagnostics/Propagation/MonteCarloPropagator.hpp"
#include "Diagnostics/Consumers/UncertaintyConsumers.hpp"
#include "Diagnostics/Perturbations/GaussianPerturbation.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistryRegistration.hpp"
#include "TransformsV2/io/PipelineLibrary.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <stdexcept>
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
    EntityId table_id{0};
    EntityId angle_id{0};
};

[[nodiscard]] KeypointAngleFixture buildThreeKeypointAnglePipeline(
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
        float const p1x = vx + static_cast<float>(lever_px);
        float const p1y = vy;
        float const p3x = vx + static_cast<float>(lever_px * std::cos(rad));
        float const p3y = vy + static_cast<float>(lever_px * std::sin(rad));

        kp1_b.append(TimeFrameIndex(static_cast<std::int64_t>(t)), Point2D<float>{p1x, p1y});
        kp2_b.append(TimeFrameIndex(static_cast<std::int64_t>(t)), Point2D<float>{vx, vy});
        kp3_b.append(TimeFrameIndex(static_cast<std::int64_t>(t)), Point2D<float>{p3x, p3y});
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
    commands::BuildTensorDesign build_cmd(std::move(build_params));
    auto const build_res = build_cmd.execute(ctx);
    INFO("BuildTensorDesign error: " << build_res.error_message);
    REQUIRE(build_res.success);

    auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto const tmp_dir = std::filesystem::temp_directory_path() /
                         ("wt_shadow_dag_angle_" + std::to_string(stamp));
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

    commands::RunTransformsV2Pipeline angle_cmd(commands::RunTransformsV2PipelineParams{
            .input_key = "keypoints_table",
            .output_key = "joint_angle",
            .pipeline_path = pipeline_path.string()});
    auto const angle_res = angle_cmd.execute(ctx);
    INFO("RunTransformsV2Pipeline error: " << angle_res.error_message);
    REQUIRE(angle_res.success);

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);

    return KeypointAngleFixture{
            .dm = dm,
            .kp1_id = dm->resolveDataKey("kp1"),
            .kp2_id = dm->resolveDataKey("kp2"),
            .kp3_id = dm->resolveDataKey("kp3"),
            .table_id = dm->resolveDataKey("keypoints_table"),
            .angle_id = dm->resolveDataKey("joint_angle"),
    };
}

}// namespace

TEST_CASE("GaussianPerturbation helpers perturb PointData, AnalogTimeSeries, and 2D TensorData deterministically",
          "[Diagnostics][Perturbations]") {
    SECTION("PointData isotropic Gaussian preserves timestamps and is seed-deterministic") {
        PointData src;
        src.addAtTime(ClockTicks{0}, Point2D<float>{10.0f, 20.0f}, NotifyObservers::No);
        src.addAtTime(ClockTicks{5}, Point2D<float>{30.0f, 40.0f}, NotifyObservers::No);

        auto const p1 = requireExpected(perturbPointDataIsotropicGaussian(src, {.sd = 1.5, .seed = 99}));
        auto const p2 = requireExpected(perturbPointDataIsotropicGaussian(src, {.sd = 1.5, .seed = 99}));
        REQUIRE(p1->getTotalEntryCount() == 2);
        auto it1 = p1->elements().begin();
        auto it2 = p2->elements().begin();
        CHECK((*it1).time() == TimeFrameIndex(0));
        CHECK((*it1).data().x == (*it2).data().x);
        CHECK((*it1).data().y == (*it2).data().y);
        CHECK((*it1).data().x != 10.0f);

        CHECK_FALSE(perturbPointDataIsotropicGaussian(src, {.sd = -1.0, .seed = 1}).has_value());
    }

    SECTION("AnalogTimeSeries Gaussian shares TimeIndexStorage and respects sd == 0") {
        AnalogTimeSeries const src(std::vector<float>{1.0f, 2.0f, 3.0f}, 3);
        auto const zero = requireExpected(perturbAnalogGaussian(src, {.sd = 0.0, .seed = 7}));
        CHECK(zero->getTimeStorage() == src.getTimeStorage());
        CHECK(zero->getAnalogTimeSeries()[1] == 2.0f);

        auto const noisy = requireExpected(perturbAnalogGaussian(src, {.sd = 0.5, .seed = 7}));
        CHECK(noisy->getAnalogTimeSeries()[1] != 2.0f);
    }

    SECTION("TensorData 2D Gaussian rejects non-2D tensors") {
        auto const t3 = TensorData::createND(
                std::vector<float>(8, 1.0f),
                {AxisDescriptor{.name = "a", .size = 2},
                 AxisDescriptor{.name = "b", .size = 2},
                 AxisDescriptor{.name = "c", .size = 2}});
        CHECK_FALSE(perturbTensor2DGaussian(t3, {.sd = 1.0, .seed = 1}).has_value());
    }
}

TEST_CASE("CompiledShadowDag executes a single counterfactual pass independently of propagation strategy",
          "[Diagnostics][CompiledShadowDag]") {
    auto const fx = buildThreeKeypointAnglePipeline({90.0}, 40.0);
    std::vector<EntityId> const roots = {fx.kp3_id};

    auto const dag = requireExpected(CompiledShadowDag::compile(
            *fx.dm, VersionedEntityId{.id = fx.angle_id, .version = 0U}, roots));
    CHECK(dag.nodeCount() == 2);
    REQUIRE(dag.matchedRootVids().size() == 1);
    CHECK(dag.matchedRootVids()[0].id == fx.kp3_id);

    // Counterfactual: move kp3 from 90 deg (100, 140) to 45 deg (140, 140)
    auto cf_kp3_b = PointData::builder();
    cf_kp3_b.append(TimeFrameIndex(0), Point2D<float>{140.0f, 140.0f});
    auto cf_kp3 = std::move(cf_kp3_b).build(fx.dm->getTime(TimeKey("cam")));

    OverlayPayloadProvider overlay(fx.dm.get());
    overlay.putPayload(dag.matchedRootVids()[0], DataTypeVariant{cf_kp3});

    auto const eval_res = dag.evaluateOnce(overlay);
    REQUIRE(eval_res.has_value());

    auto const out_var = requireOptional(overlay.getPayload(dag.targetVid()));
    auto const * out_analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&out_var);
    REQUIRE(out_analog != nullptr);
    REQUIRE((*out_analog) != nullptr);
    CHECK_THAT((*out_analog)->getAnalogTimeSeries()[0], WithinAbs(45.0f, 1e-4f));

    // Live DataManager target remains untouched at 90 deg
    CHECK_THAT(fx.dm->getData<AnalogTimeSeries>("joint_angle")->getAnalogTimeSeries()[0], WithinAbs(90.0f, 1e-4f));
}

TEST_CASE("MonteCarloPropagator propagates 3-keypoint Gaussian noise across 2-hop TensorDesign -> TensorThreePointAngle DAG",
          "[Diagnostics][MonteCarloPropagator][Gate4]") {
    auto const fx = buildThreeKeypointAnglePipeline({2.0, 90.0, 178.0}, 40.0);
    auto const * reg = fx.dm->getEntityRegistry();
    REQUIRE(reg != nullptr);

    std::size_t const slots_before = reg->slotCount();
    std::size_t const ops_before = reg->opNodeCount();

    MonteCarloConfig const cfg{
            .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
            .perturbations = {
                    RootNoiseSpec{.root_container_id = fx.kp1_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
                    RootNoiseSpec{.root_container_id = fx.kp2_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
                    RootNoiseSpec{.root_container_id = fx.kp3_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
            },
            .num_draws = 128,
            .seed = 2026,
    };

    auto const res = requireExpected(propagateMonteCarlo(*fx.dm, cfg));

    CHECK(reg->slotCount() == slots_before);
    CHECK(reg->opNodeCount() == ops_before);
    CHECK(res.compiled_node_count == 2);
    CHECK(res.num_draws == 128);
    REQUIRE(isValid(res.uncertainty));

    auto const cube = rawCubeTensor(res.uncertainty);
    REQUIRE(cube != nullptr);
    CHECK(cube->shape() == std::vector<std::size_t>{128, 3, 1});

    auto const bounds = requireOptional(extractBounds(res.uncertainty, 0, 0.95));
    auto const sd = requireOptional(extractStandardError(res.uncertainty, 0));
    auto const bias = requireOptional(estimateBias(res.uncertainty, 0));

    CHECK_THAT(bounds.nominal[0], WithinAbs(2.0f, 1e-4f));
    CHECK_THAT(bounds.nominal[1], WithinAbs(90.0f, 1e-4f));
    CHECK_THAT(bounds.nominal[2], WithinAbs(178.0f, 1e-4f));

    // At 90 deg, analytical first-order SD ~= 2 * (2/40) * (180/pi) ~= 5.73 deg
    CHECK(sd[1] > 4.0f);
    CHECK(sd[1] < 7.5f);
    CHECK(bounds.lower[1] < 90.0f);
    CHECK(bounds.upper[1] > 90.0f);

    // Near 0 deg and 180 deg boundaries: folded unsigned angle induces opposite-sign Jensen bias
    CHECK(bias[0] > 1.0f);
    CHECK(bounds.lower[0] >= 0.0f);
    CHECK(bias[2] < -1.0f);
    CHECK(bounds.upper[2] <= 180.0f);

    auto const summary = requireOptional(materializeSummaryTensor2D(res.uncertainty, 0, 0.95));
    REQUIRE(summary != nullptr);
    CHECK(summary->numRows() == 3);
    CHECK(summary->numColumns() == 5);
    CHECK(summary->rowType() == RowType::TimeFrameIndex);
    CHECK(summary->getTimeFrame() == fx.dm->getTime(TimeKey("cam")));
}

TEST_CASE("MonteCarloPropagator is bitwise deterministic and invariant under RenameData",
          "[Diagnostics][MonteCarloPropagator][Gate4][determinism][rename]") {
    auto const fx = buildThreeKeypointAnglePipeline({30.0, 90.0, 150.0}, 40.0);

    MonteCarloConfig const cfg{
            .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
            .perturbations = {
                    RootNoiseSpec{.root_container_id = fx.kp1_id, .model = IsotropicGaussianNoise{.sd = 1.5}},
                    RootNoiseSpec{.root_container_id = fx.kp2_id, .model = IsotropicGaussianNoise{.sd = 1.5}},
                    RootNoiseSpec{.root_container_id = fx.kp3_id, .model = IsotropicGaussianNoise{.sd = 1.5}},
            },
            .num_draws = 32,
            .seed = 777,
    };

    auto const res_a = requireExpected(propagateMonteCarlo(*fx.dm, cfg));
    auto const res_b = requireExpected(propagateMonteCarlo(*fx.dm, cfg));

    auto const flat_a = rawCubeTensor(res_a.uncertainty)->materializeFlat();
    auto const flat_b = rawCubeTensor(res_b.uncertainty)->materializeFlat();
    REQUIRE(flat_a == flat_b);

    commands::CommandContext ctx;
    ctx.data_manager = fx.dm;
    REQUIRE(commands::RenameData(commands::RenameDataParams{"kp1", "kp1_renamed"}).execute(ctx).success);
    REQUIRE(commands::RenameData(commands::RenameDataParams{"keypoints_table", "table_renamed"}).execute(ctx).success);
    REQUIRE(commands::RenameData(commands::RenameDataParams{"joint_angle", "elbow_angle"}).execute(ctx).success);

    auto const res_after_rename = requireExpected(propagateMonteCarlo(*fx.dm, cfg));
    CHECK(rawCubeTensor(res_after_rename.uncertainty)->materializeFlat() == flat_a);

    MonteCarloConfig zero_cfg = cfg;
    for (auto & p: zero_cfg.perturbations) {
        p.model = IsotropicGaussianNoise{.sd = 0.0};
    }
    auto const zero_res = requireExpected(propagateMonteCarlo(*fx.dm, zero_cfg));
    auto const zero_sd = requireOptional(extractStandardError(zero_res.uncertainty, 0));
    auto const zero_bias = requireOptional(estimateBias(zero_res.uncertainty, 0));
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK_THAT(zero_sd[i], WithinAbs(0.0f, 1e-6f));
        CHECK_THAT(zero_bias[i], WithinAbs(0.0f, 1e-5f));
    }
}

TEST_CASE("MonteCarloPropagator supports 2D TensorData targets and returns clean errors on invalid configs",
          "[Diagnostics][MonteCarloPropagator][error]") {
    auto const fx = buildThreeKeypointAnglePipeline({45.0, 90.0}, 40.0);

    SECTION("Propagates directly to intermediate 2D TensorData (keypoints_table [N, 6])") {
        MonteCarloConfig const cfg{
                .target = VersionedEntityId{.id = fx.table_id, .version = 0U},
                .perturbations = {
                        RootNoiseSpec{.root_container_id = fx.kp1_id, .model = IsotropicGaussianNoise{.sd = 2.0}},
                },
                .num_draws = 32,
                .seed = 123,
        };
        auto const res = requireExpected(propagateMonteCarlo(*fx.dm, cfg));
        CHECK(res.compiled_node_count == 1);
        CHECK(rawCubeTensor(res.uncertainty)->shape() == std::vector<std::size_t>{32, 2, 6});

        auto const sd_col0 = requireOptional(extractStandardError(res.uncertainty, 0));
        auto const sd_col2 = requireOptional(extractStandardError(res.uncertainty, 2));
        CHECK(sd_col0[0] > 0.5f);
        CHECK_THAT(sd_col2[0], WithinAbs(0.0f, 1e-6f));
    }

    SECTION("Rejects invalid parameters and disconnected roots cleanly") {
        MonteCarloConfig bad_draws{
                .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
                .perturbations = {RootNoiseSpec{.root_container_id = fx.kp1_id, .model = IsotropicGaussianNoise{.sd = 1.0}}},
                .num_draws = 0,
        };
        CHECK_FALSE(propagateMonteCarlo(*fx.dm, bad_draws).has_value());

        MonteCarloConfig neg_sd{
                .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
                .perturbations = {RootNoiseSpec{.root_container_id = fx.kp1_id, .model = IsotropicGaussianNoise{.sd = -1.0}}},
                .num_draws = 8,
        };
        CHECK_FALSE(propagateMonteCarlo(*fx.dm, neg_sd).has_value());

        auto unrelated = std::make_shared<PointData>();
        fx.dm->setData<PointData>("unrelated_kp", unrelated, TimeKey("cam"));
        MonteCarloConfig disconnected{
                .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
                .perturbations = {RootNoiseSpec{
                        .root_container_id = fx.dm->resolveDataKey("unrelated_kp"),
                        .model = IsotropicGaussianNoise{.sd = 1.0}}},
                .num_draws = 8,
        };
        CHECK_FALSE(propagateMonteCarlo(*fx.dm, disconnected).has_value());
    }
}

namespace {

struct ShadowDagFaultParams {
    float scale = 1.0f;
};

bool g_arm_shadow_dag_out_of_range = false;

struct ScopedShadowDagFaultArm {
    ScopedShadowDagFaultArm() noexcept { g_arm_shadow_dag_out_of_range = true; }
    ~ScopedShadowDagFaultArm() { g_arm_shadow_dag_out_of_range = false; }
    ScopedShadowDagFaultArm(ScopedShadowDagFaultArm const &) = delete;
    ScopedShadowDagFaultArm & operator=(ScopedShadowDagFaultArm const &) = delete;
};

constexpr char kShadowDagFaultTransformName[] = "__ShadowDagFaultInjectedOutOfRange__";

void ensureShadowDagFaultTransformRegistered() {
    auto & reg = Neuralyzer::Transforms::V2::ElementRegistry::instance();
    if (reg.isContainerTransform(kShadowDagFaultTransformName)) {
        return;
    }
    Neuralyzer::Transforms::V2::Examples::registerPipelineStepFactoryFor<ShadowDagFaultParams>();
    Neuralyzer::Transforms::V2::ContainerTransformMetadata meta{};
    meta.name = kShadowDagFaultTransformName;
    meta.description = "Shadow DAG fault-injection test transform";
    meta.category = "Tests";
    meta.is_expensive = true;
    meta.is_deterministic = true;
    meta.supports_cancellation = false;
    static auto const s_transform_reg =
            Neuralyzer::Transforms::V2::RegisterContainerTransform<
                    AnalogTimeSeries,
                    AnalogTimeSeries,
                    ShadowDagFaultParams>(
                    kShadowDagFaultTransformName,
                    [](AnalogTimeSeries const & in,
                       ShadowDagFaultParams const & p,
                       Neuralyzer::Transforms::V2::ComputeContext const &)
                            -> std::shared_ptr<AnalogTimeSeries> {
                        if (g_arm_shadow_dag_out_of_range) {
                            throw std::out_of_range("synthetic out_of_range in shadow replay kernel");
                        }
                        auto const vals = in.getAnalogTimeSeries();
                        std::vector<float> out_vals(vals.begin(), vals.end());
                        for (float & v: out_vals) {
                            v *= p.scale;
                        }
                        auto out = std::make_shared<AnalogTimeSeries>(
                                std::move(out_vals), in.getTimeSeries());
                        out->setTimeFrame(in.getTimeFrame());
                        return out;
                    },
                    std::move(meta));
    (void) s_transform_reg;
}

}// namespace

TEST_CASE("CompiledShadowDag fault injection propagates kernel exceptions unswallowed and returns expected error on payload mismatch",
          "[Diagnostics][CompiledShadowDag][FaultInjection]") {
    ensureShadowDagFaultTransformRegistered();

    auto dm = std::make_shared<DataManager>();
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
    dm->setTime(TimeKey("cam"), tf);

    auto sig = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{2.0f, 4.0f, 6.0f, 8.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
    sig->setTimeFrame(tf);
    dm->setData<AnalogTimeSeries>("sig", sig, TimeKey("cam"));
    EntityId const src_id = dm->resolveDataKey("sig");
    REQUIRE(src_id.isValid());

    auto const tmp_path =
            std::filesystem::temp_directory_path() / "neuralyzer_shadow_dag_fault_pipeline.json";
    {
        std::ofstream out(tmp_path);
        REQUIRE(out.is_open());
        out << R"({"steps":[{"step_id":"fault_step","transform_name":")"
            << kShadowDagFaultTransformName
            << R"(","parameters":{"scale":2.0}}]})";
    }

    commands::RunTransformsV2Pipeline cmd(commands::RunTransformsV2PipelineParams{
            .input_key = "sig",
            .output_key = "sig_derived",
            .pipeline_path = tmp_path.string(),
            .output_time_key = {}});
    commands::CommandContext cmd_ctx;
    cmd_ctx.data_manager = dm;
    REQUIRE(cmd.execute(cmd_ctx).success);

    EntityId const dst_id = dm->resolveDataKey("sig_derived");
    REQUIRE(dst_id.isValid());

    std::array<EntityId, 1> const roots{src_id};
    auto dag = CompiledShadowDag::compile(
            *dm, VersionedEntityId{.id = dst_id, .version = 0U}, roots);
    REQUIRE(dag.has_value());
    REQUIRE(dag->matchedRootVids().size() == 1U);
    VersionedEntityId const src_vid = dag->matchedRootVids()[0];

    // 1. Expected operational failure (wrong container variant in overlay) returns std::unexpected without throwing.
    {
        OverlayPayloadProvider bad_overlay(dm.get());
        bad_overlay.putPayload(src_vid, DataTypeVariant{std::make_shared<PointData>()});
        auto const eval_res = dag->evaluateOnce(bad_overlay);
        CHECK_FALSE(eval_res.has_value());
    }

    // 2. Armed kernel programming bug (std::out_of_range) escapes evaluateOnce() unswallowed.
    {
        ScopedShadowDagFaultArm const armed;
        OverlayPayloadProvider overlay(dm.get());
        overlay.putPayload(src_vid, DataTypeVariant{sig});
        CHECK_THROWS_AS((void) dag->evaluateOnce(overlay), std::out_of_range);
    }

    std::error_code ec;
    (void) std::filesystem::remove(tmp_path, ec);
}

namespace {

struct ShadowDagContextProbeParams {
    float fallback_on_missing_ctx = -999.0f;
};

constexpr char kShadowDagContextProbeTransformName[] = "__ShadowDagContextProbe__";

void ensureShadowDagContextProbeRegistered() {
    auto & reg = Neuralyzer::Transforms::V2::ElementRegistry::instance();
    if (reg.isContainerTransform(kShadowDagContextProbeTransformName)) {
        return;
    }
    Neuralyzer::Transforms::V2::Examples::registerPipelineStepFactoryFor<ShadowDagContextProbeParams>();
    Neuralyzer::Transforms::V2::ContainerTransformMetadata meta{};
    meta.name = kShadowDagContextProbeTransformName;
    meta.description = "Shadow DAG ComputeContext forwarding probe";
    meta.category = "Tests";
    meta.is_expensive = false;
    meta.is_deterministic = true;
    meta.supports_cancellation = false;
    static auto const s_reg =
            Neuralyzer::Transforms::V2::RegisterContainerTransform<
                    AnalogTimeSeries,
                    AnalogTimeSeries,
                    ShadowDagContextProbeParams>(
                    kShadowDagContextProbeTransformName,
                    [](AnalogTimeSeries const & in,
                       ShadowDagContextProbeParams const & p,
                       Neuralyzer::Transforms::V2::ComputeContext const & ctx)
                            -> std::shared_ptr<AnalogTimeSeries> {
                        bool const has_ctx =
                                (ctx.payload_provider != nullptr) &&
                                (ctx.entity_registry != nullptr) &&
                                (ctx.payload_provider->entityRegistry() == ctx.entity_registry);
                        auto const vals = in.getAnalogTimeSeries();
                        std::vector<float> out_vals(vals.begin(), vals.end());
                        for (float & v: out_vals) {
                            v = has_ctx ? (v * 2.0f) : p.fallback_on_missing_ctx;
                        }
                        auto out = std::make_shared<AnalogTimeSeries>(
                                std::move(out_vals), in.getTimeSeries());
                        out->setTimeFrame(in.getTimeFrame());
                        return out;
                    },
                    std::move(meta));
    (void) s_reg;
}

}// namespace

TEST_CASE("CompiledShadowDag enforces ComputeContext forwarding and strict PinnedRevision staleness",
          "[Diagnostics][CompiledShadowDag][PinnedRevision]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    Neuralyzer::Transforms::V2::register_transformsv2_commands();
    ensureShadowDagContextProbeRegistered();

    SECTION("TransformsV2 nodes receive ComputeContext with active IPayloadProvider and EntityRegistry") {
        auto dm = std::make_shared<DataManager>();
        auto cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20});
        REQUIRE(dm->setTime(TimeKey("cam"), cam_tf, true));

        auto sig = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{3.0f, 5.0f, 7.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
        dm->setData<AnalogTimeSeries>("sig", sig, TimeKey("cam"));
        EntityId const sig_id = dm->resolveDataKey("sig");
        REQUIRE(sig_id.isValid());

        std::string const pipe_json =
                std::string{R"({"steps":[{"step_id":"probe","transform_name":")"} +
                kShadowDagContextProbeTransformName +
                R"(","parameters":{"fallback_on_missing_ctx":-999.0}}]})";
        auto const pipe_generic = rfl::json::read<rfl::Generic>(pipe_json);
        REQUIRE(pipe_generic);

        commands::RunTransformsV2Pipeline cmd(commands::RunTransformsV2PipelineParams{
                .input_key = "sig",
                .output_key = "sig_probed",
                .pipeline_path = std::nullopt,
                .inline_pipeline = pipe_generic.value(),
                .output_time_key = {}});
        commands::CommandContext cmd_ctx;
        cmd_ctx.data_manager = dm;
        REQUIRE(cmd.execute(cmd_ctx).success);

        auto const live_out = dm->getData<AnalogTimeSeries>("sig_probed");
        REQUIRE(live_out != nullptr);
        CHECK_THAT(live_out->getAnalogTimeSeries()[0], WithinAbs(6.0f, 1e-4f));

        EntityId const out_id = dm->resolveDataKey("sig_probed");
        std::array<EntityId, 1> const roots{sig_id};
        auto const dag = requireExpected(CompiledShadowDag::compile(
                *dm, VersionedEntityId{.id = out_id, .version = 0U}, roots));

        auto perturbed_sig = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{10.0f, 20.0f, 30.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
        perturbed_sig->setTimeFrame(cam_tf);

        OverlayPayloadProvider overlay(dm.get());
        overlay.putPayload(dag.matchedRootVids()[0], DataTypeVariant{perturbed_sig});
        REQUIRE(dag.evaluateOnce(overlay).has_value());

        auto const out_var = requireOptional(overlay.getPayload(dag.targetVid()));
        auto const * out_analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&out_var);
        REQUIRE(out_analog != nullptr);
        REQUIRE(*out_analog != nullptr);
        CHECK_THAT((*out_analog)->getAnalogTimeSeries()[0], WithinAbs(20.0f, 1e-4f));
    }

    SECTION("In-place revision of an unperturbed base container rejects stale PinnedRevision replay") {
        auto const fx = buildThreeKeypointAnglePipeline({90.0}, 40.0);
        auto const * reg = fx.dm->getEntityRegistry();
        REQUIRE(reg != nullptr);

        VersionedEntityId const kp1_v1_vid = reg->versionedId(fx.kp1_id);
        VersionedEntityId const angle_v1_vid = reg->versionedId(fx.angle_id);
        DataTypeVariant const kp1_v1_snapshot = requireOptional(fx.dm->getPayload(kp1_v1_vid));

        std::array<EntityId, 1> const roots{fx.kp3_id};
        auto const dag = requireExpected(CompiledShadowDag::compile(*fx.dm, angle_v1_vid, roots));

        // Destructively revise kp1 in place from (140, 100) -> (60, 100) (v1 -> v2) without rebuilding joint_angle@v1
        auto mutated_kp1_b = PointData::builder();
        mutated_kp1_b.append(TimeFrameIndex{0}, Point2D<float>{60.0f, 100.0f});
        auto mutated_kp1 = std::move(mutated_kp1_b).build(fx.dm->getTime(TimeKey("cam")));
        REQUIRE(fx.dm->reviseDataInPlace(
                             fx.kp1_id,
                             mutated_kp1,
                             ContainerWriteOptions{
                                     .mode = ContainerWriteMode::InPlaceRevision,
                                     .allow_destructive_manual_overwrite = true})
                        .ok());
        REQUIRE(reg->editVersion(fx.kp1_id) > kp1_v1_vid.version);

        auto cf_kp3_b = PointData::builder();
        cf_kp3_b.append(TimeFrameIndex{0}, Point2D<float>{140.0f, 140.0f});// 45 deg against kp1@v1, 135 deg against kp1@v2
        auto cf_kp3 = std::move(cf_kp3_b).build(fx.dm->getTime(TimeKey("cam")));

        // 1. Without kp1@v1 in overlay, both compile and evaluateOnce must fail cleanly instead of leaking kp1@v2
        CHECK_FALSE(CompiledShadowDag::compile(*fx.dm, angle_v1_vid, roots).has_value());

        OverlayPayloadProvider stale_overlay(fx.dm.get());
        stale_overlay.putPayload(dag.matchedRootVids()[0], DataTypeVariant{cf_kp3});
        CHECK_FALSE(dag.evaluateOnce(stale_overlay).has_value());

        // 2. Supplying the historical kp1@v1 snapshot in overlay restores valid replay at 45 deg
        OverlayPayloadProvider restored_overlay(fx.dm.get());
        restored_overlay.putPayload(kp1_v1_vid, kp1_v1_snapshot);
        restored_overlay.putPayload(dag.matchedRootVids()[0], DataTypeVariant{cf_kp3});
        CHECK(dag.evaluateOnce(restored_overlay).has_value());
        if (auto const out_var = restored_overlay.getPayload(dag.targetVid()); out_var.has_value()) {
            auto const * out_analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&*out_var);
            REQUIRE(out_analog != nullptr);
            REQUIRE(*out_analog != nullptr);
            CHECK_THAT((*out_analog)->getAnalogTimeSeries()[0], WithinAbs(45.0f, 1e-4f));
        }
    }
}

TEST_CASE("GaussianPerturbation and MonteCarloPropagator apply shared_offset_sd across container types",
          "[Diagnostics][Perturbations][MonteCarlo][SharedOffset]") {
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});

    SECTION("Validation rejects negative or non-finite shared_offset_sd") {
        AnalogTimeSeries const src(
                std::vector<float>{1.0f, 2.0f},
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}});
        CHECK_FALSE(perturbAnalogGaussian(src, {.sd = 0.0, .shared_offset_sd = -0.5, .seed = 1}).has_value());
        CHECK_FALSE(perturbAnalogGaussian(
                            src,
                            {.sd = 0.0, .shared_offset_sd = std::numeric_limits<double>::quiet_NaN(), .seed = 1})
                            .has_value());
    }

    SECTION("Pure shared_offset_sd broadcasts a constant per-axis shift across frames and columns") {
        AnalogTimeSeries analog_src(
                std::vector<float>{10.0f, 20.0f, 30.0f, 40.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
        analog_src.setTimeFrame(tf);

        auto const p_analog = requireExpected(
                perturbAnalogGaussian(analog_src, {.sd = 0.0, .shared_offset_sd = 3.0, .seed = 123}));
        float const d_analog = p_analog->getAnalogTimeSeries()[0] - 10.0f;
        CHECK(std::abs(d_analog) > 1e-4f);
        for (std::size_t i = 1; i < 4; ++i) {
            float const di = p_analog->getAnalogTimeSeries()[i] - analog_src.getAnalogTimeSeries()[i];
            CHECK_THAT(di, WithinAbs(d_analog, 1e-5f));
        }

        auto pts_b = PointData::builder();
        pts_b.append(TimeFrameIndex{0}, Point2D<float>{1.0f, 2.0f});
        pts_b.append(TimeFrameIndex{1}, Point2D<float>{5.0f, 6.0f});
        pts_b.append(TimeFrameIndex{2}, Point2D<float>{9.0f, 10.0f});
        auto const pts_src = std::move(pts_b).build(tf);
        auto const p_pts = requireExpected(
                perturbPointDataIsotropicGaussian(*pts_src, {.sd = 0.0, .shared_offset_sd = 4.0, .seed = 456}));
        std::vector<Point2D<float>> out_pts;
        for (auto const elem: p_pts->elements()) {
            out_pts.push_back(elem.data());
        }
        REQUIRE(out_pts.size() == 3U);
        float const dx = out_pts[0].x - 1.0f;
        float const dy = out_pts[0].y - 2.0f;
        CHECK_THAT(out_pts[1].x - 5.0f, WithinAbs(dx, 1e-5f));
        CHECK_THAT(out_pts[2].x - 9.0f, WithinAbs(dx, 1e-5f));
        CHECK_THAT(out_pts[1].y - 6.0f, WithinAbs(dy, 1e-5f));
        CHECK_THAT(out_pts[2].y - 10.0f, WithinAbs(dy, 1e-5f));

        auto const tensor_src = TensorData::createOrdinal2D(
                std::vector<float>{1.0f, 100.0f, 2.0f, 200.0f, 3.0f, 300.0f}, 3, 2, {"c0", "c1"});
        auto const p_tensor = requireExpected(
                perturbTensor2DGaussian(tensor_src, {.sd = 0.0, .shared_offset_sd = 2.5, .seed = 789}));
        float const dc0 = p_tensor->row(0)[0] - 1.0f;
        float const dc1 = p_tensor->row(0)[1] - 100.0f;
        CHECK_THAT(p_tensor->row(1)[0] - 2.0f, WithinAbs(dc0, 1e-5f));
        CHECK_THAT(p_tensor->row(2)[0] - 3.0f, WithinAbs(dc0, 1e-5f));
        CHECK_THAT(p_tensor->row(1)[1] - 200.0f, WithinAbs(dc1, 5e-5f));
        CHECK_THAT(p_tensor->row(2)[1] - 300.0f, WithinAbs(dc1, 5e-5f));
    }

    SECTION("Shared Step-1 offset cancels in finite differences while contributing marginal variance on angles") {
        Neuralyzer::Transforms::V2::register_transformsv2_commands();
        auto dm = std::make_shared<DataManager>();
        REQUIRE(dm->setTime(TimeKey("cam"), tf, true));
        auto sig = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{10.0f, 12.0f, 15.0f, 19.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
        sig->setTimeFrame(tf);
        dm->setData<AnalogTimeSeries>("sig", sig, TimeKey("cam"));
        EntityId const sig_id = dm->resolveDataKey("sig");

        commands::CommandContext ctx;
        ctx.data_manager = dm;
        auto const diff_pipe = rfl::json::read<rfl::Generic>(R"({
            "steps": [{"step_id": "d", "transform_name": "AnalogDifference", "parameters": {}}]
        })");
        REQUIRE(diff_pipe);
        REQUIRE(commands::RunTransformsV2Pipeline(commands::RunTransformsV2PipelineParams{
                                                          .input_key = "sig",
                                                          .output_key = "sig_diff",
                                                          .inline_pipeline = diff_pipe.value()})
                        .execute(ctx)
                        .success);
        EntityId const diff_id = dm->resolveDataKey("sig_diff");

        auto const diff_mc = requireExpected(propagateMonteCarlo(
                *dm,
                MonteCarloConfig{
                        .target = VersionedEntityId{.id = diff_id, .version = 0U},
                        .perturbations = {RootNoiseSpec{
                                .root_container_id = sig_id,
                                .model = IsotropicGaussianNoise{.sd = 0.0, .shared_offset_sd = 5.0}}},
                        .num_draws = 64,
                        .seed = 99,
                }));
        auto const diff_sd = requireOptional(extractStandardError(diff_mc.uncertainty, 0));
        CHECK_THAT(diff_sd[1], WithinAbs(0.0f, 1e-4f));
        CHECK_THAT(diff_sd[2], WithinAbs(0.0f, 1e-4f));

        // On pointwise 3-keypoint angle, shared_offset_sd on kp2 (vertex) alone produces non-zero cross-frame SD
        auto const fx = buildThreeKeypointAnglePipeline({90.0, 90.0}, 40.0);
        auto const angle_mc = requireExpected(propagateMonteCarlo(
                *fx.dm,
                MonteCarloConfig{
                        .target = VersionedEntityId{.id = fx.angle_id, .version = 0U},
                        .perturbations = {RootNoiseSpec{
                                .root_container_id = fx.kp2_id,
                                .model = IsotropicGaussianNoise{.sd = 0.0, .shared_offset_sd = 2.0}}},
                        .num_draws = 256,
                        .seed = 101,
                }));
        auto const angle_sd = requireOptional(extractStandardError(angle_mc.uncertainty, 0));
        CHECK(angle_sd[0] > 3.0f);
        CHECK_THAT(angle_sd[0], WithinAbs(angle_sd[1], 1e-4f));
    }
}

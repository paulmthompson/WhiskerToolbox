/**
 * @file PropagateUncertaintyCommand.test.cpp
 * @brief Unit and schema_version 2 JsonPipeline tests for the PropagateUncertainty command.
 */

#include "Diagnostics/Commands/PropagateUncertainty.hpp"
#include "Diagnostics/register_diagnostics_commands.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Identity/DeleteData.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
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
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

[[nodiscard]] std::shared_ptr<DataManager> makeKeypointDataManager(
        std::vector<double> const & angles_deg) {
    auto dm = std::make_shared<DataManager>();
    std::vector<int> times;
    times.reserve(angles_deg.size());
    for (std::size_t i = 0; i < angles_deg.size(); ++i) {
        times.push_back(static_cast<int>(i * 10));
    }
    auto const tf = std::make_shared<TimeFrame>(times);
    REQUIRE(dm->setTime(TimeKey("cam"), tf, true));

    auto kp1_b = PointData::builder();
    auto kp2_b = PointData::builder();
    auto kp3_b = PointData::builder();

    for (std::size_t t = 0; t < angles_deg.size(); ++t) {
        double const rad = angles_deg[t] * (std::numbers::pi / 180.0);
        float const vx = 100.0f;
        float const vy = 100.0f;
        float const lever = 40.0f;
        kp1_b.append(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{vx + lever, vy});
        kp2_b.append(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{vx, vy});
        kp3_b.append(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{
                        vx + static_cast<float>(lever * std::cos(rad)),
                        vy + static_cast<float>(lever * std::sin(rad))});
    }

    dm->setData<PointData>("kp1", std::move(kp1_b).build(tf), TimeKey("cam"));
    dm->setData<PointData>("kp2", std::move(kp2_b).build(tf), TimeKey("cam"));
    dm->setData<PointData>("kp3", std::move(kp3_b).build(tf), TimeKey("cam"));
    return dm;
}

}// namespace

TEST_CASE("PropagateUncertainty registers in CommandRegistry with annotated schema",
          "[Diagnostics][Commands]") {
    Neuralyzer::Diagnostics::register_diagnostics_commands();
    Neuralyzer::Diagnostics::register_diagnostics_commands();// idempotent

    auto const & reg = commands::CommandRegistry::instance();
    REQUIRE(reg.isKnown("PropagateUncertainty"));

    auto const info_opt = reg.commandInfo("PropagateUncertainty");
    REQUIRE(info_opt.has_value());
    if (info_opt.has_value()) {
        auto const & info = info_opt.value();
        CHECK(info.category == "diagnostics");
        CHECK_FALSE(info.supports_undo);
        CHECK(info.parameter_schema.field("target_key") != nullptr);
        CHECK(info.parameter_schema.field("output_key") != nullptr);
        CHECK(info.parameter_schema.field("output_draws_key") != nullptr);
        CHECK(info.parameter_schema.field("root_uncertainties") != nullptr);
        CHECK(info.parameter_schema.field("source_label") != nullptr);
    }
}

TEST_CASE("PropagateUncertainty runs end-to-end inside a schema_version 2 JsonPipeline and exports 2D summary + 3D draws",
          "[Diagnostics][Commands][JsonPipeline][Gate5a]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    Neuralyzer::Transforms::V2::register_transformsv2_commands();
    Neuralyzer::Diagnostics::register_diagnostics_commands();

    auto dm = makeKeypointDataManager({5.0, 90.0, 175.0});

    auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto const tmp_dir = std::filesystem::temp_directory_path() /
                         ("wt_propagate_uncertainty_cmd_" + std::to_string(stamp));
    std::filesystem::create_directories(tmp_dir);

    // Write TensorDesign JSON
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
    auto const design_path = tmp_dir / "keypoints_design.json";
    {
        std::ofstream out(design_path);
        REQUIRE(out.good());
        out << design.dump(2);
    }

    // Write TransformsV2 angle pipeline JSON
    using namespace Neuralyzer::Transforms::V2::Examples;
    auto const angle_pipe_path = tmp_dir / "angle_pipeline.json";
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
    REQUIRE(savePipelineDescriptorToFile(angle_pipe_path, desc));

    nlohmann::json const pipeline_json = {
            {"schema_version", 2},
            {"commands",
             nlohmann::json::array({
                     {
                             {"command_name", "BuildTensorDesign"},
                             {"parameters",
                              {
                                      {"output_key", "keypoints_table"},
                                      {"design_json_path", design_path.string()},
                                      {"materialize", true},
                              }},
                     },
                     {
                             {"command_name", "RunTransformsV2Pipeline"},
                             {"parameters",
                              {
                                      {"input_key", "keypoints_table"},
                                      {"output_key", "joint_angle"},
                                      {"pipeline_path", angle_pipe_path.string()},
                              }},
                     },
                     {
                             {"command_name", "PropagateUncertainty"},
                             {"parameters",
                              {
                                      {"target_key", "joint_angle"},
                                      {"strategy", "ensemble"},
                                      {"num_draws", 64},
                                      {"seed", 42},
                                      {"confidence_level", 0.95},
                                      {"root_uncertainties",
                                       nlohmann::json::array({
                                               {{"data_key", "kp1"}, {"isotropic_sd", 2.0}},
                                               {{"data_key", "kp2"}, {"isotropic_sd", 2.0}},
                                               {{"data_key", "kp3"}, {"isotropic_sd", 2.0}},
                                       })},
                                      {"output_key", "angle_ensemble_summary"},
                                      {"output_draws_key", "angle_ensemble_draws"},
                              }},
                     },
                     {
                             {"command_name", "PropagateUncertainty"},
                             {"parameters",
                              {
                                      {"target_key", "joint_angle"},
                                      {"strategy", "interval"},
                                      {"confidence_level", 0.95},
                                      {"root_uncertainties",
                                       nlohmann::json::array({
                                               {{"data_key", "kp1"}, {"isotropic_sd", 2.0}},
                                               {{"data_key", "kp2"}, {"isotropic_sd", 2.0}},
                                               {{"data_key", "kp3"}, {"isotropic_sd", 2.0}},
                                       })},
                                      {"output_key", "angle_interval_summary"},
                              }},
                     },
             })},
            {"saves",
             nlohmann::json::array({
                     {
                             {"data_key", "angle_ensemble_summary"},
                             {"format", "csv"},
                             {"path", "angle_ensemble_summary.csv"},
                     },
                     {
                             {"data_key", "angle_ensemble_draws"},
                             {"format", "numpy"},
                             {"path", "angle_ensemble_draws.npy"},
                     },
                     {
                             {"data_key", "angle_interval_summary"},
                             {"format", "csv"},
                             {"path", "angle_interval_summary.csv"},
                     },
             })},
    };

    auto const val = Neuralyzer::DataManagerPipeline::validateJsonPipeline(pipeline_json);
    INFO("Validation errors: " << (val.m_errors.empty() ? "(none)" : val.m_errors.front()));
    REQUIRE(val.m_valid);

    auto const run_res = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            *dm, pipeline_json, tmp_dir.string());
    INFO("Run error: " << run_res.m_error_message);
    REQUIRE(run_res.m_success);

    auto const summary = dm->getData<TensorData>("angle_ensemble_summary");
    REQUIRE(summary != nullptr);
    CHECK(summary->numRows() == 3);
    CHECK(summary->numColumns() == 5);
    CHECK(summary->columnNames() == std::vector<std::string>{"nominal", "lower", "upper", "sd", "bias"});
    CHECK_THAT(summary->row(1)[0], WithinAbs(90.0f, 1e-4f));
    CHECK(summary->row(1)[3] > 3.5f);

    auto const draws = dm->getData<TensorData>("angle_ensemble_draws");
    REQUIRE(draws != nullptr);
    CHECK(draws->shape() == std::vector<std::size_t>{64, 3, 1});

    auto const interval_summary = dm->getData<TensorData>("angle_interval_summary");
    REQUIRE(interval_summary != nullptr);
    CHECK(interval_summary->numRows() == 3);
    CHECK(interval_summary->numColumns() == 4);
    CHECK(interval_summary->columnNames() == std::vector<std::string>{"nominal", "lower", "upper", "sd"});
    CHECK_THAT(interval_summary->row(1)[3], WithinAbs(5.7296f, 0.02f));

    CHECK(std::filesystem::exists(tmp_dir / "angle_ensemble_summary.csv"));
    CHECK(std::filesystem::exists(tmp_dir / "angle_ensemble_draws.npy"));
    CHECK(std::filesystem::exists(tmp_dir / "angle_interval_summary.csv"));

    // Verify "PropagateUncertainty" OpNodes and EntityRegistry::findConsumerOps forward discovery
    auto * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    EntityId const angle_id = dm->resolveDataKey("joint_angle");
    EntityId const ens_summary_id = dm->resolveDataKey("angle_ensemble_summary");
    REQUIRE(angle_id.isValid());
    REQUIRE(ens_summary_id.isValid());

    auto const consumer_ops = reg->findConsumerOps(
            VersionedEntityId{.id = angle_id, .version = 0U}, "PropagateUncertainty");
    REQUIRE(consumer_ops.size() == 2U);

    // Producer OpNode on 2D summary links slot 0 -> joint_angle and slots 1..3 -> kp1..kp3
    auto const summary_prod = reg->findProducerOp(
            VersionedEntityId{.id = ens_summary_id, .version = 0U});
    REQUIRE(summary_prod.has_value());
    if (summary_prod.has_value()) {
        REQUIRE(summary_prod->inputs.size() == 4U);
        CHECK(summary_prod->inputs[0].source.id == angle_id);
        CHECK(summary_prod->steps.size() == 1U);
        CHECK(summary_prod->steps[0].operation_name == "PropagateUncertainty");
    }

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
}

TEST_CASE("PropagateUncertainty commits versioned OpNodes supporting sibling source_labels, RenameData, and automatic staleness filtering",
          "[Diagnostics][Commands][Provenance]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    Neuralyzer::Transforms::V2::register_transformsv2_commands();
    Neuralyzer::Diagnostics::register_diagnostics_commands();

    auto dm = makeKeypointDataManager({30.0, 90.0});
    commands::CommandContext ctx;
    ctx.data_manager = dm;

    auto const design_generic = rfl::json::read<rfl::Generic>(R"({
        "row_source": {"kind": "TimeFrame", "time_key": "cam"},
        "columns": [
            {"name": "kp1_x", "source_key": "kp1", "pipeline": {"steps": [{"step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "X", "reduction": "First"}}]}},
            {"name": "kp1_y", "source_key": "kp1", "pipeline": {"steps": [{"step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "Y", "reduction": "First"}}]}},
            {"name": "kp2_x", "source_key": "kp2", "pipeline": {"steps": [{"step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "X", "reduction": "First"}}]}},
            {"name": "kp2_y", "source_key": "kp2", "pipeline": {"steps": [{"step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "Y", "reduction": "First"}}]}},
            {"name": "kp3_x", "source_key": "kp3", "pipeline": {"steps": [{"step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "X", "reduction": "First"}}]}},
            {"name": "kp3_y", "source_key": "kp3", "pipeline": {"steps": [{"step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": {"coordinate": "Y", "reduction": "First"}}]}}
        ]
    })");
    REQUIRE(design_generic);

    commands::BuildTensorDesignParams build_params;
    build_params.output_key = "keypoints_table";
    build_params.inline_design = design_generic.value();
    build_params.materialize = true;
    auto const build_res = commands::BuildTensorDesign(std::move(build_params)).execute(ctx);
    REQUIRE(build_res.success);

    auto const angle_pipe = rfl::json::read<rfl::Generic>(R"({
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
    })");
    REQUIRE(angle_pipe);
    REQUIRE(commands::RunTransformsV2Pipeline(commands::RunTransformsV2PipelineParams{
                                                      .input_key = "keypoints_table",
                                                      .output_key = "joint_angle",
                                                      .inline_pipeline = angle_pipe.value()})
                    .execute(ctx)
                    .success);

    // Commit two sibling uncertainty budgets on the same target revision
    REQUIRE(commands::PropagateUncertainty(commands::PropagateUncertaintyParams{
                                                   .target_key = "joint_angle",
                                                   .strategy = "ensemble",
                                                   .num_draws = 32,
                                                   .seed = 11,
                                                   .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.5}},
                                                   .output_key = "angle_meas_summary",
                                                   .output_draws_key = "angle_meas_draws",
                                                   .source_label = "input_measurement"})
                    .execute(ctx)
                    .success);

    REQUIRE(commands::PropagateUncertainty(commands::PropagateUncertaintyParams{
                                                   .target_key = "joint_angle",
                                                   .strategy = "interval",
                                                   .root_uncertainties = {{.data_key = "kp2", .isotropic_sd = 0.5, .shared_offset_sd = 1.5}},
                                                   .output_key = "angle_calib_summary",
                                                   .source_label = "landmark_calibration"})
                    .execute(ctx)
                    .success);

    auto * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    EntityId const angle_id = dm->resolveDataKey("joint_angle");

    auto ops = reg->findConsumerOps(
            VersionedEntityId{.id = angle_id, .version = 0U}, "PropagateUncertainty");
    REQUIRE(ops.size() == 2U);
    auto const parsed_0 =
            rfl::json::read<commands::PropagateUncertaintyParams>(ops[0].steps[0].params_json);
    auto const parsed_1 =
            rfl::json::read<commands::PropagateUncertaintyParams>(ops[1].steps[0].params_json);
    REQUIRE(parsed_0);
    REQUIRE(parsed_1);
    CHECK(parsed_0->source_label == "input_measurement");
    CHECK(parsed_1->source_label == "landmark_calibration");

    // RenameData on target and summary preserves VersionedEntityId consumer discovery
    REQUIRE(commands::RenameData(commands::RenameDataParams{"joint_angle", "joint_angle_renamed"})
                    .execute(ctx)
                    .success);
    REQUIRE(commands::RenameData(
                    commands::RenameDataParams{"angle_meas_summary", "meas_summary_renamed"})
                    .execute(ctx)
                    .success);
    CHECK(reg->findConsumerOps(
                     VersionedEntityId{.id = angle_id, .version = 0U}, "PropagateUncertainty")
                  .size() == 2U);

    // Deleting the optional 3D draws cube keeps the 2D summary OpNode discoverable
    REQUIRE(commands::DeleteData(commands::DeleteDataParams{"angle_meas_draws"})
                    .execute(ctx)
                    .success);
    CHECK(reg->findConsumerOps(
                     VersionedEntityId{.id = angle_id, .version = 0U}, "PropagateUncertainty")
                  .size() == 2U);

    // Deleting the 2D summary retires that budget while keeping the sibling budget live
    REQUIRE(commands::DeleteData(commands::DeleteDataParams{"meas_summary_renamed"})
                    .execute(ctx)
                    .success);
    ops = reg->findConsumerOps(
            VersionedEntityId{.id = angle_id, .version = 0U}, "PropagateUncertainty");
    REQUIRE(ops.size() == 1U);

    // Wholesale-replacing joint_angle_renamed mints a fresh ContainerEntity with 0 stale uncertainty consumers
    REQUIRE(commands::RunTransformsV2Pipeline(commands::RunTransformsV2PipelineParams{
                                                      .input_key = "keypoints_table",
                                                      .output_key = "joint_angle_renamed",
                                                      .inline_pipeline = angle_pipe.value()})
                    .execute(ctx)
                    .success);
    EntityId const new_angle_id = dm->resolveDataKey("joint_angle_renamed");
    CHECK(new_angle_id != angle_id);
    CHECK(reg->findConsumerOps(
                     VersionedEntityId{.id = new_angle_id, .version = 0U}, "PropagateUncertainty")
                  .empty());
    CHECK(reg->findConsumerOps(
                     VersionedEntityId{.id = angle_id, .version = 0U}, "PropagateUncertainty")
                  .empty());
}

TEST_CASE("PropagateUncertainty rejects invalid parameter configurations cleanly",
          "[Diagnostics][Commands][error]") {
    auto dm = makeKeypointDataManager({90.0});
    commands::CommandContext ctx;
    ctx.data_manager = dm;

    SECTION("Unsupported strategy") {
        commands::PropagateUncertainty cmd(commands::PropagateUncertaintyParams{
                .target_key = "kp1",
                .strategy = "unknown_strategy",
                .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.0}},
                .output_key = "out",
        });
        CHECK_FALSE(cmd.execute(ctx).success);
    }

    SECTION("No output keys configured") {
        commands::PropagateUncertainty cmd(commands::PropagateUncertaintyParams{
                .target_key = "kp1",
                .strategy = "ensemble",
                .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.0}},
                .output_key = "",
                .output_draws_key = std::nullopt,
        });
        CHECK_FALSE(cmd.execute(ctx).success);
    }

    SECTION("Missing target key") {
        commands::PropagateUncertainty cmd(commands::PropagateUncertaintyParams{
                .target_key = "nonexistent",
                .strategy = "ensemble",
                .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.0}},
                .output_key = "out",
        });
        CHECK_FALSE(cmd.execute(ctx).success);
    }

    SECTION("Identical output_key and output_draws_key or empty source_label or negative shared_offset_sd") {
        CHECK_FALSE(commands::PropagateUncertainty(commands::PropagateUncertaintyParams{
                                                           .target_key = "kp1",
                                                           .strategy = "ensemble",
                                                           .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.0}},
                                                           .output_key = "dup_out",
                                                           .output_draws_key = "dup_out"})
                            .execute(ctx)
                            .success);

        CHECK_FALSE(commands::PropagateUncertainty(commands::PropagateUncertaintyParams{
                                                           .target_key = "kp1",
                                                           .strategy = "ensemble",
                                                           .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.0}},
                                                           .output_key = "out",
                                                           .source_label = ""})
                            .execute(ctx)
                            .success);

        CHECK_FALSE(commands::PropagateUncertainty(commands::PropagateUncertaintyParams{
                                                           .target_key = "kp1",
                                                           .strategy = "ensemble",
                                                           .root_uncertainties = {{.data_key = "kp1", .isotropic_sd = 1.0, .shared_offset_sd = -0.1}},
                                                           .output_key = "out"})
                            .execute(ctx)
                            .success);
    }
}

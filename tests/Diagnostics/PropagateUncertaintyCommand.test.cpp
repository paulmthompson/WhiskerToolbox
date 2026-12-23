/**
 * @file PropagateUncertaintyCommand.test.cpp
 * @brief Unit and schema_version 2 JsonPipeline tests for the PropagateUncertainty command.
 */

#include "Diagnostics/Commands/PropagateUncertainty.hpp"
#include "Diagnostics/register_diagnostics_commands.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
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

    auto kp1 = std::make_shared<PointData>();
    auto kp2 = std::make_shared<PointData>();
    auto kp3 = std::make_shared<PointData>();
    kp1->setTimeFrame(tf);
    kp2->setTimeFrame(tf);
    kp3->setTimeFrame(tf);

    for (std::size_t t = 0; t < angles_deg.size(); ++t) {
        double const rad = angles_deg[t] * (std::numbers::pi / 180.0);
        float const vx = 100.0f;
        float const vy = 100.0f;
        float const lever = 40.0f;
        kp1->addAtTime(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{vx + lever, vy},
                NotifyObservers::No);
        kp2->addAtTime(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{vx, vy},
                NotifyObservers::No);
        kp3->addAtTime(
                TimeFrameIndex(static_cast<std::int64_t>(t)),
                Point2D<float>{
                        vx + static_cast<float>(lever * std::cos(rad)),
                        vy + static_cast<float>(lever * std::sin(rad))},
                NotifyObservers::No);
    }

    dm->setData<PointData>("kp1", kp1, TimeKey("cam"));
    dm->setData<PointData>("kp2", kp2, TimeKey("cam"));
    dm->setData<PointData>("kp3", kp3, TimeKey("cam"));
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
            {"row_source", {{"row_type", "derived_from_source"}, {"data_key", "kp1"}}},
            {"columns", nlohmann::json::array({
                                {{"name", "kp1_x"}, {"source_key", "kp1"}, {"pipeline_json", x_pipe.dump()}},
                                {{"name", "kp1_y"}, {"source_key", "kp1"}, {"pipeline_json", y_pipe.dump()}},
                                {{"name", "kp2_x"}, {"source_key", "kp2"}, {"pipeline_json", x_pipe.dump()}},
                                {{"name", "kp2_y"}, {"source_key", "kp2"}, {"pipeline_json", y_pipe.dump()}},
                                {{"name", "kp3_x"}, {"source_key", "kp3"}, {"pipeline_json", x_pipe.dump()}},
                                {{"name", "kp3_y"}, {"source_key", "kp3"}, {"pipeline_json", y_pipe.dump()}},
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

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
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
}

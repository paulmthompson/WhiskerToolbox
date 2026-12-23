/**
 * @file test_build_tensor_design_command.cpp
 * @brief Unit and integration tests for the BuildTensorDesign headless command.
 */
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageBase.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

std::shared_ptr<DataManager> makeThreeKeypointDataManager() {
    auto dm = std::make_shared<DataManager>();
    std::vector<int> times{0, 1, 2, 3, 4};
    REQUIRE(dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), true));

    auto kp1 = std::make_shared<PointData>();
    auto kp2 = std::make_shared<PointData>();
    auto kp3 = std::make_shared<PointData>();
    for (int t = 0; t < 4; ++t) {
        auto const ft = static_cast<float>(t);
        kp1->addAtTime(TimeFrameIndex{t}, Point2D<float>{10.0f + ft, 20.0f + ft}, NotifyObservers::No);
        kp2->addAtTime(TimeFrameIndex{t}, Point2D<float>{30.0f + ft, 40.0f + ft}, NotifyObservers::No);
        kp3->addAtTime(TimeFrameIndex{t}, Point2D<float>{50.0f + ft, 60.0f + ft}, NotifyObservers::No);
    }
    dm->setData<PointData>("kp1", kp1, TimeKey("time"));
    dm->setData<PointData>("kp2", kp2, TimeKey("time"));
    dm->setData<PointData>("kp3", kp3, TimeKey("time"));
    return dm;
}

std::string makeThreeKeypointDesignJson() {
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
    return design.dump();
}

}// namespace

TEST_CASE("BuildTensorDesign registers in CommandRegistry with annotated schema",
          "[TensorDesign][Commands]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    // Idempotent second call
    Neuralyzer::TensorDesign::register_tensordesign_commands();

    auto const & reg = commands::CommandRegistry::instance();
    REQUIRE(reg.isKnown("BuildTensorDesign"));

    auto const info_opt = reg.commandInfo("BuildTensorDesign");
    REQUIRE(info_opt.has_value());
    auto const & info = info_opt.value();
    CHECK(info.category == "tensors");
    CHECK(info.parameter_schema.field("output_key") != nullptr);
    CHECK(info.parameter_schema.field("design_json_path") != nullptr);
    CHECK(info.parameter_schema.field("inline_design_json") != nullptr);
    CHECK(info.parameter_schema.field("materialize") != nullptr);
    for (auto const & field: info.parameter_schema.fields) {
        CHECK_FALSE(field.tooltip.empty());
    }
}

TEST_CASE("BuildTensorDesign assembles 6-column TensorData from 3 PointData keys and commits OpNode",
          "[TensorDesign][Commands]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    auto dm = makeThreeKeypointDataManager();

    commands::BuildTensorDesignParams params;
    params.output_key = "keypoints_table";
    params.inline_design_json = makeThreeKeypointDesignJson();
    params.materialize = true;

    commands::BuildTensorDesign cmd(params);
    commands::CommandContext ctx;
    ctx.data_manager = dm;

    auto const res = cmd.execute(ctx);
    INFO("Error: " << res.error_message);
    REQUIRE(res.success);
    REQUIRE(res.affected_keys == std::vector<std::string>{"keypoints_table"});

    auto const tensor = dm->getData<TensorData>("keypoints_table");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == 4);
    REQUIRE(tensor->numColumns() == 6);
    CHECK(tensor->storage().getStorageType() == TensorStorageType::Armadillo);
    CHECK(tensor->columnNames() ==
          std::vector<std::string>{"kp1_x", "kp1_y", "kp2_x", "kp2_y", "kp3_x", "kp3_y"});

    for (std::size_t r = 0; r < 4; ++r) {
        auto const row = tensor->row(r);
        auto const ft = static_cast<float>(r);
        CHECK_THAT(row[0], WithinAbs(10.0f + ft, 1e-5));
        CHECK_THAT(row[1], WithinAbs(20.0f + ft, 1e-5));
        CHECK_THAT(row[2], WithinAbs(30.0f + ft, 1e-5));
        CHECK_THAT(row[3], WithinAbs(40.0f + ft, 1e-5));
        CHECK_THAT(row[4], WithinAbs(50.0f + ft, 1e-5));
        CHECK_THAT(row[5], WithinAbs(60.0f + ft, 1e-5));
    }

    // Verify ProvenanceDag recorded the multi-input TensorDesign OpNode
    EntityId const tensor_cid = tensor->containerId();
    REQUIRE(tensor_cid != EntityId{0});
    auto const producer = dm->getEntityRegistry()->findProducerOp(
            VersionedEntityId{.id = tensor_cid, .version = 0U});
    REQUIRE(producer.has_value());
    CHECK(producer.value().inputs.size() >= 3);
}

TEST_CASE("BuildTensorDesign loads design JSON from file and works in schema_version 2 JsonPipeline",
          "[TensorDesign][Commands][JsonPipeline]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    auto dm = makeThreeKeypointDataManager();

    auto const tmp_dir = std::filesystem::temp_directory_path() / "wt_build_tensor_design_cmd";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    std::filesystem::create_directories(tmp_dir);

    auto const design_path = tmp_dir / "three_kp_design.json";
    {
        std::ofstream out(design_path);
        REQUIRE(out.good());
        out << makeThreeKeypointDesignJson();
    }

    nlohmann::json const pipeline_json = {
            {"schema_version", 2},
            {"commands", nlohmann::json::array({{
                                 {"command_name", "BuildTensorDesign"},
                                 {"parameters",
                                  {
                                          {"output_key", "kp_from_file"},
                                          {"design_json_path", design_path.string()},
                                          {"materialize", false},
                                  }},
                         }})},
    };

    auto const val = Neuralyzer::DataManagerPipeline::validateJsonPipeline(pipeline_json);
    INFO("Validation errors: " << (val.m_errors.empty() ? "(none)" : val.m_errors.front()));
    REQUIRE(val.m_valid);

    auto const run_res = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            *dm, pipeline_json, tmp_dir.string());
    INFO("Run error: " << run_res.m_error_message);
    REQUIRE(run_res.m_success);

    auto const tensor = dm->getData<TensorData>("kp_from_file");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == 4);
    REQUIRE(tensor->numColumns() == 6);
    CHECK_THAT(tensor->row(3)[4], WithinAbs(53.0f, 1e-5));

    std::filesystem::remove_all(tmp_dir, ec);
}

TEST_CASE("BuildTensorDesign rejects invalid parameter combinations cleanly",
          "[TensorDesign][Commands][error]") {
    auto dm = makeThreeKeypointDataManager();
    commands::CommandContext ctx;
    ctx.data_manager = dm;

    SECTION("Neither design_json_path nor inline_design_json provided") {
        commands::BuildTensorDesign cmd(commands::BuildTensorDesignParams{.output_key = "out"});
        CHECK_FALSE(cmd.execute(ctx).success);
    }

    SECTION("Both design_json_path and inline_design_json provided") {
        commands::BuildTensorDesignParams p;
        p.output_key = "out";
        p.design_json_path = "a.json";
        p.inline_design_json = "{}";
        commands::BuildTensorDesign cmd(std::move(p));
        CHECK_FALSE(cmd.execute(ctx).success);
    }

    SECTION("Missing design file") {
        commands::BuildTensorDesignParams p;
        p.output_key = "out";
        p.design_json_path = "/nonexistent/path/design.json";
        commands::BuildTensorDesign cmd(std::move(p));
        CHECK_FALSE(cmd.execute(ctx).success);
    }
}

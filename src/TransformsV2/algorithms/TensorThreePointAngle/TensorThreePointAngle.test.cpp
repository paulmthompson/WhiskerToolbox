/**
 * @file TensorThreePointAngle.test.cpp
 * @brief Unit and pipeline-integration tests for TensorThreePointAngle.
 */

#include "algorithms/TensorThreePointAngle/TensorThreePointAngle.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/DenseTensorStorage.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/io/PipelineLibrary.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;
using Catch::Matchers::WithinAbs;

namespace {

[[nodiscard]] TensorData makeKeypointTensorArmadillo(
        std::vector<float> const & flat_row_major,
        std::size_t num_rows,
        std::shared_ptr<TimeIndexStorage> time_storage,
        std::shared_ptr<TimeFrame> time_frame,
        std::vector<std::string> col_names = {"kp1_x", "kp1_y", "kp2_x", "kp2_y", "kp3_x", "kp3_y"}) {
    std::size_t const num_cols = col_names.size();
    return TensorData::createTimeSeries2D(
            flat_row_major,
            num_rows,
            num_cols,
            std::move(time_storage),
            std::move(time_frame),
            std::move(col_names));
}

}// namespace

TEST_CASE("TensorThreePointAngle computes unsigned, signed, and degenerate rows accurately",
          "[TransformsV2][TensorThreePointAngle]") {
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50});
    auto const ts = std::make_shared<SparseTimeIndexStorage>(
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex(0),
                    TimeFrameIndex(1),
                    TimeFrameIndex(2),
                    TimeFrameIndex(3),
                    TimeFrameIndex(4),
                    TimeFrameIndex(5)});

    // Rows:
    // 0: 0 deg    (1,0) - (0,0) - (2,0)
    // 1: 45 deg   (1,0) - (0,0) - (1,1)
    // 2: 90 CCW   (1,0) - (0,0) - (0,1)
    // 3: 90 CW    (1,0) - (0,0) - (0,-1)
    // 4: 180 deg  (1,0) - (0,0) - (-1,0)
    // 5: degen    (0,0) - (0,0) - (1,0)
    std::vector<float> const data = {
            1.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f,
            1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f,
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f,
            1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};

    auto const tensor = makeKeypointTensorArmadillo(data, 6, ts, tf);
    ComputeContext const ctx;

    SECTION("Unsigned angles [0, 180]") {
        TensorThreePointAngleParams const params{};
        auto const result = tensorThreePointAngle(tensor, params, ctx);
        REQUIRE(result != nullptr);
        REQUIRE(result->getNumSamples() == 6);
        REQUIRE(result->getTimeFrame() == tf);
        REQUIRE(result->getTimeStorage() == ts);

        auto const values = result->getAnalogTimeSeries();
        REQUIRE(values.size() == 6);
        CHECK_THAT(values[0], WithinAbs(0.0f, 1e-4f));
        CHECK_THAT(values[1], WithinAbs(45.0f, 1e-4f));
        CHECK_THAT(values[2], WithinAbs(90.0f, 1e-4f));
        CHECK_THAT(values[3], WithinAbs(90.0f, 1e-4f));
        CHECK_THAT(values[4], WithinAbs(180.0f, 1e-4f));
        CHECK(std::isnan(values[5]));
    }

    SECTION("Signed angles (-180, 180]") {
        TensorThreePointAngleParams params{};
        params.signed_angle = true;
        auto const result = tensorThreePointAngle(tensor, params, ctx);
        REQUIRE(result != nullptr);

        auto const values = result->getAnalogTimeSeries();
        REQUIRE(values.size() == 6);
        CHECK_THAT(values[0], WithinAbs(0.0f, 1e-4f));
        CHECK_THAT(values[1], WithinAbs(45.0f, 1e-4f));
        CHECK_THAT(values[2], WithinAbs(90.0f, 1e-4f));
        CHECK_THAT(values[3], WithinAbs(-90.0f, 1e-4f));
        CHECK_THAT(values[4], WithinAbs(180.0f, 1e-4f));
        CHECK(std::isnan(values[5]));
    }
}

TEST_CASE("TensorThreePointAngle supports Dense and Lazy tensor storage backends",
          "[TransformsV2][TensorThreePointAngle][storage]") {
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10});
    auto const ts = TimeIndexStorageFactory::createDenseFromZero(2);
    ComputeContext const ctx;
    TensorThreePointAngleParams const params{};

    SECTION("DenseTensorStorage backend") {
        std::vector<float> const row_major = {
                1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,  // 90 deg
                1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f};// 180 deg
        DenseTensorStorage dense(row_major, {2, 6});
        TensorStorageWrapper wrapper(std::move(dense));
        auto const tensor = TensorData::createTimeSeries2DFromStorage(
                std::move(wrapper), ts, tf,
                {"kp1_x", "kp1_y", "kp2_x", "kp2_y", "kp3_x", "kp3_y"});

        auto const result = tensorThreePointAngle(tensor, params, ctx);
        REQUIRE(result != nullptr);
        auto const values = result->getAnalogTimeSeries();
        REQUIRE(values.size() == 2);
        CHECK_THAT(values[0], WithinAbs(90.0f, 1e-4f));
        CHECK_THAT(values[1], WithinAbs(180.0f, 1e-4f));
    }

    SECTION("LazyColumnTensorStorage backend") {
        std::vector<ColumnSource> cols = {
                {"kp1_x", []() { return std::vector<float>{1.0f, 1.0f}; }},
                {"kp1_y", []() { return std::vector<float>{0.0f, 0.0f}; }},
                {"kp2_x", []() { return std::vector<float>{0.0f, 0.0f}; }},
                {"kp2_y", []() { return std::vector<float>{0.0f, 0.0f}; }},
                {"kp3_x", []() { return std::vector<float>{0.0f, 1.0f}; }},
                {"kp3_y", []() { return std::vector<float>{1.0f, 1.0f}; }},
        };
        auto const tensor = TensorData::createFromLazyColumns(
                2, std::move(cols), RowDescriptor::fromTimeIndices(ts, tf));

        auto const result = tensorThreePointAngle(tensor, params, ctx);
        REQUIRE(result != nullptr);
        auto const values = result->getAnalogTimeSeries();
        REQUIRE(values.size() == 2);
        CHECK_THAT(values[0], WithinAbs(90.0f, 1e-4f));
        CHECK_THAT(values[1], WithinAbs(45.0f, 1e-4f));
    }
}

TEST_CASE("TensorThreePointAngle validates input rank, column names, and degenerate_eps",
          "[TransformsV2][TensorThreePointAngle][error]") {
    ComputeContext const ctx;

    SECTION("Non-2D tensor returns nullptr") {
        auto const tensor_3d = TensorData::createND(
                std::vector<float>(12, 1.0f),
                {AxisDescriptor{.name = "slice", .size = 2},
                 AxisDescriptor{.name = "row", .size = 2},
                 AxisDescriptor{.name = "col", .size = 3}});
        CHECK(tensorThreePointAngle(tensor_3d, TensorThreePointAngleParams{}, ctx) == nullptr);
    }

    SECTION("Missing column returns nullptr") {
        auto const tensor = TensorData::createOrdinal2D(
                std::vector<float>{1.0f, 2.0f}, 1, 2, {"kp1_x", "kp1_y"});
        CHECK(tensorThreePointAngle(tensor, TensorThreePointAngleParams{}, ctx) == nullptr);
    }

    SECTION("Negative or NaN degenerate_eps returns nullptr") {
        auto const tensor = TensorData::createOrdinal2D(
                std::vector<float>{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
                1, 6, {"kp1_x", "kp1_y", "kp2_x", "kp2_y", "kp3_x", "kp3_y"});

        TensorThreePointAngleParams neg_eps{};
        neg_eps.degenerate_eps = -0.1f;
        CHECK(tensorThreePointAngle(tensor, neg_eps, ctx) == nullptr);

        TensorThreePointAngleParams nan_eps{};
        nan_eps.degenerate_eps = std::numeric_limits<float>::quiet_NaN();
        CHECK(tensorThreePointAngle(tensor, nan_eps, ctx) == nullptr);
    }

    SECTION("Timed non-TimeFrameIndex tensors return nullptr instead of fabricating timestamps") {
        auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300});
        std::vector<float> const row = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        std::vector<std::string> const cols = {"kp1_x", "kp1_y", "kp2_x", "kp2_y", "kp3_x", "kp3_y"};

        auto clock_bound_ordinal = TensorData::createOrdinal2D(row, 1, 6, cols);
        clock_bound_ordinal.setTimeFrame(tf);
        CHECK(tensorThreePointAngle(clock_bound_ordinal, TensorThreePointAngleParams{}, ctx) == nullptr);

        auto const interval_tensor = TensorData::createFromIntervals(
                row, 1, 6, {TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{3}}}, tf, cols);
        CHECK(tensorThreePointAngle(interval_tensor, TensorThreePointAngleParams{}, ctx) == nullptr);

        auto const entity_tensor =
                TensorData::createFromEntityIds(row, 1, 6, {EntityId{7U}}, tf, cols);
        CHECK(tensorThreePointAngle(entity_tensor, TensorThreePointAngleParams{}, ctx) == nullptr);

        auto const untimed_ordinal = TensorData::createOrdinal2D(row, 1, 6, cols);
        auto const untimed_res =
                tensorThreePointAngle(untimed_ordinal, TensorThreePointAngleParams{}, ctx);
        REQUIRE(untimed_res != nullptr);
        CHECK(untimed_res->getTimeFrame() == nullptr);
    }
}

TEST_CASE("TensorThreePointAngle is registered with schema hints and pointwise coupling",
          "[TransformsV2][TensorThreePointAngle][registration]") {
    auto const & reg = ElementRegistry::instance();
    REQUIRE(reg.isContainerTransform("TensorThreePointAngle"));

    auto const * meta = reg.getContainerMetadata("TensorThreePointAngle");
    REQUIRE(meta != nullptr);
    CHECK(meta->input_container_type == std::type_index(typeid(TensorData)));
    CHECK(meta->output_container_type == std::type_index(typeid(AnalogTimeSeries)));
    CHECK(meta->is_deterministic);

    auto const schema = parameter_schema::detail::extractParameterSchema<TensorThreePointAngleParams>(
            annotateTensorThreePointAngleSchema);
    REQUIRE(schema.field("x1_column") != nullptr);
    REQUIRE(schema.field("degenerate_eps") != nullptr);
    CHECK(schema.field("degenerate_eps")->min_value == 0.0);

    auto const stencil = TransformCouplingCatalog::instance().resolveStencil(
            "TensorThreePointAngle", "{}");
    CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::PointwiseCoupling>(stencil));

    auto const cmd_info = commands::CommandRegistry::instance().commandInfo("RunTransformsV2Pipeline");
    REQUIRE(cmd_info.has_value());
    auto const & types = cmd_info.value().supported_data_types;// NOLINT(bugprone-unchecked-optional-access)
    CHECK(std::ranges::find(types, "TensorData") != types.end());
}

TEST_CASE("TensorThreePointAngle executes via RunTransformsV2Pipeline after BuildTensorDesign and records 2-hop provenance",
          "[TransformsV2][TensorThreePointAngle][RunTransformsV2Pipeline][provenance]") {
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    Neuralyzer::Transforms::V2::register_transformsv2_commands();

    auto dm = std::make_shared<DataManager>();
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20});
    dm->setTime(TimeKey("cam"), tf);

    auto kp1_b = PointData::builder();
    auto kp2_b = PointData::builder();
    auto kp3_b = PointData::builder();

    // Frame 0: 90 deg, Frame 1: 45 deg, Frame 2: 180 deg
    kp1_b.append(TimeFrameIndex(0), Point2D<float>{1.0f, 0.0f});
    kp2_b.append(TimeFrameIndex(0), Point2D<float>{0.0f, 0.0f});
    kp3_b.append(TimeFrameIndex(0), Point2D<float>{0.0f, 1.0f});

    kp1_b.append(TimeFrameIndex(1), Point2D<float>{1.0f, 0.0f});
    kp2_b.append(TimeFrameIndex(1), Point2D<float>{0.0f, 0.0f});
    kp3_b.append(TimeFrameIndex(1), Point2D<float>{1.0f, 1.0f});

    kp1_b.append(TimeFrameIndex(2), Point2D<float>{1.0f, 0.0f});
    kp2_b.append(TimeFrameIndex(2), Point2D<float>{0.0f, 0.0f});
    kp3_b.append(TimeFrameIndex(2), Point2D<float>{-1.0f, 0.0f});

    dm->setData<PointData>("kp1", std::move(kp1_b).build(tf), TimeKey("cam"));
    dm->setData<PointData>("kp2", std::move(kp2_b).build(tf), TimeKey("cam"));
    dm->setData<PointData>("kp3", std::move(kp3_b).build(tf), TimeKey("cam"));

    // Hop 1: BuildTensorDesign -> keypoints_table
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
    std::string const design_json = design.dump();

    commands::CommandContext ctx;
    ctx.data_manager = dm;

    commands::BuildTensorDesignParams build_params;
    build_params.output_key = "keypoints_table";
    build_params.inline_design_json = design_json;
    build_params.materialize = true;
    commands::BuildTensorDesign build_cmd(std::move(build_params));
    auto const build_res = build_cmd.execute(ctx);
    INFO("BuildTensorDesign error: " << build_res.error_message);
    REQUIRE(build_res.success);

    // Write saved TransformsV2 pipeline JSON
    auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto const tmp_dir = std::filesystem::temp_directory_path() /
                         ("wt_tensor_three_point_angle_" + std::to_string(stamp));
    std::filesystem::create_directories(tmp_dir);
    auto const pipeline_path = tmp_dir / "angle_pipeline.json";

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

    // Hop 2: RunTransformsV2Pipeline (keypoints_table -> joint_angle)
    commands::RunTransformsV2Pipeline angle_cmd(commands::RunTransformsV2PipelineParams{
            .input_key = "keypoints_table",
            .output_key = "joint_angle",
            .pipeline_path = pipeline_path.string()});
    auto const angle_res = angle_cmd.execute(ctx);
    INFO("RunTransformsV2Pipeline error: " << angle_res.error_message);
    REQUIRE(angle_res.success);

    auto const angle = dm->getData<AnalogTimeSeries>("joint_angle");
    REQUIRE(angle != nullptr);
    auto const values = angle->getAnalogTimeSeries();
    REQUIRE(values.size() == 3);
    CHECK_THAT(values[0], WithinAbs(90.0f, 1e-4f));
    CHECK_THAT(values[1], WithinAbs(45.0f, 1e-4f));
    CHECK_THAT(values[2], WithinAbs(180.0f, 1e-4f));

    // Verify 2-hop ProvenanceDag: joint_angle -> keypoints_table -> {kp1, kp2, kp3}
    auto const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);

    EntityId const angle_cid = angle->containerId();
    auto const table = dm->getData<TensorData>("keypoints_table");
    REQUIRE(table != nullptr);
    EntityId const table_cid = table->containerId();

    REQUIRE(angle_cid != EntityId{0});
    REQUIRE(table_cid != EntityId{0});

    auto const angle_op = reg->findProducerOp(VersionedEntityId{.id = angle_cid, .version = 0U});
    REQUIRE(angle_op.has_value());
    REQUIRE_FALSE(angle_op.value().inputs.empty());               // NOLINT(bugprone-unchecked-optional-access)
    CHECK(angle_op.value().inputs.front().source.id == table_cid);// NOLINT(bugprone-unchecked-optional-access)

    auto const table_op = reg->findProducerOp(VersionedEntityId{.id = table_cid, .version = 0U});
    REQUIRE(table_op.has_value());
    CHECK(table_op.value().inputs.size() >= 3);// NOLINT(bugprone-unchecked-optional-access)

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
}

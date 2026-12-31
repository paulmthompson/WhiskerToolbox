/**
 * @file test_compiled_tensor_design_plan.cpp
 * @brief Unit tests for `CompiledTensorDesignPlan` across `DataContainer` and `TimeFrame` row sources
 */
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignShadowReplay.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TensorDesign/detail/CompiledDesignCore.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/algorithms/TensorThreePointAngle/TensorThreePointAngle.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace Neuralyzer::TensorDesign;
using Catch::Matchers::WithinAbs;

namespace {

[[nodiscard]] DesignSpec mustParseSpec(char const * json) {
    auto res = parseDesignSpecJson(json);
    REQUIRE(res.has_value());
    return std::move(res.value());
}

}// namespace

TEST_CASE("CompiledTensorDesignPlan - LineData, MaskData, PointData, and Event rows derive RowType::EntityId",
          "[TensorDesign][CompiledTensorDesignPlan][DataContainer]") {
    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000});
    auto const lfp_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));
    REQUIRE(dm.setTime(TimeKey("lfp_clk"), lfp_tf, true));

    dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera"));
    auto whiskers = dm.getData<LineData>("whiskers");
    whiskers->addAtTime(
            ClockTicks{1000},
            Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}},
            NotifyObservers::No);
    whiskers->addAtTime(
            ClockTicks{3000},
            Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 12.0f}}},
            NotifyObservers::No);

    auto lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{5.0f, 15.0f, 25.0f, 35.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
    dm.setData<AnalogTimeSeries>("lfp", lfp, TimeKey("lfp_clk"));

    auto const spec = mustParseSpec(R"({
        "tensor_key": "whisker_features",
        "row_source": { "kind": "DataContainer", "data_key": "whiskers" },
        "columns": [
            {
                "name": "length",
                "pipeline": {
                    "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
                }
            },
            {
                "name": "lfp_at_frame",
                "pipeline": {
                    "steps": [
                        { "step_id": "ts",  "transform_name": "EntityTimestamp", "parameters": { "offset": 0 } },
                        { "step_id": "smp", "transform_name": "SampleAtTick",    "parameters": { "source_key": "lfp" } }
                    ]
                }
            }
        ]
    })");

    auto const row_desc = CompiledTensorDesignPlan::describeRowSource(dm, spec.row_source);
    REQUIRE(row_desc.has_value());
    CHECK(row_desc->entity_kind == EntityKind::LineEntity);

    auto plan_res = CompiledTensorDesignPlan::compile(dm, spec);
    REQUIRE(plan_res.has_value());
    auto const & plan = *plan_res;
    CHECK(plan.rowInputDescriptor().entity_kind == EntityKind::LineEntity);
    CHECK(plan.expandedColumnNames() == std::vector<std::string>{"length", "lfp_at_frame"});

    auto lazy_res = plan.buildLazy(dm);
    REQUIRE(lazy_res.has_value());
    TensorData & lazy_tensor = *lazy_res;
    CHECK(lazy_tensor.rowType() == ::RowType::EntityId);
    REQUIRE(lazy_tensor.numRows() == 2U);
    REQUIRE(lazy_tensor.numColumns() == 2U);

    auto const len_col = lazy_tensor.getColumn("length");
    CHECK_THAT(len_col[0], WithinAbs(5.0f, 1e-4));
    CHECK_THAT(len_col[1], WithinAbs(12.0f, 1e-4));

    auto const lfp_col = lazy_tensor.getColumn("lfp_at_frame");
    CHECK_THAT(lfp_col[0], WithinAbs(15.0f, 1e-4));
    CHECK_THAT(lfp_col[1], WithinAbs(35.0f, 1e-4));

    // Materialized evaluation matches lazy evaluation bit-for-bit
    auto mat_res = plan.materialize(dm);
    REQUIRE(mat_res.has_value());
    CHECK(mat_res->rowType() == ::RowType::EntityId);
    CHECK(mat_res->getColumn("length") == len_col);
    CHECK(mat_res->getColumn("lfp_at_frame") == lfp_col);

    // Ephemeral widget counterfactual draw via plan.materialize(overlay) without OpNode registration
    OverlayPayloadProvider lfp_overlay(&dm);
    auto perturbed_lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{50.0f, 150.0f, 250.0f, 350.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
    perturbed_lfp->setTimeFrame(lfp_tf);
    lfp_overlay.putPayload(
            dm.getEntityRegistry()->versionedId(dm.resolveDataKey("lfp")),
            DataTypeVariant{perturbed_lfp});
    auto const overlay_mat = plan.materialize(lfp_overlay);
    REQUIRE(overlay_mat.has_value());
    CHECK_THAT(overlay_mat->getColumn("lfp_at_frame")[0], WithinAbs(150.0f, 1e-4));
    CHECK_THAT(overlay_mat->getColumn("lfp_at_frame")[1], WithinAbs(350.0f, 1e-4));

    // PointData and MaskData row sources also derive RowType::EntityId cleanly
    dm.setData<PointData>("keypoints", std::make_shared<PointData>(), TimeKey("camera"));
    dm.getData<PointData>("keypoints")->addAtTime(ClockTicks{1000}, Point2D<float>{42.0f, -7.0f}, NotifyObservers::No);
    auto const pt_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "keypoints" },
        "columns": [{
            "name": "x",
            "pipeline": { "steps": [{ "step_id": "x", "transform_name": "PointCoordinate", "parameters": { "coordinate": "X" } }] }
        }]
    })");
    auto const pt_plan = CompiledTensorDesignPlan::compile(dm, pt_spec);
    REQUIRE(pt_plan.has_value());
    auto const pt_mat = pt_plan->materialize(dm);
    REQUIRE(pt_mat.has_value());
    CHECK(pt_mat->rowType() == ::RowType::EntityId);
    CHECK_THAT(pt_mat->getColumn("x")[0], WithinAbs(42.0f, 1e-4));
}

TEST_CASE("CompiledTensorDesignPlan - Overlapping cross-clock trial gathers, window memoization, RenameData immunity, and OpNode replay",
          "[TensorDesign][CompiledTensorDesignPlan][Gather][Provenance]") {
    DataManager dm_storage;
    auto dm_shared = std::shared_ptr<DataManager>(&dm_storage, [](DataManager *) {});
    DataManager & dm = *dm_shared;

    // 30 Hz camera clock (1 frame = 1000 ticks) and high-rate ephys clock
    std::vector<int> cam_ticks(101);
    for (int i = 0; i <= 100; ++i) {
        cam_ticks[static_cast<std::size_t>(i)] = i * 1000;
    }
    auto const camera_tf = std::make_shared<TimeFrame>(cam_ticks);
    auto const ephys_tf = std::make_shared<TimeFrame>(std::vector<int>{
            9900, 10100,                  // 2 spikes near trial 0 start (10000 +/- 300)
            19800,                        // 1 spike near trial 1 start (20000 +/- 300)
            39900, 40000, 40200,          // 3 spikes near trial 1 end (40000 +/- 300)
            69850,                        // 1 spike near trial 1 end + 30000 (70000 +/- 300)
            89800, 90100,                 // 2 spikes near trial 0 end (90000 +/- 300)
            119750, 119900, 120000, 120250// 4 spikes near trial 0 end + 30000 (120000 +/- 300)
    });
    REQUIRE(dm.setTime(TimeKey("camera"), camera_tf, true));
    REQUIRE(dm.setTime(TimeKey("ephys"), ephys_tf, true));

    // Overlapping trials: Row 0 = [10000, 90000], Row 1 = [20000, 40000] (Row 0 ends AFTER Row 1!)
    auto trials = DigitalIntervalSeries::createOverlapping(
            {TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{90}},
             TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{40}}},
            camera_tf);
    dm.setData<DigitalIntervalSeries>("trials", trials, TimeKey("camera"));

    std::vector<TimeFrameIndex> spike_indices;
    spike_indices.reserve(13U);
    for (std::size_t i = 0; i < 13U; ++i) {
        spike_indices.emplace_back(static_cast<std::int64_t>(i));
    }
    dm.setData<DigitalEventSeries>(
            "spikes", std::make_shared<DigitalEventSeries>(spike_indices), TimeKey("ephys"));

    auto const spec = mustParseSpec(R"({
        "tensor_key": "trial_anchor_spike_counts",
        "row_source": { "kind": "DataContainer", "data_key": "trials" },
        "columns": [
            {
                "name": "spikes_start_pm300",
                "source_key": "spikes",
                "window_pipeline": {
                    "steps": [
                        { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
                        { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
                    ]
                },
                "pipeline": { "range_reduction": { "reduction_name": "EventCount" } }
            },
            {
                "name": "spikes_end_pm300",
                "source_key": "spikes",
                "window_pipeline": {
                    "steps": [
                        { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 0 } },
                        { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
                    ]
                },
                "pipeline": { "range_reduction": { "reduction_name": "EventCount" } }
            },
            {
                "name": "spikes_post_end_30k_pm300",
                "source_key": "spikes",
                "window_pipeline": {
                    "steps": [
                        { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 30000 } },
                        { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
                    ]
                },
                "pipeline": { "range_reduction": { "reduction_name": "EventCount" } }
            }
        ]
    })");

    auto plan_res = CompiledTensorDesignPlan::compile(dm, spec);
    REQUIRE(plan_res.has_value());
    auto const & plan = *plan_res;

    // Provenance verifies slot 0 row mapping and max-envelope IntervalWindowCoupling{300, 30300}
    auto const & prov = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(plan)->provenance;
    CHECK(prov.mapping_input_slot == 0U);
    auto const * iv_stencil =
            std::get_if<Neuralyzer::Entity::Lineage::IntervalWindowCoupling>(&prov.composed_stencil);
    REQUIRE(iv_stencil != nullptr);
    CHECK(iv_stencil->pre_offset_ticks == ClockTicks{300});
    CHECK(iv_stencil->post_offset_ticks == ClockTicks{30300});

    // Rename "spikes" -> "spikes_renamed" BEFORE lazy column evaluation to verify EntityId immunity
    commands::RenameData rename_cmd(
            commands::RenameDataParams{.old_key = "spikes", .new_key = "spikes_renamed"});
    REQUIRE(rename_cmd.execute(commands::CommandContext{.data_manager = dm_shared}).success);

    auto lazy_res = plan.buildLazy(dm);
    REQUIRE(lazy_res.has_value());
    CHECK(lazy_res->rowType() == ::RowType::EntityId);
    CHECK(lazy_res->getColumn("spikes_start_pm300") == std::vector<float>{2.0f, 1.0f});
    CHECK(lazy_res->getColumn("spikes_end_pm300") == std::vector<float>{2.0f, 3.0f});
    CHECK(lazy_res->getColumn("spikes_post_end_30k_pm300") == std::vector<float>{4.0f, 1.0f});

    // Record an OpNode and verify CompiledTensorDesignShadowOp + unbound OverlayPayloadProvider -> RowType::Ordinal
    EntityId const trials_cid = dm.resolveDataKey("trials");
    Neuralyzer::Entity::Lineage::OpNode op;
    op.inputs = prov.input_edges;
    op.steps.push_back(Neuralyzer::Entity::Lineage::StepRecipe{
            .operation_name = "TensorDesign",
            .params_json = serializeDesignSpecJson(spec)});

    auto op_plan = CompiledTensorDesignShadowOp::compile(op, dm);
    REQUIRE(op_plan.has_value());

    OverlayPayloadProvider overlay(&dm);
    // Replace trials with an unbound 1-row interval series ([20000, 40000], EntityId == 0)
    auto unbound_trials = DigitalIntervalSeries::createOverlapping(
            {TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{40}}}, camera_tf);
    overlay.putPayload(dm.getEntityRegistry()->versionedId(trials_cid), DataTypeVariant{unbound_trials});

    auto shadow_tensor = op_plan->evaluate(overlay);
    REQUIRE(shadow_tensor.has_value());
    CHECK((*shadow_tensor)->rowType() == ::RowType::Ordinal);
    REQUIRE((*shadow_tensor)->numRows() == 1U);
    CHECK((*shadow_tensor)->getColumn("spikes_end_pm300") == std::vector<float>{3.0f});
    CHECK((*shadow_tensor)->getColumn("spikes_post_end_30k_pm300") == std::vector<float>{1.0f});
}

TEST_CASE("CompiledTensorDesignPlan - TimeFrame and AnalogTimeSeries row sources emit RowType::TimeFrameIndex and reject invalid specs",
          "[TensorDesign][CompiledTensorDesignPlan][TimeFrame]") {
    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));

    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{1.0f, 2.0f, 3.0f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
    dm.setData<AnalogTimeSeries>("signal", analog, TimeKey("camera"));

    // 1. TimeFrame row source -> RowType::TimeFrameIndex
    auto const tf_spec = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [{
            "name": "sig",
            "pipeline": { "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "signal" } }] }
        }]
    })");
    auto const tf_plan = CompiledTensorDesignPlan::compile(dm, tf_spec);
    REQUIRE(tf_plan.has_value());
    auto tf_lazy = tf_plan->buildLazy(dm);
    REQUIRE(tf_lazy.has_value());
    CHECK(tf_lazy->rowType() == ::RowType::TimeFrameIndex);
    CHECK(tf_lazy->getColumn("sig") == std::vector<float>{1.0f, 2.0f, 3.0f});

    // 2. AnalogTimeSeries DataContainer row source -> RowType::TimeFrameIndex
    auto const analog_row_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "signal" },
        "columns": [{
            "name": "sig_copy",
            "pipeline": { "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "signal" } }] }
        }]
    })");
    auto const analog_plan = CompiledTensorDesignPlan::compile(dm, analog_row_spec);
    REQUIRE(analog_plan.has_value());
    auto const analog_mat = analog_plan->materialize(dm);
    REQUIRE(analog_mat.has_value());
    CHECK(analog_mat->rowType() == ::RowType::TimeFrameIndex);
    CHECK(analog_mat->getColumn("sig_copy") == std::vector<float>{1.0f, 2.0f, 3.0f});

    // 3. Expected validation rejections (conflicting row_source keys, duplicate column names, mismatched pipeline)
    auto const bad_conflict = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "signal", "time_key": "camera" },
        "columns": [{ "name": "c", "pipeline": { "steps": [] } }]
    })");
    CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, bad_conflict).has_value());

    auto const bad_dup = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [
            { "name": "dup", "pipeline": { "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "signal" } }] } },
            { "name": "dup", "pipeline": { "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "signal" } }] } }
        ]
    })");
    CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, bad_dup).has_value());

    auto const bad_type = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [{
            "name": "wrong",
            "pipeline": { "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }] }
        }]
    })");
    CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, bad_type).has_value());
}

TEST_CASE("CompiledTensorDesignPlan - Multi-hop hosted TransformsV2 row containers mint new RowType::EntityId identities while tracing OpNode lineage",
          "[TensorDesign][CompiledTensorDesignPlan][Lineage]") {
    using Neuralyzer::Entity::Lineage::OpNode;
    using Neuralyzer::Transforms::V2::DataManagerPipelineExecutor;

    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(
            std::vector<int>{0, 100, 200, 300, 400, 500, 600, 700, 800, 900});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));
    auto * const reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);

    auto const register_design_op = [&](std::string const & key,
                                        CompiledTensorDesignPlan const & plan,
                                        TensorData const & mat) -> VersionedEntityId {
        auto hosted = std::make_shared<TensorData>(mat);
        auto const wr = dm.writeData(
                key,
                DataTypeVariant{hosted},
                TimeKey("camera"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::Derived});
        REQUIRE(wr.ok());
        auto const & core = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(plan);
        OpNode op;
        op.inputs = core->provenance.input_edges;
        op.steps.push_back({.operation_name = "TensorDesign",
                            .params_json = serializeDesignSpecJson(plan.spec())});
        op.outputs.push_back({.target = VersionedEntityId{.id = wr.container_id, .version = wr.version},
                              .mapping = core->provenance.row_mapping,
                              .stencil = core->provenance.composed_stencil,
                              .mapping_input_slot = 0U});
        static_cast<void>(reg->commitOpNode(std::move(op)));
        return VersionedEntityId{.id = wr.container_id, .version = wr.version};
    };

    // 1. MaskData ("masks") -> MaskToLine ("mask_lines") -> ExtractLineSubsegment ("tip_lines") -> TensorData
    //    Include an empty mask at flat index 0 (dropped by MaskToLine via BitmaskSurvivor1To1)
    auto masks_builder = MaskData::builder();
    masks_builder.append(TimeFrameIndex{1}, Mask2D{});// flat idx 0 -> dropped
    masks_builder.append(
            TimeFrameIndex{1},
            Mask2D({Point2D<std::uint32_t>{0U, 0U},
                    Point2D<std::uint32_t>{0U, 5U},
                    Point2D<std::uint32_t>{0U, 10U}}));// flat idx 1 -> len 10 at tick 100
    masks_builder.append(
            TimeFrameIndex{4},
            Mask2D({Point2D<std::uint32_t>{0U, 0U},
                    Point2D<std::uint32_t>{10U, 0U},
                    Point2D<std::uint32_t>{20U, 0U}}));// flat idx 2 -> len 20 at tick 400
    dm.setData<MaskData>("masks", std::move(masks_builder).build(cam_tf), TimeKey("camera"));
    VersionedEntityId const masks_vid = reg->versionedId(dm.resolveDataKey("masks"));

    std::vector<EntityId> mask_ids;
    for (auto const & entry: dm.getData<MaskData>("masks")->elementsView()) {
        mask_ids.push_back(entry.id());
    }
    REQUIRE(mask_ids.size() == 3U);

    DataManagerPipelineExecutor executor(&dm);
    REQUIRE(executor.loadFromJson(nlohmann::json::parse(R"({
        "steps": [
            {
                "step_id": "m2l",
                "transform_name": "MaskToLine",
                "input_key": "masks",
                "output_key": "mask_lines",
                "parameters": {}
            },
            {
                "step_id": "subseg",
                "transform_name": "ExtractLineSubsegment",
                "input_key": "mask_lines",
                "output_key": "tip_lines",
                "parameters": { "start_position": 0.5, "end_position": 1.0 }
            }
        ]
    })")));
    REQUIRE(executor.execute().success);

    std::vector<EntityId> mask_line_ids;
    for (auto const & entry: dm.getData<LineData>("mask_lines")->elementsView()) {
        mask_line_ids.push_back(entry.id());
    }
    std::vector<EntityId> tip_line_ids;
    for (auto const & entry: dm.getData<LineData>("tip_lines")->elementsView()) {
        tip_line_ids.push_back(entry.id());
    }
    REQUIRE(mask_line_ids.size() == 2U);
    REQUIRE(tip_line_ids.size() == 2U);
    // Hosted derived containers mint brand-new LineEntity IDs disjoint from upstream MaskEntity IDs
    for (EntityId const lid: tip_line_ids) {
        CHECK(std::ranges::find(mask_ids, lid) == mask_ids.end());
        CHECK(std::ranges::find(mask_line_ids, lid) == mask_line_ids.end());
    }

    auto const subseg_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "tip_lines" },
        "columns": [
            {
                "name": "tip_length",
                "pipeline": {
                    "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
                }
            },
            {
                "name": "line_tick",
                "pipeline": {
                    "steps": [
                        { "step_id": "ts",  "transform_name": "EntityTimestamp", "parameters": { "offset": 0 } },
                        { "step_id": "win", "transform_name": "TickToInterval",  "parameters": { "pre": 0, "post": 0 } },
                        { "step_id": "st",  "transform_name": "IntervalMetric",  "parameters": { "metric": "StartTick" } }
                    ]
                }
            }
        ]
    })");
    auto const subseg_plan = CompiledTensorDesignPlan::compile(dm, subseg_spec);
    REQUIRE(subseg_plan.has_value());
    auto subseg_mat = subseg_plan->materialize(dm);
    REQUIRE(subseg_mat.has_value());
    CHECK(subseg_mat->rowType() == ::RowType::EntityId);
    CHECK(std::ranges::equal(subseg_mat->rows().entityIds(), tip_line_ids));
    CHECK_THAT(subseg_mat->getColumn("tip_length")[0], WithinAbs(5.0f, 1e-3));
    CHECK_THAT(subseg_mat->getColumn("tip_length")[1], WithinAbs(10.0f, 1e-3));
    CHECK(subseg_mat->getColumn("line_tick") == std::vector<float>{100.0f, 400.0f});

    VersionedEntityId const tip_tbl_vid = register_design_op("tip_tbl", *subseg_plan, *subseg_mat);
    // 3-hop lineage (tip_tbl -> tip_lines -> mask_lines -> masks) traces rows 0 & 1 back to surviving masks 1 & 2
    auto const r0_roots = reg->resolveElementToRoots(tip_tbl_vid, 0U);
    auto const r1_roots = reg->resolveElementToRoots(tip_tbl_vid, 1U);
    REQUIRE(r0_roots == std::vector<std::pair<VersionedEntityId, std::size_t>>{{masks_vid, 1U}});
    REQUIRE(r1_roots == std::vector<std::pair<VersionedEntityId, std::size_t>>{{masks_vid, 2U}});

    // 2. PruneOverlappingIntervals ("raw_trials" -> hosted "pruned_trials" -> TensorData)
    auto overlapping = DigitalIntervalSeries::createOverlapping(
            {TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{4}}, // [100, 400] -> survives (idx 0)
             TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{5}}, // [200, 500] -> pruned   (idx 1)
             TimeFrameInterval{TimeFrameIndex{6}, TimeFrameIndex{9}}},// [600, 900] -> survives (idx 2)
            cam_tf);
    dm.setData<DigitalIntervalSeries>("raw_trials", overlapping, TimeKey("camera"));
    VersionedEntityId const raw_trials_vid = reg->versionedId(dm.resolveDataKey("raw_trials"));
    std::vector<EntityId> raw_trial_ids;
    for (auto const & iv: dm.getData<DigitalIntervalSeries>("raw_trials")->view()) {
        raw_trial_ids.push_back(iv.id());
    }
    REQUIRE(raw_trial_ids.size() == 3U);

    REQUIRE(executor.loadFromJson(nlohmann::json::parse(R"({
        "steps": [{
            "step_id": "prune",
            "transform_name": "PruneOverlappingIntervals",
            "input_key": "raw_trials",
            "output_key": "pruned_trials",
            "parameters": {}
        }]
    })")));
    REQUIRE(executor.execute().success);

    std::vector<EntityId> pruned_trial_ids;
    for (auto const & iv: dm.getData<DigitalIntervalSeries>("pruned_trials")->view()) {
        pruned_trial_ids.push_back(iv.id());
    }
    REQUIRE(pruned_trial_ids.size() == 2U);
    for (EntityId const pid: pruned_trial_ids) {
        CHECK(std::ranges::find(raw_trial_ids, pid) == raw_trial_ids.end());
    }

    auto const prune_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "pruned_trials" },
        "columns": [{
            "name": "duration",
            "pipeline": {
                "steps": [{ "step_id": "d", "transform_name": "IntervalMetric", "parameters": { "metric": "DurationTicks" } }]
            }
        }]
    })");
    auto const prune_plan = CompiledTensorDesignPlan::compile(dm, prune_spec);
    REQUIRE(prune_plan.has_value());
    auto prune_lazy = prune_plan->buildLazy(dm);
    REQUIRE(prune_lazy.has_value());
    CHECK(prune_lazy->rowType() == ::RowType::EntityId);
    CHECK(std::ranges::equal(prune_lazy->rows().entityIds(), pruned_trial_ids));
    CHECK(prune_lazy->getColumn("duration") == std::vector<float>{300.0f, 300.0f});

    VersionedEntityId const prune_tbl_vid =
            register_design_op("pruned_tbl", *prune_plan, prune_lazy->materialize());
    REQUIRE(reg->resolveElementToRoots(prune_tbl_vid, 0U) ==
            std::vector<std::pair<VersionedEntityId, std::size_t>>{{raw_trials_vid, 0U}});
    REQUIRE(reg->resolveElementToRoots(prune_tbl_vid, 1U) ==
            std::vector<std::pair<VersionedEntityId, std::size_t>>{{raw_trials_vid, 2U}});
}

TEST_CASE("CompiledTensorDesignPlan - EntityGroup ContainerCohort and discrete element groups preserve RowType::EntityId and isolate group observers",
          "[TensorDesign][CompiledTensorDesignPlan][EntityGroup]") {
    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));
    auto * groups = dm.getEntityGroupManager();
    auto * reg = dm.getEntityRegistry();
    REQUIRE(groups != nullptr);

    // 1. GroupRole::ContainerCohort (3 DigitalEventSeries spike units)
    dm.setData<DigitalEventSeries>(
            "unit_a",
            std::make_shared<DigitalEventSeries>(
                    std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}}),
            TimeKey("camera"));
    dm.setData<DigitalEventSeries>(
            "unit_b",
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{TimeFrameIndex{1}}),
            TimeKey("camera"));
    dm.setData<DigitalEventSeries>(
            "unit_c",
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{4}}),
            TimeKey("camera"));

    EntityId const cid_a = dm.resolveDataKey("unit_a");
    EntityId const cid_b = dm.resolveDataKey("unit_b");
    EntityId const cid_c = dm.resolveDataKey("unit_c");

    GroupId const cohort_gid = groups->createContainerCohort("sorted_units", DM_DataType::DigitalEvent);
    groups->addEntitiesToGroup(cohort_gid, std::vector<EntityId>{cid_c, cid_a, cid_b});

    std::string const cohort_json =
            R"({"row_source":{"kind":"EntityGroup","group_id":)" + std::to_string(cohort_gid.id) +
            R"(},"columns":[{"name":"total_spikes","pipeline":{"range_reduction":{"reduction_name":"EventCount"}}}]})";
    auto const cohort_spec = mustParseSpec(cohort_json.c_str());
    auto const cohort_plan = CompiledTensorDesignPlan::compile(dm, cohort_spec);
    REQUIRE(cohort_plan.has_value());
    CHECK(cohort_plan->rowInputDescriptor().entity_kind == EntityKind::ContainerEntity);

    auto cohort_lazy = cohort_plan->buildLazy(dm);
    REQUIRE(cohort_lazy.has_value());
    CHECK(cohort_lazy->rowType() == ::RowType::EntityId);
    CHECK(std::ranges::equal(
            cohort_lazy->rows().entityIds(),
            std::vector<EntityId>{cid_a, cid_b, cid_c}));
    CHECK(cohort_lazy->getColumn("total_spikes") == std::vector<float>{2.0f, 1.0f, 4.0f});

    // Mutating EntityGroupManager membership does NOT invalidate or reshape already-built lazy tensor
    REQUIRE(groups->removeEntityFromGroup(cohort_gid, cid_c));
    groups->notifyGroupsChanged();
    CHECK(cohort_lazy->getColumn("total_spikes") == std::vector<float>{2.0f, 1.0f, 4.0f});

    // Mutating cohort member unit_b DOES invalidate and recompute lazy column
    dm.getData<DigitalEventSeries>("unit_b")->addEvent(ClockTicks{300});
    CHECK(cohort_lazy->getColumn("total_spikes") == std::vector<float>{2.0f, 2.0f, 4.0f});

    // Headless CompiledTensorDesignShadowOp::compile rejects stale in-place-mutated slot-0 revision (unit_b@v1),
    // and replays ContainerCohort from slot-0 edges (even after cid_c was removed from cohort_gid) when pinned to live revisions
    Neuralyzer::Entity::Lineage::OpNode cohort_op;
    cohort_op.inputs = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*cohort_plan)->provenance.input_edges;
    cohort_op.steps.push_back({.operation_name = "TensorDesign",
                               .params_json = serializeDesignSpecJson(cohort_spec)});
    CHECK_FALSE(CompiledTensorDesignShadowOp::compile(cohort_op, dm).has_value());

    for (auto & edge: cohort_op.inputs) {
        if (edge.source.id == cid_b) {
            edge.source = reg->versionedId(cid_b);
        }
    }
    auto const replayed_cohort = CompiledTensorDesignShadowOp::compile(cohort_op, dm);
    REQUIRE(replayed_cohort.has_value());
    OverlayPayloadProvider overlay(&dm);
    auto shadow_unit_a = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}});
    shadow_unit_a->setTimeFrame(cam_tf);
    overlay.putPayload(reg->versionedId(cid_a), DataTypeVariant{shadow_unit_a});
    auto const shadow_cohort = replayed_cohort->evaluate(overlay);
    REQUIRE(shadow_cohort.has_value());
    CHECK((*shadow_cohort)->getColumn("total_spikes") == std::vector<float>{1.0f, 2.0f, 4.0f});

    // 2. Homogeneous discrete element EntityGroup spanning two LineData containers
    dm.setData<LineData>("whisker_c1", std::make_shared<LineData>(), TimeKey("camera"));
    dm.setData<LineData>("whisker_c2", std::make_shared<LineData>(), TimeKey("camera"));
    dm.getData<LineData>("whisker_c1")
            ->addAtTime(
                    ClockTicks{100},
                    Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}},
                    NotifyObservers::No);
    dm.getData<LineData>("whisker_c1")
            ->addAtTime(
                    ClockTicks{200},
                    Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 99.0f}}},
                    NotifyObservers::No);
    dm.getData<LineData>("whisker_c2")
            ->addAtTime(
                    ClockTicks{300},
                    Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{6.0f, 8.0f}}},
                    NotifyObservers::No);

    EntityId const c1_first = (*dm.getData<LineData>("whisker_c1")->elementsView().begin()).id();
    EntityId const c2_first = (*dm.getData<LineData>("whisker_c2")->elementsView().begin()).id();
    GroupId const line_gid = groups->createGroup("selected_lines");
    groups->addEntitiesToGroup(line_gid, std::vector<EntityId>{c1_first, c2_first});

    std::string const elem_group_json =
            R"({"row_source":{"kind":"EntityGroup","group_id":)" + std::to_string(line_gid.id) +
            R"(},"columns":[{"name":"len","pipeline":{"steps":[{"step_id":"l","transform_name":"CalculateLineLength","parameters":{}}]}}]})";
    auto const elem_group_spec = mustParseSpec(elem_group_json.c_str());
    auto const elem_group_plan = CompiledTensorDesignPlan::compile(dm, elem_group_spec);
    REQUIRE(elem_group_plan.has_value());
    auto const elem_group_mat = elem_group_plan->materialize(dm);
    REQUIRE(elem_group_mat.has_value());
    CHECK(elem_group_mat->rowType() == ::RowType::EntityId);
    CHECK(std::ranges::equal(
            elem_group_mat->rows().entityIds(),
            std::vector<EntityId>{c1_first, c2_first}));
    CHECK_THAT(elem_group_mat->getColumn("len")[0], WithinAbs(5.0f, 1e-4));
    CHECK_THAT(elem_group_mat->getColumn("len")[1], WithinAbs(10.0f, 1e-4));

    // 3. Reject heterogeneous EntityGroup (LineEntity + EventEntity)
    EntityId const ev_first = (*dm.getData<DigitalEventSeries>("unit_a")->view().begin()).id();
    GroupId const mixed_gid = groups->createGroup("mixed");
    groups->addEntitiesToGroup(mixed_gid, std::vector<EntityId>{c1_first, ev_first});
    std::string const mixed_json =
            R"({"row_source":{"kind":"EntityGroup","group_id":)" + std::to_string(mixed_gid.id) +
            R"(},"columns":[{"name":"len","pipeline":{"steps":[{"step_id":"l","transform_name":"CalculateLineLength","parameters":{}}]}}]})";
    CHECK_FALSE(CompiledTensorDesignPlan::compile(dm, mustParseSpec(mixed_json.c_str())).has_value());
}

TEST_CASE("CompiledTensorDesignPlan - Single [N, K] TensorData block direct return, Axis-1 block+scalar concatenation, and lazy block cache invalidation",
          "[TensorDesign][CompiledTensorDesignPlan][TensorBlock]") {
    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));

    // 4 rows x 2 columns time-indexed TensorData: col0 = [1, 2, 4, 8], col1 = [10, 20, 30, 40]
    auto const ts = TimeIndexStorageFactory::createDenseFromZero(4U);
    auto base_tensor = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
            std::vector<float>{
                    1.0f, 10.0f,
                    2.0f, 20.0f,
                    4.0f, 30.0f,
                    8.0f, 40.0f},
            4U,
            2U,
            ts,
            cam_tf,
            std::vector<std::string>{"c0", "c1"}));
    dm.setData<TensorData>("raw_mat", base_tensor, TimeKey("camera"));

    auto lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{100.0f, 200.0f, 300.0f, 400.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
    dm.setData<AnalogTimeSeries>("lfp", lfp, TimeKey("camera"));

    // 1. Single [N, K] TensorData block (columns.size() == 1) -> returns [4, 2] directly with native names
    auto const single_block_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "raw_mat" },
        "columns": [{
            "name": "diff",
            "pipeline": {
                "steps": [{
                    "step_id": "cd",
                    "transform_name": "TensorCentralDifference",
                    "parameters": {
                        "boundary_policy": "Zero",
                        "include_original": false,
                        "scaling": "PerSample"
                    }
                }]
            }
        }]
    })");
    auto const single_plan = CompiledTensorDesignPlan::compile(dm, single_block_spec);
    REQUIRE(single_plan.has_value());

    auto const single_mat = single_plan->materialize(dm);
    REQUIRE(single_mat.has_value());
    CHECK(single_mat->rowType() == ::RowType::TimeFrameIndex);
    CHECK(single_mat->numRows() == 4U);
    CHECK(single_mat->numColumns() == 2U);
    CHECK(single_mat->columnNames() == std::vector<std::string>{"c0_delta", "c1_delta"});
    // Central difference (PerSample, Zero boundary):
    // c0 = [1, 2, 4, 8] -> [0, (4-1)/2=1.5, (8-2)/2=3.0, 0]
    // c1 = [10, 20, 30, 40] -> [0, (30-10)/2=10.0, (40-20)/2=10.0, 0]
    CHECK(single_mat->getColumn("c0_delta") == std::vector<float>{0.0f, 1.5f, 3.0f, 0.0f});
    CHECK(single_mat->getColumn("c1_delta") == std::vector<float>{0.0f, 10.0f, 10.0f, 0.0f});

    // 2. Multi-column horizontal concatenation along Axis 1:
    //    [4, 2] pass-through block ("raw") + [4, 1] scalar SampleAtTick ("lfp_val") + [4, 2] TensorCentralDifference ("vel") -> [4, 5]
    auto const concat_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "raw_mat" },
        "columns": [
            {
                "name": "raw",
                "pipeline": { "steps": [] }
            },
            {
                "name": "lfp_val",
                "pipeline": {
                    "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "lfp" } }]
                }
            },
            {
                "name": "vel",
                "pipeline": {
                    "steps": [{
                        "step_id": "cd",
                        "transform_name": "TensorCentralDifference",
                        "parameters": {
                            "boundary_policy": "Zero",
                            "include_original": false,
                            "scaling": "PerSample"
                        }
                    }]
                }
            }
        ]
    })");
    auto const concat_plan = CompiledTensorDesignPlan::compile(dm, concat_spec);
    REQUIRE(concat_plan.has_value());
    CHECK(Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*concat_plan)->provenance.per_column_observed_entities.size() == 5U);

    auto concat_lazy = concat_plan->buildLazy(dm);
    REQUIRE(concat_lazy.has_value());
    CHECK(concat_lazy->rowType() == ::RowType::TimeFrameIndex);
    CHECK(concat_lazy->numRows() == 4U);
    CHECK(concat_lazy->numColumns() == 5U);
    CHECK(concat_lazy->columnNames() ==
          std::vector<std::string>{"raw_c0", "raw_c1", "lfp_val", "vel_c0_delta", "vel_c1_delta"});

    auto const concat_mat = concat_plan->materialize(dm);
    REQUIRE(concat_mat.has_value());
    CHECK(concat_mat->materializeFlat() == concat_lazy->materializeFlat());

    // Fetch ONLY sub-column 0 ("vel_c0_delta") on a fresh lazy tensor, revise raw_mat in place,
    // and then fetch sibling sub-column 1 ("vel_c1_delta") to verify shared LazyBlockCache
    // invalidates across all sub-columns and re-attaches observers across reviseDataInPlace!
    auto seq3_lazy = concat_plan->buildLazy(dm);
    REQUIRE(seq3_lazy.has_value());
    CHECK(seq3_lazy->getColumn("vel_c0_delta") == std::vector<float>{0.0f, 1.5f, 3.0f, 0.0f});

    auto revised_mat = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
            std::vector<float>{
                    1.0f, 100.0f,
                    2.0f, 200.0f,
                    4.0f, 300.0f,
                    8.0f, 400.0f},
            4U,
            2U,
            ts,
            cam_tf,
            std::vector<std::string>{"c0", "c1"}));
    REQUIRE(dm.reviseDataInPlace(
                      dm.resolveDataKey("raw_mat"),
                      DataTypeVariant{revised_mat},
                      ContainerWriteOptions{
                              .mode = ContainerWriteMode::InPlaceRevision,
                              .allow_destructive_manual_overwrite = true})
                    .status == ContainerWriteStatus::Success);
    CHECK(seq3_lazy->getColumn("vel_c1_delta") == std::vector<float>{0.0f, 100.0f, 100.0f, 0.0f});
    CHECK(seq3_lazy->getColumn("raw_c1") == std::vector<float>{100.0f, 200.0f, 300.0f, 400.0f});

    // 3. External source_key [N, K] TensorData block concatenated alongside an EntityId row source,
    //    plus ShapeMismatch rejection when external TensorData row count != N
    dm.setData<LineData>("lines4", std::make_shared<LineData>(), TimeKey("camera"));
    auto lines4 = dm.getData<LineData>("lines4");
    for (int i = 0; i < 4; ++i) {
        lines4->addAtTime(
                ClockTicks{i * 100},
                Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{static_cast<float>(i + 1), 0.0f}}},
                NotifyObservers::No);
    }
    auto const ext_block_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "lines4" },
        "columns": [
            {
                "name": "len",
                "pipeline": { "steps": [{ "step_id": "l", "transform_name": "CalculateLineLength", "parameters": {} }] }
            },
            {
                "name": "pca",
                "source_key": "raw_mat",
                "pipeline": { "steps": [{ "step_id": "p", "transform_name": "TensorPCA", "parameters": { "n_components": 2 } }] }
            }
        ]
    })");
    auto const ext_plan = CompiledTensorDesignPlan::compile(dm, ext_block_spec);
    REQUIRE(ext_plan.has_value());
    auto const ext_mat = ext_plan->materialize(dm);
    REQUIRE(ext_mat.has_value());
    CHECK(ext_mat->rowType() == ::RowType::EntityId);
    CHECK(ext_mat->numRows() == 4U);
    CHECK(ext_mat->numColumns() == 3U);
    CHECK(ext_mat->columnNames() == std::vector<std::string>{"len", "pca_PC1", "pca_PC2"});
    CHECK(ext_mat->getColumn("len") == std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f});

    // External TensorData with mismatched row count (2 != 4) fails cleanly with ShapeMismatch
    dm.setData<TensorData>(
            "short_mat",
            std::make_shared<TensorData>(TensorData::createOrdinal2D(
                    std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}, 2U, 2U)),
            TimeKey("camera"));
    auto const bad_rows_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "lines4" },
        "columns": [{
            "name": "bad",
            "source_key": "short_mat",
            "pipeline": { "steps": [] }
        }]
    })");
    auto const bad_rows_plan = CompiledTensorDesignPlan::compile(dm, bad_rows_spec);
    REQUIRE_FALSE(bad_rows_plan.has_value());
    CHECK(bad_rows_plan.error().code == Neuralyzer::Transforms::V2::PipelineErrorCode::ShapeMismatch);
}

namespace {

class CountingPayloadProvider final : public IPayloadProvider {
public:
    explicit CountingPayloadProvider(IPayloadProvider const & base) noexcept
        : _base(base) {}

    [[nodiscard]] std::optional<DataTypeVariant> getPayload(VersionedEntityId const id) const override {
        ++payload_fetches;
        return _base.getPayload(id);
    }

    [[nodiscard]] std::shared_ptr<TimeFrame> getClock(EntityId const clock_id) const override {
        return _base.getClock(clock_id);
    }

    [[nodiscard]] EntityRegistry const * entityRegistry() const noexcept override {
        return _base.entityRegistry();
    }

    mutable std::size_t payload_fetches = 0U;

private:
    IPayloadProvider const & _base;
};

}// namespace

TEST_CASE("CompiledTensorDesignPlan - 3-level dirty-row edit_version cache, tombstoned NaN rows, and rebuildLazy row carryover",
          "[TensorDesign][CompiledTensorDesignPlan][DirtyRowCache][RebuildLazy]") {
    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(
            std::vector<int>{0, 100, 200, 300, 400, 500, 600});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));
    auto * reg = dm.getEntityRegistry();
    auto * groups = dm.getEntityGroupManager();

    // Part A: ContainerCohort exact O(1) Level-1, O(delta N) Level-2, and Level-3 rebuildLazy counts
    auto make_spikes = [&](std::initializer_list<int> frames) {
        std::vector<TimeFrameIndex> idx;
        for (int const f: frames) idx.emplace_back(f);
        return std::make_shared<DigitalEventSeries>(std::move(idx));
    };
    dm.setData<DigitalEventSeries>("u0", make_spikes({0, 1}), TimeKey("camera"));      // 2
    dm.setData<DigitalEventSeries>("u1", make_spikes({2}), TimeKey("camera"));         // 1
    dm.setData<DigitalEventSeries>("u2", make_spikes({0, 2, 3}), TimeKey("camera"));   // 3
    dm.setData<DigitalEventSeries>("u3", make_spikes({1, 2, 3, 4}), TimeKey("camera"));// 4

    GroupId const cohort_gid = groups->createContainerCohort("units", DM_DataType::DigitalEvent);
    groups->addEntitiesToGroup(
            cohort_gid,
            std::vector<EntityId>{
                    dm.resolveDataKey("u0"),
                    dm.resolveDataKey("u1"),
                    dm.resolveDataKey("u2"),
                    dm.resolveDataKey("u3")});

    std::string const cohort_json =
            R"({"row_source":{"kind":"EntityGroup","group_id":)" + std::to_string(cohort_gid.id) +
            R"(},"columns":[{"name":"count","pipeline":{"range_reduction":{"reduction_name":"EventCount"}}}]})";
    auto const cohort_spec = mustParseSpec(cohort_json.c_str());
    auto const cohort_plan0 = CompiledTensorDesignPlan::compile(dm, cohort_spec);
    REQUIRE(cohort_plan0.has_value());

    CountingPayloadProvider counter(dm);
    auto lazy_cohort0 = Neuralyzer::TensorDesign::detail::CompiledDesignCore::assembleLazy(
            Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*cohort_plan0), counter, &dm);
    REQUIRE(lazy_cohort0.has_value());
    counter.payload_fetches = 0U;

    // Initial evaluation fetches all 4 cohort members once
    CHECK(lazy_cohort0->getColumn("count") == std::vector<float>{2.0f, 1.0f, 3.0f, 4.0f});
    CHECK(counter.payload_fetches == 4U);

    // Level 1: Spurious LazyColumnTensorStorage invalidation with 0 upstream edits -> 0 payload fetches!
    counter.payload_fetches = 0U;
    auto * lazy_storage = const_cast<LazyColumnTensorStorage *>(
            lazy_cohort0->storage().tryGetAs<LazyColumnTensorStorage>());
    REQUIRE(lazy_storage != nullptr);
    lazy_storage->invalidateAll();
    CHECK(lazy_cohort0->getColumn("count") == std::vector<float>{2.0f, 1.0f, 3.0f, 4.0f});
    CHECK(counter.payload_fetches == 0U);

    // Level 2 (edit 1 unit): Mutate ONLY u2 -> recomputes ONLY u2 (1 payload fetch out of 4!)
    counter.payload_fetches = 0U;
    dm.getData<DigitalEventSeries>("u2")->addEvent(ClockTicks{500});
    CHECK(lazy_cohort0->getColumn("count") == std::vector<float>{2.0f, 1.0f, 4.0f, 4.0f});
    CHECK(counter.payload_fetches == 1U);

    // Level 2 (tombstone 1 unit): Delete u1 -> 0 payload fetches, u1 becomes quiet_NaN while others stay intact!
    counter.payload_fetches = 0U;
    REQUIRE(dm.deleteData("u1"));
    lazy_storage->invalidateAll();
    auto const post_del = lazy_cohort0->getColumn("count");
    CHECK(counter.payload_fetches == 0U);
    CHECK(post_del[0] == 2.0f);
    CHECK(std::isnan(post_del[1]));
    CHECK(post_del[2] == 4.0f);
    CHECK(post_del[3] == 4.0f);

    // Level 3 (rebuildLazy): Add new unit u4 (5 spikes) and edit u0 (2 -> 3 spikes); u2 & u3 untouched!
    dm.setData<DigitalEventSeries>("u4", make_spikes({0, 1, 2, 3, 4}), TimeKey("camera"));
    groups->addEntityToGroup(cohort_gid, dm.resolveDataKey("u4"));
    dm.getData<DigitalEventSeries>("u0")->addEvent(ClockTicks{400});

    auto const cohort_plan1 = CompiledTensorDesignPlan::compile(dm, cohort_spec);
    REQUIRE(cohort_plan1.has_value());
    auto lazy_cohort1 = Neuralyzer::TensorDesign::detail::CompiledDesignCore::assembleLazy(
            Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*cohort_plan1), counter, &dm, &*lazy_cohort0);
    REQUIRE(lazy_cohort1.has_value());
    REQUIRE(lazy_cohort1->numRows() == 4U);// [u0, u2, u3, u4]

    counter.payload_fetches = 0U;
    CHECK(lazy_cohort1->getColumn("count") == std::vector<float>{3.0f, 4.0f, 4.0f, 5.0f});
    // ONLY edited u0 and newly added u4 are fetched (2 fetches out of 4; u2 & u3 carried over!)
    CHECK(counter.payload_fetches == 2U);

    // Part B: Discrete LineData per-element in-place edit, tombstoned NaN, pre-rebuild append, and public rebuildLazy
    dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera"));
    auto whiskers = dm.getData<LineData>("whiskers");
    whiskers->addAtTime(ClockTicks{0}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}}, NotifyObservers::No);   // 5
    whiskers->addAtTime(ClockTicks{100}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{6.0f, 8.0f}}}, NotifyObservers::No); // 10
    whiskers->addAtTime(ClockTicks{200}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 15.0f}}}, NotifyObservers::No);// 15
    std::vector<EntityId> line_ids;
    for (auto const & entry: whiskers->elementsView()) line_ids.push_back(entry.id());
    REQUIRE(line_ids.size() == 3U);

    auto const line_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "whiskers" },
        "columns": [{
            "name": "len",
            "pipeline": { "steps": [{ "step_id": "l", "transform_name": "CalculateLineLength", "parameters": {} }] }
        }]
    })");
    auto const line_plan0 = CompiledTensorDesignPlan::compile(dm, line_spec);
    REQUIRE(line_plan0.has_value());
    auto lazy_lines0 = line_plan0->buildLazy(dm);
    REQUIRE(lazy_lines0.has_value());
    CHECK(lazy_lines0->getColumn("len") == std::vector<float>{5.0f, 10.0f, 15.0f});

    // In-place element edit via DataModifier bumps ONLY line_ids[2]'s edit_version (15 -> 25)
    {
        auto mod = whiskers->getMutableData(line_ids[2], NotifyObservers::Yes);
        REQUIRE(mod.has_value());
        mod->get() = Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 25.0f}}};
    }
    CHECK(lazy_lines0->getColumn("len") == std::vector<float>{5.0f, 10.0f, 25.0f});

    // Tombstone line_ids[1] AND append a new 4th line BEFORE rebuildLazy:
    // existing snapshotted 3-row tensor writes quiet_NaN strictly at row 1 and keeps [5, NaN, 25]!
    REQUIRE(whiskers->clearByEntityId(line_ids[1], NotifyObservers::Yes));
    whiskers->addAtTime(ClockTicks{300}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 40.0f}}}, NotifyObservers::Yes);
    auto const mid_col = lazy_lines0->getColumn("len");
    REQUIRE(mid_col.size() == 3U);
    CHECK_THAT(mid_col[0], WithinAbs(5.0f, 1e-4));
    CHECK(std::isnan(mid_col[1]));
    CHECK_THAT(mid_col[2], WithinAbs(25.0f, 1e-4));

    // Public rebuildLazy(dm, previous_tensor) carries over [5, 25] without requiring an OpNode!
    auto const line_plan1 = CompiledTensorDesignPlan::compile(dm, line_spec);
    REQUIRE(line_plan1.has_value());
    auto lazy_lines1 = line_plan1->rebuildLazy(dm, *lazy_lines0);
    REQUIRE(lazy_lines1.has_value());
    CHECK(lazy_lines1->getColumn("len") == std::vector<float>{5.0f, 25.0f, 40.0f});

    // Materialized fallback in rebuildLazy: register materialized tensor + OpNode in DataManager
    // so previous_tensor.containerId() automatically resolves findProducerOp with 0 fetches!
    auto hosted_mat = std::make_shared<TensorData>(lazy_lines1->materialize());
    auto const write_res = dm.writeData(
            "whiskers_mat",
            DataTypeVariant{hosted_mat},
            TimeKey("camera"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(write_res.ok());
    Neuralyzer::Entity::Lineage::OpNode line_op1;
    line_op1.inputs = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*line_plan1)->provenance.input_edges;
    line_op1.steps.push_back({.operation_name = "TensorDesign",
                              .params_json = serializeDesignSpecJson(line_spec)});
    line_op1.outputs.push_back({.target = VersionedEntityId{.id = write_res.container_id, .version = write_res.version},
                                .mapping = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*line_plan1)->provenance.row_mapping,
                                .mapping_input_slot = 0U});
    static_cast<void>(reg->commitOpNode(std::move(line_op1)));

    auto lazy_from_mat = Neuralyzer::TensorDesign::detail::CompiledDesignCore::assembleLazy(
            Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*line_plan1), counter, &dm, hosted_mat.get());
    REQUIRE(lazy_from_mat.has_value());
    counter.payload_fetches = 0U;
    CHECK(lazy_from_mat->getColumn("len") == std::vector<float>{5.0f, 25.0f, 40.0f});
    CHECK(counter.payload_fetches == 0U);
}

TEST_CASE(
        "CompiledTensorDesignShadowOp replays discrete ElementGroup tables via EntityRegistry::groupManager",
        "[TensorDesign][CompiledTensorDesignPlan][ShadowReplay][EntityGroup]") {
    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));

    auto * const reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);
    CHECK(dm.getEntityGroupManager() == &reg->groupManager());

    dm.setData<LineData>("whiskers_a", std::make_shared<LineData>(), TimeKey("camera"));
    dm.setData<LineData>("whiskers_b", std::make_shared<LineData>(), TimeKey("camera"));
    auto wa = dm.getData<LineData>("whiskers_a");
    auto wb = dm.getData<LineData>("whiskers_b");
    wa->addAtTime(ClockTicks{0}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}}, NotifyObservers::No);   // len 5
    wa->addAtTime(ClockTicks{100}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{6.0f, 8.0f}}}, NotifyObservers::No); // len 10
    wb->addAtTime(ClockTicks{200}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 15.0f}}}, NotifyObservers::No);// len 15

    std::vector<EntityId> a_ids;
    for (auto const & e: wa->elementsView()) a_ids.push_back(e.id());
    std::vector<EntityId> b_ids;
    for (auto const & e: wb->elementsView()) b_ids.push_back(e.id());
    REQUIRE(a_ids.size() == 2U);
    REQUIRE(b_ids.size() == 1U);

    auto & groups = reg->groupManager();
    GroupId const gid = groups.createGroup("selected_whiskers");
    groups.addEntityToGroup(gid, a_ids[1]);// len 10
    groups.addEntityToGroup(gid, b_ids[0]);// len 15

    DesignSpec spec = mustParseSpec(R"({
        "row_source": { "kind": "EntityGroup", "group_id": 1 },
        "columns": [{
            "name": "len",
            "pipeline": { "steps": [{ "step_id": "l", "transform_name": "CalculateLineLength", "parameters": {} }] }
        }]
    })");
    spec.row_source.group_id = gid.id;

    auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
    REQUIRE(plan.has_value());
    auto const base_mat = plan->materialize(dm);
    REQUIRE(base_mat.has_value());
    REQUIRE(base_mat->rowType() == ::RowType::EntityId);
    auto const expected_ids = groups.getLiveEntitiesInGroup(gid, *reg);

    Neuralyzer::Entity::Lineage::OpNode op;
    op.inputs = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*plan)->provenance.input_edges;
    op.steps.push_back({.operation_name = "TensorDesign",
                        .params_json = serializeDesignSpecJson(spec)});

    auto const shadow_op = CompiledTensorDesignShadowOp::compile(op, dm);
    REQUIRE(shadow_op.has_value());

    // Build an unbound counterfactual clone of whiskers_a preserving foreign-key element EntityIds
    auto wa_perturbed = std::make_shared<LineData>();
    wa_perturbed->setTimeFrame(cam_tf);
    wa_perturbed->addEntryAtTime(
            TimeFrameIndex{0},
            Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}},
            a_ids[0],
            NotifyObservers::No);
    wa_perturbed->addEntryAtTime(
            TimeFrameIndex{1},
            Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 25.0f}}},
            a_ids[1],
            NotifyObservers::No);// len 10 -> 25
    REQUIRE_FALSE(wa_perturbed->containerId().isValid());

    EntityId const wa_cid = dm.resolveDataKey("whiskers_a");
    VersionedEntityId const wa_vid = reg->versionedId(wa_cid);
    OverlayPayloadProvider overlay(&dm);
    overlay.putPayload(wa_vid, DataTypeVariant{wa_perturbed});

    auto const shadow_out = shadow_op->evaluate(overlay);
    REQUIRE(shadow_out.has_value());
    REQUIRE(*shadow_out != nullptr);
    CHECK((*shadow_out)->rowType() == ::RowType::EntityId);
    auto const out_ids = (*shadow_out)->rows().entityIds();
    REQUIRE(out_ids.size() == 2U);
    auto const out_col = (*shadow_out)->getColumn("len");
    for (std::size_t r = 0U; r < 2U; ++r) {
        if (out_ids[r] == a_ids[1]) {
            CHECK_THAT(out_col[r], WithinAbs(25.0f, 1e-4));
        } else if (out_ids[r] == b_ids[0]) {
            CHECK_THAT(out_col[r], WithinAbs(15.0f, 1e-4));
        } else {
            FAIL("Unexpected row EntityId in discrete ElementGroup shadow replay");
        }
    }
    CHECK(std::vector<EntityId>(out_ids.begin(), out_ids.end()) == expected_ids);

    // Clearing EntityRegistry also clears its owned EntityGroupManager
    dm.reset();
    CHECK_FALSE(reg->groupManager().hasGroup(gid));
}

TEST_CASE(
        "CompiledTensorDesignPlan - Upstream ShiftDigitalEventSeries and EventToInterval preserve post-transform EntityTimestamp identity, 2-hop influence windows, and RowType::Ordinal",
        "[TensorDesign][CompiledTensorDesignPlan][Lineage][CouplingStencil]") {
    using Neuralyzer::Entity::Lineage::ClockTicksWindow;
    using Neuralyzer::Entity::Lineage::OpNode;
    using Neuralyzer::Transforms::V2::DataManagerPipelineExecutor;

    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400, 500, 600});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));
    auto * const reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);

    auto const clock_lookup = [&dm](EntityId const cid) -> std::shared_ptr<TimeFrame const> {
        return dm.getClock(cid);
    };

    dm.setData<DigitalEventSeries>(
            "stimuli",
            std::make_shared<DigitalEventSeries>(
                    std::vector<TimeFrameIndex>{TimeFrameIndex{2}}),// event e0 at tick 200
            TimeKey("camera"));
    auto const stimuli = dm.getData<DigitalEventSeries>("stimuli");
    EntityId const stimuli_cid = dm.resolveDataKey("stimuli");
    VersionedEntityId const stimuli_vid = reg->versionedId(stimuli_cid);
    EntityId const e0 = (*stimuli->view().begin()).id();
    REQUIRE(e0.isValid());

    auto lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f, 70.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0},
                    TimeFrameIndex{1},
                    TimeFrameIndex{2},
                    TimeFrameIndex{3},
                    TimeFrameIndex{4},
                    TimeFrameIndex{5},
                    TimeFrameIndex{6}});
    dm.setData<AnalogTimeSeries>("lfp", lfp, TimeKey("camera"));
    VersionedEntityId const lfp_vid = reg->versionedId(dm.resolveDataKey("lfp"));

    dm.setData<DigitalEventSeries>(
            "spikes",
            std::make_shared<DigitalEventSeries>(
                    std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{5}}),// ticks 100 and 500
            TimeKey("camera"));

    auto const register_with_op = [&](std::string const & key,
                                      CompiledTensorDesignPlan const & plan,
                                      TensorData const & mat) -> VersionedEntityId {
        auto hosted = std::make_shared<TensorData>(mat);
        auto const wr = dm.writeData(
                key,
                DataTypeVariant{hosted},
                TimeKey("camera"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::Derived});
        REQUIRE(wr.ok());
        auto const & core = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(plan);
        OpNode op;
        op.inputs = core->provenance.input_edges;
        op.steps.push_back({.operation_name = "TensorDesign",
                            .params_json = serializeDesignSpecJson(plan.spec())});
        op.outputs.push_back({.target = VersionedEntityId{.id = wr.container_id, .version = wr.version},
                              .mapping = core->provenance.row_mapping,
                              .stencil = core->provenance.composed_stencil,
                              .mapping_input_slot = 0U});
        static_cast<void>(reg->commitOpNode(std::move(op)));
        return VersionedEntityId{.id = wr.container_id, .version = wr.version};
    };

    DataManagerPipelineExecutor executor(&dm);

    SECTION("Hosted ShiftDigitalEventSeries(+200) keeps EntityTimestamp == row_value_tick == 400 and dilates 2-hop influence window across [200, 400]") {
        REQUIRE(executor.loadFromJson(nlohmann::json::parse(R"({
            "steps": [{
                "step_id": "shift_fwd",
                "transform_name": "ShiftDigitalEventSeries",
                "input_key": "stimuli",
                "output_key": "shifted_stimuli",
                "parameters": { "offset": 200 }
            }]
        })")));
        REQUIRE(executor.execute().success);

        EntityId const e_shifted = (*dm.getData<DigitalEventSeries>("shifted_stimuli")->view().begin()).id();
        REQUIRE(e_shifted.isValid());
        CHECK(e_shifted != e0);

        auto const shift_spec = mustParseSpec(R"({
            "row_source": { "kind": "DataContainer", "data_key": "shifted_stimuli" },
            "columns": [
                {
                    "name": "lfp_at_shifted_tick",
                    "pipeline": {
                        "steps": [{
                            "step_id": "s",
                            "transform_name": "SampleAtTick",
                            "parameters": { "source_key": "lfp", "offset": 0 }
                        }]
                    }
                },
                {
                    "name": "row_value_tick",
                    "pipeline": {
                        "steps": [
                            { "step_id": "w", "transform_name": "TickToInterval", "parameters": { "pre": 0, "post": 0 } },
                            { "step_id": "m", "transform_name": "IntervalMetric", "parameters": { "metric": "StartTick" } }
                        ]
                    }
                },
                {
                    "name": "entity_id_tick",
                    "pipeline": {
                        "steps": [
                            { "step_id": "et", "transform_name": "EntityTimestamp", "parameters": { "offset": 0 } },
                            { "step_id": "w",  "transform_name": "TickToInterval",  "parameters": { "pre": 0, "post": 0 } },
                            { "step_id": "m",  "transform_name": "IntervalMetric",  "parameters": { "metric": "StartTick" } }
                        ]
                    }
                }
            ]
        })");

        auto const shift_plan = CompiledTensorDesignPlan::compile(dm, shift_spec);
        REQUIRE(shift_plan.has_value());
        auto const shift_mat = shift_plan->materialize(dm);
        REQUIRE(shift_mat.has_value());
        CHECK(shift_mat->rowType() == ::RowType::EntityId);
        CHECK(std::ranges::equal(shift_mat->rows().entityIds(), std::vector<EntityId>{e_shifted}));

        // Both row value and EntityTimestamp(e_shifted) resolve to physical tick 400 (0 contradiction!)
        CHECK(shift_mat->getColumn("lfp_at_shifted_tick") == std::vector<float>{50.0f});
        CHECK(shift_mat->getColumn("row_value_tick") == std::vector<float>{400.0f});
        CHECK(shift_mat->getColumn("entity_id_tick") == std::vector<float>{400.0f});

        // Counterfactual overlay perturbation on lfp at tick 400 updates cell (0, 0) from 50 -> 999
        auto lfp_perturbed = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{10.0f, 20.0f, 30.0f, 40.0f, 999.0f, 60.0f, 70.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0},
                        TimeFrameIndex{1},
                        TimeFrameIndex{2},
                        TimeFrameIndex{3},
                        TimeFrameIndex{4},
                        TimeFrameIndex{5},
                        TimeFrameIndex{6}});
        lfp_perturbed->setTimeFrame(cam_tf);
        OverlayPayloadProvider overlay(&dm);
        overlay.putPayload(lfp_vid, DataTypeVariant{lfp_perturbed});
        auto const perturbed_mat = shift_plan->materialize(overlay);
        REQUIRE(perturbed_mat.has_value());
        CHECK(perturbed_mat->getColumn("lfp_at_shifted_tick") == std::vector<float>{999.0f});

        // 2-hop lineage traces e_shifted back to (stimuli_vid, 0), and influence window around
        // row 0's physical tick 400 covers both lfp at 400 and dilates backward to stimuli at 200!
        VersionedEntityId const shift_tvid = register_with_op("shifted_tbl", *shift_plan, *shift_mat);
        REQUIRE(reg->resolveElementToRoots(shift_tvid, 0U) ==
                std::vector<std::pair<VersionedEntityId, std::size_t>>{{stimuli_vid, 0U}});

        ClockTicksWindow const shift_support = reg->resolveInfluenceWindow(
                shift_tvid, ClockTicksWindow{.start = ClockTicks{400}, .end = ClockTicks{400}}, clock_lookup);
        CHECK(shift_support.overlaps(ClockTicksWindow{.start = ClockTicks{400}, .end = ClockTicks{400}}));
        CHECK(shift_support.overlaps(ClockTicksWindow{.start = ClockTicks{200}, .end = ClockTicks{200}}));
    }

    SECTION("Hosted EventToInterval(1, 3) mints RowType::EntityId IntervalEntity while tracing 2-hop lineage to EventEntity e0") {
        REQUIRE(executor.loadFromJson(nlohmann::json::parse(R"({
            "steps": [{
                "step_id": "win",
                "transform_name": "EventToInterval",
                "input_key": "stimuli",
                "output_key": "stim_windows",
                "parameters": { "pre_expansion": 1, "post_expansion": 3 }
            }]
        })")));
        REQUIRE(executor.execute().success);

        EntityId const iv0 = (*dm.getData<DigitalIntervalSeries>("stim_windows")->view().begin()).id();
        REQUIRE(iv0.isValid());
        CHECK(iv0 != e0);

        auto const asym_spec = mustParseSpec(R"({
            "row_source": { "kind": "DataContainer", "data_key": "stim_windows" },
            "columns": [{
                "name": "spikes_in_window",
                "source_key": "spikes",
                "pipeline": { "range_reduction": { "reduction_name": "EventCount" } }
            }]
        })");
        auto const asym_plan = CompiledTensorDesignPlan::compile(dm, asym_spec);
        REQUIRE(asym_plan.has_value());
        auto const asym_mat = asym_plan->materialize(dm);
        REQUIRE(asym_mat.has_value());
        CHECK(asym_mat->rowType() == ::RowType::EntityId);
        CHECK(std::ranges::equal(asym_mat->rows().entityIds(), std::vector<EntityId>{iv0}));
        CHECK(asym_mat->getColumn("spikes_in_window") == std::vector<float>{2.0f});

        VersionedEntityId const asym_tvid = register_with_op("asym_tbl", *asym_plan, *asym_mat);
        REQUIRE(reg->resolveElementToRoots(asym_tvid, 0U) ==
                std::vector<std::pair<VersionedEntityId, std::size_t>>{{stimuli_vid, 0U}});

        ClockTicksWindow const asym_support = reg->resolveInfluenceWindow(
                asym_tvid, ClockTicksWindow{.start = ClockTicks{100}, .end = ClockTicks{500}}, clock_lookup);
        CHECK(asym_support.overlaps(ClockTicksWindow{.start = ClockTicks{100}, .end = ClockTicks{100}}));
        CHECK(asym_support.overlaps(ClockTicksWindow{.start = ClockTicks{500}, .end = ClockTicks{500}}));
        CHECK(asym_support.overlaps(ClockTicksWindow{.start = ClockTicks{200}, .end = ClockTicks{200}}));
    }

    SECTION("RowType::Ordinal remains first-class for ordinal TensorData and unbound generative OverlayPayloadProvider draws") {
        // Hosted ordinal TensorData (e.g., PSTH / lag / coordinate-free matrix) keeps RowType::Ordinal
        auto ordinal_psth = std::make_shared<TensorData>(
                TensorData::createOrdinal2D(
                        std::vector<float>{
                                1.0f, 10.0f,
                                2.0f, 20.0f,
                                4.0f, 40.0f},
                        3U,
                        2U,
                        std::vector<std::string>{"u0", "u1"}));
        dm.setData<TensorData>("psth_bins", ordinal_psth, TimeKey("camera"));
        auto const psth_spec = mustParseSpec(R"({
            "row_source": { "kind": "DataContainer", "data_key": "psth_bins" },
            "columns": [
                {
                    "name": "raw",
                    "pipeline": { "steps": [] }
                },
                {
                    "name": "pc",
                    "pipeline": {
                        "steps": [{
                            "step_id": "pca",
                            "transform_name": "TensorPCA",
                            "parameters": { "n_components": 1 }
                        }]
                    }
                }
            ]
        })");
        auto const psth_plan = CompiledTensorDesignPlan::compile(dm, psth_spec);
        REQUIRE(psth_plan.has_value());
        auto const psth_mat = psth_plan->materialize(dm);
        REQUIRE(psth_mat.has_value());
        CHECK(psth_mat->rowType() == ::RowType::Ordinal);
        CHECK(psth_mat->numRows() == 3U);
        CHECK(psth_mat->numColumns() == 3U);
        CHECK(psth_mat->getColumn("raw_u0") == std::vector<float>{1.0f, 2.0f, 4.0f});
        CHECK(psth_mat->getColumn("raw_u1") == std::vector<float>{10.0f, 20.0f, 40.0f});

        // Unbound OverlayPayloadProvider discrete container (EntityId == 0) derives RowType::Ordinal
        auto const stim_lfp_spec = mustParseSpec(R"({
            "row_source": { "kind": "DataContainer", "data_key": "stimuli" },
            "columns": [{
                "name": "lfp_val",
                "pipeline": {
                    "steps": [{
                        "step_id": "s",
                        "transform_name": "SampleAtTick",
                        "parameters": { "source_key": "lfp", "offset": 0 }
                    }]
                }
            }]
        })");
        auto const stim_lfp_plan = CompiledTensorDesignPlan::compile(dm, stim_lfp_spec);
        REQUIRE(stim_lfp_plan.has_value());

        auto unbound_draw = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{4}});
        unbound_draw->setTimeFrame(cam_tf);
        OverlayPayloadProvider overlay(&dm);
        overlay.putPayload(stimuli_vid, DataTypeVariant{unbound_draw});
        auto const draw_mat = stim_lfp_plan->materialize(overlay);
        REQUIRE(draw_mat.has_value());
        CHECK(draw_mat->rowType() == ::RowType::Ordinal);
        CHECK(draw_mat->getColumn("lfp_val") == std::vector<float>{20.0f, 50.0f});
    }
}

TEST_CASE(
        "CompiledTensorDesignPlan - Bulk ClockTicks sampling over AnalogTimeSeries and PointCoordinateReduction without window_pipeline",
        "[TensorDesign][CompiledTensorDesignPlan][BulkClockSample]") {
    using Neuralyzer::Entity::Lineage::OpNode;
    using Neuralyzer::Entity::Lineage::PointwiseCoupling;
    using Neuralyzer::Transforms::V2::ComputeContext;
    using Neuralyzer::Transforms::V2::Examples::tensorThreePointAngle;
    using Neuralyzer::Transforms::V2::Examples::TensorThreePointAngleParams;

    DataManager dm;
    auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300});
    auto const ephys_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 50, 100, 150, 200, 250, 300});
    REQUIRE(dm.setTime(TimeKey("camera"), cam_tf, true));
    REQUIRE(dm.setTime(TimeKey("ephys"), ephys_tf, true));
    auto * const reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);

    // 1. 3-keypoint angle pilot on TimeFrame("camera") [4, 6] with an occluded frame 1 on kp3:
    //    Frame 0: 90 deg, Frame 1: kp3 missing -> NaN, Frame 2: 45 deg, Frame 3: 180 deg
    auto kp1_b = PointData::builder();
    auto kp2_b = PointData::builder();
    auto kp3_b = PointData::builder();
    for (int f = 0; f < 4; ++f) {
        kp1_b.append(TimeFrameIndex{f}, Point2D<float>{1.0f, 0.0f});
        kp2_b.append(TimeFrameIndex{f}, Point2D<float>{0.0f, 0.0f});
    }
    kp3_b.append(TimeFrameIndex{0}, Point2D<float>{0.0f, 1.0f});
    // Frame 1 intentionally omitted on kp3 (occluded keypoint -> must produce NaN, not hold frame 0!)
    kp3_b.append(TimeFrameIndex{2}, Point2D<float>{1.0f, 1.0f});
    kp3_b.append(TimeFrameIndex{3}, Point2D<float>{-1.0f, 0.0f});

    dm.setData<PointData>("kp1", std::move(kp1_b).build(cam_tf), TimeKey("camera"));
    dm.setData<PointData>("kp2", std::move(kp2_b).build(cam_tf), TimeKey("camera"));
    dm.setData<PointData>("kp3", std::move(kp3_b).build(cam_tf), TimeKey("camera"));

    auto const kp_spec = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [
            {
                "name": "kp1_x",
                "source_key": "kp1",
                "pipeline": { "steps": [{ "step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": { "coordinate": "X", "reduction": "First" } }] }
            },
            {
                "name": "kp1_y",
                "source_key": "kp1",
                "pipeline": { "steps": [{ "step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": { "coordinate": "Y", "reduction": "First" } }] }
            },
            {
                "name": "kp2_x",
                "source_key": "kp2",
                "pipeline": { "steps": [{ "step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": { "coordinate": "X", "reduction": "First" } }] }
            },
            {
                "name": "kp2_y",
                "source_key": "kp2",
                "pipeline": { "steps": [{ "step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": { "coordinate": "Y", "reduction": "First" } }] }
            },
            {
                "name": "kp3_x",
                "source_key": "kp3",
                "pipeline": { "steps": [{ "step_id": "x", "transform_name": "PointCoordinateReduction", "parameters": { "coordinate": "X", "reduction": "First" } }] }
            },
            {
                "name": "kp3_y",
                "source_key": "kp3",
                "pipeline": { "steps": [{ "step_id": "y", "transform_name": "PointCoordinateReduction", "parameters": { "coordinate": "Y", "reduction": "First" } }] }
            }
        ]
    })");

    auto const kp_plan = CompiledTensorDesignPlan::compile(dm, kp_spec);
    REQUIRE(kp_plan.has_value());
    auto const & kp_core = Neuralyzer::TensorDesign::detail::getCompiledDesignCore(*kp_plan);
    CHECK(std::holds_alternative<PointwiseCoupling>(kp_core->provenance.composed_stencil));

    auto kp_lazy = kp_plan->buildLazy(dm);
    REQUIRE(kp_lazy.has_value());
    auto const kp_mat = kp_plan->materialize(dm);
    REQUIRE(kp_mat.has_value());
    CHECK(kp_mat->rowType() == ::RowType::TimeFrameIndex);
    CHECK(kp_mat->numRows() == 4U);
    CHECK(kp_mat->numColumns() == 6U);
    CHECK(std::isnan(kp_mat->getColumn("kp3_x")[1]));
    CHECK(std::isnan(kp_lazy->getColumn("kp3_x")[1]));

    auto const angles = tensorThreePointAngle(*kp_mat, TensorThreePointAngleParams{}, ComputeContext{});
    REQUIRE(angles != nullptr);
    CHECK(angles->getTimeFrame() == cam_tf);
    auto const angle_vals = angles->getAnalogTimeSeries();
    REQUIRE(angle_vals.size() == 4U);
    CHECK_THAT(angle_vals[0], WithinAbs(90.0f, 1e-4f));
    CHECK(std::isnan(angle_vals[1]));
    CHECK_THAT(angle_vals[2], WithinAbs(45.0f, 1e-4f));
    CHECK_THAT(angle_vals[3], WithinAbs(180.0f, 1e-4f));

    // Shadow replay via CompiledTensorDesignShadowOp perturbing kp3 on frame 2 from (1, 1) -> (0, 1) (90 deg)
    OpNode kp_op;
    kp_op.inputs = kp_core->provenance.input_edges;
    kp_op.steps.push_back({.operation_name = "TensorDesign",
                           .params_json = serializeDesignSpecJson(kp_spec)});
    auto const shadow_kp = CompiledTensorDesignShadowOp::compile(kp_op, dm);
    REQUIRE(shadow_kp.has_value());

    auto kp3_draw_b = PointData::builder();
    kp3_draw_b.append(TimeFrameIndex{0}, Point2D<float>{0.0f, 1.0f});
    kp3_draw_b.append(TimeFrameIndex{2}, Point2D<float>{0.0f, 1.0f});// 45 -> 90 deg
    kp3_draw_b.append(TimeFrameIndex{3}, Point2D<float>{-1.0f, 0.0f});
    OverlayPayloadProvider overlay(&dm);
    overlay.putPayload(
            reg->versionedId(dm.resolveDataKey("kp3")),
            DataTypeVariant{std::move(kp3_draw_b).build(cam_tf)});
    auto const shadow_mat = shadow_kp->evaluate(overlay);
    REQUIRE(shadow_mat.has_value());
    auto const shadow_angles =
            tensorThreePointAngle(**shadow_mat, TensorThreePointAngleParams{}, ComputeContext{});
    REQUIRE(shadow_angles != nullptr);
    CHECK_THAT(shadow_angles->getAnalogTimeSeries()[2], WithinAbs(90.0f, 1e-4f));
    CHECK(std::isnan(shadow_angles->getAnalogTimeSeries()[1]));

    // 2. Cross-clock DigitalEventSeries ("stimuli" on "camera" + out-of-bounds event) bulk-sampling
    //    "fast_lfp" (AnalogTimeSeries on "ephys") and RaggedAnalogTimeSeries ("whiskers" -> CalculateLineLength)
    auto const stim_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 120, 250, 500});
    REQUIRE(dm.setTime(TimeKey("stim_clk"), stim_tf, true));
    dm.setData<DigitalEventSeries>(
            "stimuli",
            std::make_shared<DigitalEventSeries>(
                    std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}}),// ticks 120, 250, 500
            TimeKey("stim_clk"));

    auto fast_lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f, 70.0f},
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex{0},
                    TimeFrameIndex{1},
                    TimeFrameIndex{2},
                    TimeFrameIndex{3},
                    TimeFrameIndex{4},
                    TimeFrameIndex{5},
                    TimeFrameIndex{6}});
    dm.setData<AnalogTimeSeries>("fast_lfp", fast_lfp, TimeKey("ephys"));

    dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera"));
    auto whiskers = dm.getData<LineData>("whiskers");
    whiskers->addAtTime(ClockTicks{0}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}}, NotifyObservers::No);  // 5
    whiskers->addAtTime(ClockTicks{0}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 99.0f}}}, NotifyObservers::No); // second on frame 0
    whiskers->addAtTime(ClockTicks{200}, Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{6.0f, 8.0f}}}, NotifyObservers::No);// 10

    auto const cross_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "stimuli" },
        "columns": [{
            "name": "lfp_at_stim",
            "source_key": "fast_lfp",
            "pipeline": { "steps": [] }
        }]
    })");
    auto const cross_plan = CompiledTensorDesignPlan::compile(dm, cross_spec);
    REQUIRE(cross_plan.has_value());
    auto cross_lazy = cross_plan->buildLazy(dm);
    REQUIRE(cross_lazy.has_value());
    CHECK(cross_lazy->rowType() == ::RowType::EntityId);
    auto const lfp_col = cross_lazy->getColumn("lfp_at_stim");
    REQUIRE(lfp_col.size() == 3U);
    // Tick 120 -> preceding ephys tick 100 (frame 2 -> 30.0f); tick 250 -> exact ephys frame 5 (60.0f); tick 500 -> out of [0, 300] (NaN)
    CHECK_THAT(lfp_col[0], WithinAbs(30.0f, 1e-4f));
    CHECK_THAT(lfp_col[1], WithinAbs(60.0f, 1e-4f));
    CHECK(std::isnan(lfp_col[2]));

    auto const ragged_spec = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [{
            "name": "first_whisker_len",
            "source_key": "whiskers",
            "pipeline": {
                "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
            }
        }]
    })");
    auto const ragged_plan = CompiledTensorDesignPlan::compile(dm, ragged_spec);
    REQUIRE(ragged_plan.has_value());
    auto const ragged_mat = ragged_plan->materialize(dm);
    REQUIRE(ragged_mat.has_value());
    auto const rcol = ragged_mat->getColumn("first_whisker_len");
    REQUIRE(rcol.size() == 4U);
    CHECK_THAT(rcol[0], WithinAbs(5.0f, 1e-4f));
    CHECK(std::isnan(rcol[1]));
    CHECK_THAT(rcol[2], WithinAbs(10.0f, 1e-4f));
    CHECK(std::isnan(rcol[3]));
}

TEST_CASE("CompiledTensorDesignPlan - Out-of-bounds event/interval rows emit unresolved sentinels and ContainerCohort omits bogus 1:1 root mapping",
          "[TensorDesign][CompiledTensorDesignPlan][RowSourceExtractor][ContainerCohort]") {
    DataManager dm;
    auto const full_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70, 80, 90});
    auto const short_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10});
    REQUIRE(dm.setTime(TimeKey("short_clk"), full_tf, true));
    REQUIRE(dm.setTime(TimeKey("ana_clk"), full_tf, true));

    dm.setData<AnalogTimeSeries>(
            "ana",
            std::make_shared<AnalogTimeSeries>(
                    std::vector<float>{11.0f, 22.0f, 33.0f, 44.0f},
                    std::vector<TimeFrameIndex>{
                            TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}}),
            TimeKey("ana_clk"));
    dm.setData<DigitalEventSeries>(
            "ev_oob",
            std::make_shared<DigitalEventSeries>(
                    std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{7}}),
            TimeKey("short_clk"));
    dm.setData<DigitalIntervalSeries>(
            "iv_oob",
            std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                    TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{1}},
                    TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{5}}}),
            TimeKey("short_clk"));

    // Overwrite short_clk with a 2-frame clock, leaving ev_oob frames {2, 7} and iv_oob [2, 5] out of bounds
    REQUIRE(dm.setTime(TimeKey("short_clk"), short_tf, /*overwrite=*/true));

    // 1. Out-of-bounds DigitalEventSeries rows must NOT silently alias to ClockTicks{0} (ana[0] = 11.0f)
    auto const ev_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "ev_oob" },
        "columns": [
            { "name": "bulk_ana", "source_key": "ana", "pipeline": { "steps": [] } },
            { "name": "sample_ana", "pipeline": { "steps": [{
                "step_id": "s0",
                "transform_name": "SampleAtTick",
                "parameters": { "source_key": "ana", "offset": 0 }
            }] } }
        ]
    })");
    auto const ev_plan = CompiledTensorDesignPlan::compile(dm, ev_spec);
    REQUIRE(ev_plan.has_value());
    auto const ev_mat = ev_plan->materialize(dm);
    REQUIRE(ev_mat.has_value());
    auto const bulk_col = ev_mat->getColumn("bulk_ana");
    auto const smp_col = ev_mat->getColumn("sample_ana");
    REQUIRE(bulk_col.size() == 3U);
    REQUIRE(smp_col.size() == 3U);
    CHECK_THAT(bulk_col[0], WithinAbs(11.0f, 1e-4f));
    CHECK(std::isnan(bulk_col[1]));
    CHECK(std::isnan(bulk_col[2]));
    CHECK_THAT(smp_col[0], WithinAbs(11.0f, 1e-4f));
    CHECK(std::isnan(smp_col[1]));
    CHECK(std::isnan(smp_col[2]));

    // 2. Out-of-bounds DigitalIntervalSeries rows must emit unresolved intervals -> NaN metric
    auto const iv_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "iv_oob" },
        "columns": [{
            "name": "dur",
            "pipeline": { "steps": [{
                "step_id": "m0",
                "transform_name": "IntervalMetric",
                "parameters": { "metric": "DurationTicks" }
            }] }
        }]
    })");
    auto const iv_plan = CompiledTensorDesignPlan::compile(dm, iv_spec);
    REQUIRE(iv_plan.has_value());
    auto const iv_mat = iv_plan->materialize(dm);
    REQUIRE(iv_mat.has_value());
    auto const dur_col = iv_mat->getColumn("dur");
    REQUIRE(dur_col.size() == 2U);
    CHECK_THAT(dur_col[0], WithinAbs(10.0f, 1e-4f));
    CHECK(std::isnan(dur_col[1]));

    // 3. ContainerCohort row provenance must NOT emit bogus AffineBijection1To1 element mappings across sibling containers
    dm.setData<DigitalEventSeries>(
            "cohort_u0",
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{5}}),
            TimeKey("ana_clk"));
    dm.setData<DigitalEventSeries>(
            "cohort_u1",
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{TimeFrameIndex{2}}),
            TimeKey("ana_clk"));
    auto * groups = dm.getEntityGroupManager();
    auto * reg = dm.getEntityRegistry();
    REQUIRE(groups != nullptr);
    REQUIRE(reg != nullptr);
    GroupId const gid = groups->createContainerCohort("units_cov", DM_DataType::DigitalEvent);
    groups->addEntitiesToGroup(gid, std::vector<EntityId>{dm.resolveDataKey("cohort_u0"), dm.resolveDataKey("cohort_u1")});

    std::string const cohort_json =
            R"({"tensor_key":"cohort_tbl","row_source":{"kind":"EntityGroup","group_id":)" +
            std::to_string(gid.id) +
            R"(},"columns":[{"name":"span","pipeline":{"range_reduction":{"reduction_name":"EventTimeSpan"}}}]})";
    auto const cohort_spec = mustParseSpec(cohort_json.c_str());
    REQUIRE(Neuralyzer::TensorDesign::populateDataManager(dm, cohort_spec));
    VersionedEntityId const cohort_vid = reg->versionedId(dm.resolveDataKey("cohort_tbl"));
    auto const op = reg->findProducerOp(cohort_vid);
    REQUIRE(op.has_value());
    if (op.has_value()) {
        REQUIRE(op->outputs.size() == 1U);
        CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::PiecewiseRunMap>(
                op->outputs[0].mapping));
    }
    // resolveElementToRoots must NOT fabricate element-level pairs like (cohort_u0, 1) or (cohort_u1, 0)
    CHECK(reg->resolveElementToRoots(cohort_vid, 0U).empty());
    CHECK(reg->resolveElementToRoots(cohort_vid, 1U).empty());

    // 4. Per-row NullContainerOutput in an IntervalGather column must return NaN ONLY for the
    //    degenerate row without aborting or poisoning sibling rows (preserving lazy/materialized parity)
    dm.setData<DigitalIntervalSeries>(
            "trial_ivs",
            std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                    TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{3}},// 4 samples in ana -> valid diff
                    TimeFrameInterval{TimeFrameIndex{7}, TimeFrameIndex{9}} // 0 samples in ana -> NullContainerOutput
            }),
            TimeKey("ana_clk"));
    auto const gather_spec = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "trial_ivs" },
        "columns": [{
            "name": "max_diff",
            "source_key": "ana",
            "pipeline": {
                "steps": [{
                    "step_id": "diff",
                    "transform_name": "AnalogDifference",
                    "parameters": {
                        "method": "Backward",
                        "window": 1,
                        "edge_policy": "Clamp",
                        "scaling": "PerSample",
                        "gap_policy": { "respect_gaps": true, "short_chunk_policy": "DropChunk" }
                    }
                }],
                "range_reduction": { "reduction_name": "MaxValue" }
            }
        }]
    })");
    auto const gather_plan = CompiledTensorDesignPlan::compile(dm, gather_spec);
    REQUIRE(gather_plan.has_value());
    auto const gather_mat = gather_plan->materialize(dm);
    REQUIRE(gather_mat.has_value());
    auto const gather_lazy = gather_plan->buildLazy(dm);
    REQUIRE(gather_lazy.has_value());
    auto const mat_vals = gather_mat->getColumn("max_diff");
    auto const lazy_vals = gather_lazy->getColumn("max_diff");
    REQUIRE(mat_vals.size() == 2U);
    REQUIRE(lazy_vals.size() == 2U);
    // Row 0 succeeds (ana step = 11.0f), row 1 degrades cleanly to NaN without poisoning row 0
    CHECK_THAT(mat_vals[0], WithinAbs(11.0f, 1e-4f));
    CHECK(std::isnan(mat_vals[1]));
    CHECK_THAT(lazy_vals[0], WithinAbs(11.0f, 1e-4f));
    CHECK(std::isnan(lazy_vals[1]));
}

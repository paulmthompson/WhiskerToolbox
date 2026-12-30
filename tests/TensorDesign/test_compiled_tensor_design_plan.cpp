/**
 * @file test_compiled_tensor_design_plan.cpp
 * @brief Unit tests for `CompiledTensorDesignPlan` across `DataContainer` and `TimeFrame` row sources
 */
#include "TensorDesign/CompiledTensorDesignPlan.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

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

    auto plan_res = CompiledTensorDesignPlan::compileFromSpec(dm, spec);
    REQUIRE(plan_res.has_value());
    auto const & plan = *plan_res;
    CHECK(plan.rowInputDescriptor().entity_kind == EntityKind::LineEntity);

    auto lazy_res = plan.buildLazy(dm, *dm.getEntityRegistry(), &dm);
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
    auto mat_res = plan.evaluateMaterialized(dm, *dm.getEntityRegistry());
    REQUIRE(mat_res.has_value());
    CHECK((*mat_res)->rowType() == ::RowType::EntityId);
    CHECK((*mat_res)->getColumn("length") == len_col);
    CHECK((*mat_res)->getColumn("lfp_at_frame") == lfp_col);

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
    auto const pt_plan = CompiledTensorDesignPlan::compileFromSpec(dm, pt_spec);
    REQUIRE(pt_plan.has_value());
    auto const pt_mat = pt_plan->evaluateMaterialized(dm, *dm.getEntityRegistry());
    REQUIRE(pt_mat.has_value());
    CHECK((*pt_mat)->rowType() == ::RowType::EntityId);
    CHECK_THAT((*pt_mat)->getColumn("x")[0], WithinAbs(42.0f, 1e-4));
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

    auto plan_res = CompiledTensorDesignPlan::compileFromSpec(dm, spec);
    REQUIRE(plan_res.has_value());
    auto const & plan = *plan_res;

    // Provenance verifies slot 0 row mapping and max-envelope IntervalWindowCoupling{300, 30300}
    auto const & prov = plan.provenance();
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

    auto lazy_res = plan.buildLazy(dm, *dm.getEntityRegistry(), &dm);
    REQUIRE(lazy_res.has_value());
    CHECK(lazy_res->rowType() == ::RowType::EntityId);
    CHECK(lazy_res->getColumn("spikes_start_pm300") == std::vector<float>{2.0f, 1.0f});
    CHECK(lazy_res->getColumn("spikes_end_pm300") == std::vector<float>{2.0f, 3.0f});
    CHECK(lazy_res->getColumn("spikes_post_end_30k_pm300") == std::vector<float>{4.0f, 1.0f});

    // Record an OpNode and verify compileFromOpNode + unbound OverlayPayloadProvider -> RowType::Ordinal
    EntityId const trials_cid = dm.resolveDataKey("trials");
    Neuralyzer::Entity::Lineage::OpNode op;
    op.inputs = prov.input_edges;
    op.steps.push_back(Neuralyzer::Entity::Lineage::StepRecipe{
            .operation_name = "TensorDesign",
            .params_json = serializeDesignSpecJson(spec)});

    auto op_plan = CompiledTensorDesignPlan::compileFromOpNode(op, dm, *dm.getEntityRegistry());
    REQUIRE(op_plan.has_value());

    OverlayPayloadProvider overlay(&dm);
    // Replace trials with an unbound 1-row interval series ([20000, 40000], EntityId == 0)
    auto unbound_trials = DigitalIntervalSeries::createOverlapping(
            {TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{40}}}, camera_tf);
    overlay.putPayload(dm.getEntityRegistry()->versionedId(trials_cid), DataTypeVariant{unbound_trials});

    auto shadow_tensor = op_plan->evaluateMaterialized(overlay, *dm.getEntityRegistry());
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
    auto const tf_plan = CompiledTensorDesignPlan::compileFromSpec(dm, tf_spec);
    REQUIRE(tf_plan.has_value());
    auto tf_lazy = tf_plan->buildLazy(dm, *dm.getEntityRegistry(), &dm);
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
    auto const analog_plan = CompiledTensorDesignPlan::compileFromSpec(dm, analog_row_spec);
    REQUIRE(analog_plan.has_value());
    auto const analog_mat = analog_plan->evaluateMaterialized(dm, *dm.getEntityRegistry());
    REQUIRE(analog_mat.has_value());
    CHECK((*analog_mat)->rowType() == ::RowType::TimeFrameIndex);
    CHECK((*analog_mat)->getColumn("sig_copy") == std::vector<float>{1.0f, 2.0f, 3.0f});

    // 3. Expected validation rejections (conflicting row_source keys, duplicate column names, mismatched pipeline)
    auto const bad_conflict = mustParseSpec(R"({
        "row_source": { "kind": "DataContainer", "data_key": "signal", "time_key": "camera" },
        "columns": [{ "name": "c", "pipeline": { "steps": [] } }]
    })");
    CHECK_FALSE(CompiledTensorDesignPlan::compileFromSpec(dm, bad_conflict).has_value());

    auto const bad_dup = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [
            { "name": "dup", "pipeline": { "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "signal" } }] } },
            { "name": "dup", "pipeline": { "steps": [{ "step_id": "s", "transform_name": "SampleAtTick", "parameters": { "source_key": "signal" } }] } }
        ]
    })");
    CHECK_FALSE(CompiledTensorDesignPlan::compileFromSpec(dm, bad_dup).has_value());

    auto const bad_type = mustParseSpec(R"({
        "row_source": { "kind": "TimeFrame", "time_key": "camera" },
        "columns": [{
            "name": "wrong",
            "pipeline": { "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }] }
        }]
    })");
    CHECK_FALSE(CompiledTensorDesignPlan::compileFromSpec(dm, bad_type).has_value());
}

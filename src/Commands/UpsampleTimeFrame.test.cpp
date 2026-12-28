/**
 * @file UpsampleTimeFrame.test.cpp
 * @brief Tests for UpsampleTimeFrame command
 */

#include "Commands/UpsampleTimeFrame.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandFactory.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/CreateDerivedTimeFrame.hpp"
#include "Commands/CreateLinearTimeFrame.hpp"
#include "Commands/CreateMaxValueTimeFrame.hpp"
#include "Commands/DeclareTimeFrame.hpp"
#include "Commands/Identity/RenameTimeFrame.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

using namespace commands;

namespace {

std::shared_ptr<DataManager> makeManagerWithSourceTimeFrame(
        std::string const & source_key,
        std::vector<int> const & times) {
    auto dm = std::make_shared<DataManager>();
    dm->setTime(TimeKey(source_key), std::make_shared<TimeFrame>(times), true);
    return dm;
}

}// namespace

TEST_CASE("UpsampleTimeFrame creates upsampled TimeFrame", "[commands][UpsampleTimeFrame]") {
    auto const dm = makeManagerWithSourceTimeFrame("camera_time", {0, 60, 120});

    UpsampleTimeFrame cmd(UpsampleTimeFrameParams{
            .source_time_key = "camera_time",
            .output_time_key = "camera_time_4x",
            .upsampling_factor = 4,
            .overwrite = false});

    CommandContext ctx;
    ctx.data_manager = dm;
    auto const result = cmd.execute(ctx);

    REQUIRE(result.success);
    REQUIRE(result.affected_keys == std::vector<std::string>{"camera_time_4x"});

    auto const output_tf = dm->getTime(TimeKey("camera_time_4x"));
    REQUIRE(output_tf != nullptr);
    REQUIRE(output_tf->getTotalFrameCount() == 9);
    CHECK(output_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
    CHECK(output_tf->getTimeAtIndex(TimeFrameIndex(4)) == ClockTicks(60));
    CHECK(output_tf->getTimeAtIndex(TimeFrameIndex(8)) == ClockTicks(120));
}

TEST_CASE("UpsampleTimeFrame errors when source TimeFrame is missing", "[commands][UpsampleTimeFrame]") {
    auto const dm = std::make_shared<DataManager>();

    UpsampleTimeFrame cmd(UpsampleTimeFrameParams{
            .source_time_key = "missing",
            .output_time_key = "camera_time_2x",
            .upsampling_factor = 2});

    CommandContext ctx;
    ctx.data_manager = dm;
    auto const result = cmd.execute(ctx);

    REQUIRE_FALSE(result.success);
    REQUIRE(result.error_message.find("missing") != std::string::npos);
}

TEST_CASE("UpsampleTimeFrame errors on duplicate output key", "[commands][UpsampleTimeFrame]") {
    auto const dm = makeManagerWithSourceTimeFrame("camera_time", {0, 60, 120});
    dm->setTime(TimeKey("camera_time_2x"), std::make_shared<TimeFrame>(std::vector<int>{0}), true);

    UpsampleTimeFrame cmd(UpsampleTimeFrameParams{
            .source_time_key = "camera_time",
            .output_time_key = "camera_time_2x",
            .upsampling_factor = 2,
            .overwrite = false});

    CommandContext ctx;
    ctx.data_manager = dm;
    auto const result = cmd.execute(ctx);

    REQUIRE_FALSE(result.success);
    REQUIRE(result.error_message.find("already exist") != std::string::npos);
}

TEST_CASE("UpsampleTimeFrame overwrite replaces existing output key", "[commands][UpsampleTimeFrame]") {
    auto const dm = makeManagerWithSourceTimeFrame("camera_time", {100, 200});
    dm->setTime(TimeKey("camera_time_2x"), std::make_shared<TimeFrame>(std::vector<int>{0}), true);

    UpsampleTimeFrame cmd(UpsampleTimeFrameParams{
            .source_time_key = "camera_time",
            .output_time_key = "camera_time_2x",
            .upsampling_factor = 2,
            .overwrite = true});

    CommandContext ctx;
    ctx.data_manager = dm;
    auto const result = cmd.execute(ctx);

    REQUIRE(result.success);

    auto const output_tf = dm->getTime(TimeKey("camera_time_2x"));
    REQUIRE(output_tf != nullptr);
    REQUIRE(output_tf->getTotalFrameCount() == 3);
    CHECK(output_tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(150));
}

TEST_CASE("UpsampleTimeFrame errors on invalid factor", "[commands][UpsampleTimeFrame]") {
    auto const dm = makeManagerWithSourceTimeFrame("camera_time", {0, 60});

    UpsampleTimeFrame cmd(UpsampleTimeFrameParams{
            .source_time_key = "camera_time",
            .output_time_key = "camera_time_0x",
            .upsampling_factor = 0});

    CommandContext ctx;
    ctx.data_manager = dm;
    auto const result = cmd.execute(ctx);

    REQUIRE_FALSE(result.success);
    REQUIRE(result.error_message.find("upsampling_factor") != std::string::npos);
}

TEST_CASE("UpsampleTimeFrameParams applies DefaultIfMissing for omitted fields",
          "[commands][UpsampleTimeFrame]") {
    auto const json = R"({"source_time_key":"camera_time","output_time_key":"camera_time_4x","upsampling_factor":4})";
    auto const parsed = rfl::json::read<UpsampleTimeFrameParams, rfl::DefaultIfMissing>(json);
    REQUIRE(parsed);
    auto const & val = parsed.value();
    CHECK(val.source_time_key == "camera_time");
    CHECK(val.output_time_key == "camera_time_4x");
    CHECK(val.upsampling_factor == 4);
    CHECK_FALSE(val.overwrite);
}

TEST_CASE("createCommand creates UpsampleTimeFrame from valid params", "[commands][UpsampleTimeFrame]") {
    REQUIRE(isKnownCommandName("UpsampleTimeFrame"));

    auto const json = R"({"source_time_key":"camera_time","output_time_key":"camera_time_4x","upsampling_factor":4})";
    auto cmd = CommandRegistry::instance().create("UpsampleTimeFrame", json);
    REQUIRE(cmd != nullptr);
    REQUIRE(cmd->commandName() == "UpsampleTimeFrame");
}

// ============================================================================
// DeclareTimeFrame tests
// ============================================================================

TEST_CASE("DeclareTimeFrame creates 0-frame stub, guards live container refs on undo, and handles pre-existing clocks",
          "[commands][DeclareTimeFrame]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    SECTION("Fresh stub creation, live-container undo guard, and rename-safe undo") {
        DeclareTimeFrame decl(DeclareTimeFrameParams{.time_key = "synth_clk"});
        REQUIRE(decl.isUndoable());
        auto const exec_res = decl.execute(ctx);
        REQUIRE(exec_res.success);
        CHECK(exec_res.affected_keys == std::vector<std::string>{"synth_clk"});

        auto const stub_tf = dm->getTime(TimeKey("synth_clk"));
        REQUIRE(stub_tf != nullptr);
        CHECK(stub_tf->getTotalFrameCount() == 0);

        // Bind a container to synth_clk -> undo must refuse while referenced
        dm->setData<PointData>("pts", TimeKey("synth_clk"));
        auto const blocked_undo = decl.undo(ctx);
        CHECK_FALSE(blocked_undo.success);
        CHECK(dm->hasTime(TimeKey("synth_clk")));

        // Delete the container, rename the stub clock, then undo removes renamed clock
        REQUIRE(dm->deleteData("pts"));
        RenameTimeFrame rename_cmd(
                RenameTimeFrameParams{.old_time_key = "synth_clk", .new_time_key = "renamed_clk"});
        REQUIRE(rename_cmd.execute(ctx).success);
        CHECK(dm->hasTime(TimeKey("renamed_clk")));

        auto const ok_undo = decl.undo(ctx);
        INFO(ok_undo.error_message);
        REQUIRE(ok_undo.success);
        CHECK_FALSE(dm->hasTime(TimeKey("renamed_clk")));
        CHECK_FALSE(dm->hasTime(TimeKey("synth_clk")));
    }

    SECTION("Pre-existing populated clock: reject_if_populated=true fails; false is an untouched no-op") {
        dm->setTime(
                TimeKey("cam"),
                std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20}),
                /*overwrite=*/true);

        DeclareTimeFrame strict_decl(DeclareTimeFrameParams{
                .time_key = "cam",
                .reject_if_populated = true});
        CHECK_FALSE(strict_decl.execute(ctx).success);
        CHECK(dm->getTime(TimeKey("cam"))->getTotalFrameCount() == 3);

        DeclareTimeFrame noop_decl(DeclareTimeFrameParams{
                .time_key = "cam",
                .reject_if_populated = false});
        REQUIRE(noop_decl.execute(ctx).success);
        CHECK(dm->getTime(TimeKey("cam"))->getTotalFrameCount() == 3);

        // Undo of a no-op DeclareTimeFrame leaves pre-existing clock untouched
        REQUIRE(noop_decl.undo(ctx).success);
        REQUIRE(dm->getTime(TimeKey("cam")) != nullptr);
        CHECK(dm->getTime(TimeKey("cam"))->getTotalFrameCount() == 3);
    }
}

// ============================================================================
// CreateLinearTimeFrame tests
// ============================================================================

TEST_CASE("CreateLinearTimeFrame synthesizes linear clocks and restores overwritten FileOriginRecord on undo",
          "[commands][CreateLinearTimeFrame]") {
    using Neuralyzer::Entity::Lineage::FileOriginRecord;

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    // Seed a file-loaded clock with FileOriginRecord
    dm->setTime(
            TimeKey("lin_clk"),
            std::make_shared<TimeFrame>(std::vector<int>{0, 5}),
            /*overwrite=*/true,
            ContainerOrigin::LoadedFromFile);
    EntityId const clk_id = dm->resolveTimeKey(TimeKey("lin_clk"));
    REQUIRE(clk_id.isValid());
    FileOriginRecord const orig_file{
            .filepath = "/data/lin_clk.bin",
            .format = "uint16_length",
            .data_type = "TimeFrame",
            .load_params_json = "{}"};
    dm->getEntityRegistry()->setFileOrigin(clk_id, orig_file);

    // Reject collision when overwrite=false
    CreateLinearTimeFrame no_overwrite(CreateLinearTimeFrameParams{
            .output_time_key = "lin_clk",
            .count = 4,
            .overwrite = false});
    CHECK_FALSE(no_overwrite.execute(ctx).success);

    // Reject invalid count / step_ticks
    CHECK_FALSE(CreateLinearTimeFrame(
                        CreateLinearTimeFrameParams{.output_time_key = "bad", .count = 0})
                        .execute(ctx)
                        .success);
    CHECK_FALSE(CreateLinearTimeFrame(CreateLinearTimeFrameParams{
                                              .output_time_key = "bad",
                                              .count = 5,
                                              .step_ticks = 0})
                        .execute(ctx)
                        .success);

    // Overwrite existing file-backed clock with linear clock [100, 125, 150, 175]
    CreateLinearTimeFrame cmd(CreateLinearTimeFrameParams{
            .output_time_key = "lin_clk",
            .count = 4,
            .start_tick = 100,
            .step_ticks = 25,
            .overwrite = true});
    REQUIRE(cmd.execute(ctx).success);

    auto const tf = dm->getTime(TimeKey("lin_clk"));
    REQUIRE(tf != nullptr);
    REQUIRE(tf->getTotalFrameCount() == 4);
    CHECK(tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(100));
    CHECK(tf->getTimeAtIndex(TimeFrameIndex(3)) == ClockTicks(175));
    CHECK(dm->getEntityRegistry()->containerOrigin(clk_id) == ContainerOrigin::Derived);
    CHECK_FALSE(dm->getEntityRegistry()->fileOrigin(clk_id).has_value());

    // Undo restores previous TimeFrame, LoadedFromFile origin, and FileOriginRecord
    REQUIRE(cmd.undo(ctx).success);
    auto const restored = dm->getTime(TimeKey("lin_clk"));
    REQUIRE(restored != nullptr);
    CHECK(restored->getTotalFrameCount() == 2);
    CHECK(restored->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(5));
    CHECK(dm->getEntityRegistry()->containerOrigin(clk_id) == ContainerOrigin::LoadedFromFile);
    CHECK(dm->getEntityRegistry()->fileOrigin(clk_id) == orig_file);
}

// ============================================================================
// CreateDerivedTimeFrame & CreateMaxValueTimeFrame tests
// ============================================================================

TEST_CASE("CreateDerivedTimeFrame commits 2-input ProvenanceDag OpNode and supports interval/event undo",
          "[commands][CreateDerivedTimeFrame][provenance]") {
    using Neuralyzer::Entity::Lineage::OpInputKind;

    auto dm = std::make_shared<DataManager>();
    dm->setTime(
            TimeKey("daq_clk"),
            std::make_shared<TimeFrame>(std::vector<int>{10, 20, 30, 40, 50, 60}),
            /*overwrite=*/true);

    CommandContext ctx;
    ctx.data_manager = dm;

    // Declare empty stub clock and bind intervals to it (verifies getStoredInterval + source_time_key)
    DeclareTimeFrame decl_stub(DeclareTimeFrameParams{.time_key = "trial_clk"});
    REQUIRE(decl_stub.execute(ctx).success);

    auto intervals = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(2)},
            TimeFrameInterval{TimeFrameIndex(4), TimeFrameIndex(5)}});
    dm->setData<DigitalIntervalSeries>("trials", intervals, TimeKey("trial_clk"));

    CreateDerivedTimeFrame derive_end(CreateDerivedTimeFrameParams{
            .output_time_key = "trial_clk",
            .source_time_key = "daq_clk",
            .source_series_key = "trials",
            .source_type = "interval",
            .edge = std::string("end"),
            .overwrite = true});
    auto const res = derive_end.execute(ctx);
    INFO(res.error_message);
    REQUIRE(res.success);

    auto const derived_tf = dm->getTime(TimeKey("trial_clk"));
    REQUIRE(derived_tf != nullptr);
    REQUIRE(derived_tf->getTotalFrameCount() == 2);
    CHECK(derived_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(30));
    CHECK(derived_tf->getTimeAtIndex(TimeFrameIndex(1)) == ClockTicks(60));
    // setTime(overwrite=true) automatically propagated derived_tf to bound intervals!
    CHECK(intervals->getTimeFrame() == derived_tf);

    // Verify 2-input ProvenanceDag OpNode (TimeFrameClock + DataContainer)
    EntityId const out_clk_id = dm->resolveTimeKey(TimeKey("trial_clk"));
    auto const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    VersionedEntityId const out_vid = reg->versionedId(out_clk_id);
    auto const op_opt = reg->findProducerOp(out_vid);
    REQUIRE(op_opt.has_value());
    if (op_opt.has_value()) {
        auto const & node = *op_opt;
        REQUIRE(node.inputs.size() == 2U);
        CHECK(node.inputs[0].kind == OpInputKind::TimeFrameClock);
        CHECK(node.inputs[0].source.id == dm->resolveTimeKey(TimeKey("daq_clk")));
        CHECK(node.inputs[1].kind == OpInputKind::DataContainer);
        CHECK(node.inputs[1].source.id == dm->resolveDataKey("trials"));
    }

    // Undo restores the 0-frame stub clock and propagates stub back to bound intervals
    REQUIRE(derive_end.undo(ctx).success);
    REQUIRE(dm->getTime(TimeKey("trial_clk")) != nullptr);
    CHECK(dm->getTime(TimeKey("trial_clk"))->getTotalFrameCount() == 0);
    CHECK(intervals->getTimeFrame()->getTotalFrameCount() == 0);

    // Event overload: rejects relative-time series cleanly without throwing
    auto rel_events = DigitalEventSeries::createFromRelativeClockTicks(
            {ClockTicks{0}, ClockTicks{5}}, {EntityId{0}, EntityId{0}});
    dm->setData<DigitalEventSeries>("rel_ev", rel_events, TimeKey("daq_clk"));
    CreateDerivedTimeFrame bad_rel(CreateDerivedTimeFrameParams{
            .output_time_key = "ev_clk",
            .source_time_key = "daq_clk",
            .source_series_key = "rel_ev",
            .source_type = "event"});
    CHECK_FALSE(bad_rel.execute(ctx).success);
    CHECK_FALSE(dm->hasTime(TimeKey("ev_clk")));
}

TEST_CASE("CreateMaxValueTimeFrame queries storageTimeBounds across container types and commits 1-input OpNode",
          "[commands][CreateMaxValueTimeFrame][provenance]") {
    using Neuralyzer::Entity::Lineage::OpInputKind;

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    // Declare stub clock, load PointData onto stub clock with max frame index 5
    DeclareTimeFrame decl(DeclareTimeFrameParams{.time_key = "cam_max"});
    REQUIRE(decl.execute(ctx).success);

    auto pts = std::make_shared<PointData>(std::map<TimeFrameIndex, Point2D<float>>{
            {TimeFrameIndex(2), Point2D<float>{1.0f, 2.0f}},
            {TimeFrameIndex(5), Point2D<float>{3.0f, 4.0f}}});
    dm->setData<PointData>("pts", pts, TimeKey("cam_max"));

    // start_value > max_index must fail cleanly
    CHECK_FALSE(CreateMaxValueTimeFrame(CreateMaxValueTimeFrameParams{
                                                .output_time_key = "bad_max",
                                                .source_data_key = "pts",
                                                .start_value = 10})
                        .execute(ctx)
                        .success);

    // Ordinal TensorData has no storageTimeBounds -> must fail cleanly
    auto ord_tensor = std::make_shared<TensorData>(
            TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2));
    dm->setData<TensorData>("ord_ten", ord_tensor, TimeKey("time"));
    CHECK_FALSE(CreateMaxValueTimeFrame(CreateMaxValueTimeFrameParams{
                                                .output_time_key = "bad_ord",
                                                .source_data_key = "ord_ten"})
                        .execute(ctx)
                        .success);

    // Valid synthesis with start_value = 1 -> [1, 2, 3, 4, 5] (5 frames)
    CreateMaxValueTimeFrame max_cmd(CreateMaxValueTimeFrameParams{
            .output_time_key = "cam_max",
            .source_data_key = "pts",
            .start_value = 1,
            .overwrite = true});
    auto const res = max_cmd.execute(ctx);
    INFO(res.error_message);
    REQUIRE(res.success);

    auto const max_tf = dm->getTime(TimeKey("cam_max"));
    REQUIRE(max_tf != nullptr);
    REQUIRE(max_tf->getTotalFrameCount() == 5);
    CHECK(max_tf->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(1));
    CHECK(max_tf->getTimeAtIndex(TimeFrameIndex(4)) == ClockTicks(5));
    CHECK(pts->getTimeFrame() == max_tf);

    // Verify 1-input ProvenanceDag OpNode (DataContainer)
    EntityId const out_clk_id = dm->resolveTimeKey(TimeKey("cam_max"));
    auto const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    auto const op_opt = reg->findProducerOp(reg->versionedId(out_clk_id));
    REQUIRE(op_opt.has_value());
    if (op_opt.has_value()) {
        auto const & node = *op_opt;
        REQUIRE(node.inputs.size() == 1U);
        CHECK(node.inputs[0].kind == OpInputKind::DataContainer);
        CHECK(node.inputs[0].source.id == dm->resolveDataKey("pts"));
    }

    // Undo restores stub clock
    REQUIRE(max_cmd.undo(ctx).success);
    CHECK(dm->getTime(TimeKey("cam_max"))->getTotalFrameCount() == 0);
}

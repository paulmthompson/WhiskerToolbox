/**
 * @file IdentityCommands.test.cpp
 * @brief Unit tests for Container & Ownership Identity Commands:
 *        RenameData, RenameTimeFrame, SetTimeFrame, DeleteData, MoveByEntityIds, DeleteByEntityIds
 */

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/Core/Validation.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/FlipEventAtTime.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/SetEventAtTime.hpp"
#include "Commands/Identity/CloneData.hpp"
#include "Commands/Identity/CopyByEntityIds.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/Identity/DeleteData.hpp"
#include "Commands/Identity/MoveByEntityIds.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "Commands/Identity/RenameTimeFrame.hpp"
#include "Commands/Identity/SetTimeFrame.hpp"
#include "Commands/UpsampleTimeFrame.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/Entity/EntityInvariantChecker.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <rfl/json.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using namespace commands;

namespace {

void requireWorkspaceInvariants(DataManager & dm) {
    auto const report = Neuralyzer::Entity::validateEntityInvariants(dm);
    if (!report.ok()) {
        UNSCOPED_INFO(report.violations.front());
    }
    REQUIRE(report.ok());
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
CommandDescriptor makeDesc(std::string const & name, std::string const & json) {
    CommandDescriptor d;
    d.command_name = name;
    d.parameters = rfl::json::read<rfl::Generic>(json).value();
    return d;
}

}// namespace

TEST_CASE("Identity Commands are registered with schemas and undo metadata",
          "[commands][identity][registry]") {
    auto & reg = CommandRegistry::instance();
    for (std::string const & name:
         {"RenameData",
          "RenameTimeFrame",
          "SetTimeFrame",
          "DeleteData",
          "MoveByEntityIds",
          "DeleteByEntityIds",
          "CloneData",
          "CopyByEntityIds"}) {
        INFO("Checking command: " << name);
        REQUIRE(reg.isKnown(name));
        auto const info = reg.commandInfo(name);
        REQUIRE(info.has_value());
        CHECK(info->supports_undo);                        // NOLINT(bugprone-unchecked-optional-access)
        CHECK_FALSE(info->parameter_schema.fields.empty());// NOLINT(bugprone-unchecked-optional-access)
    }
}

TEST_CASE("RenameData renames container alias in O(1) with collision check and undo",
          "[commands][identity][rename_data]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    {
        CommandGuard const guard;
        auto pts = std::make_shared<PointData>();
        (void) pts->addAtTime(TimeFrameIndex{5}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        (void) pts->addAtTime(TimeFrameIndex{8}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
        dm->setData("whisker_pts", pts, TimeKey("time"));
        dm->setData<PointData>("existing_pts", TimeKey("time"));
    }

    EntityId const cid = dm->resolveDataKey("whisker_pts");
    REQUIRE(cid.isValid());
    auto const pts = dm->getData<PointData>(cid);
    std::uint32_t const initial_ver = pts->version();
    std::vector<EntityId> orig_ids;
    for (auto const e: pts->elementsView()) {
        orig_ids.push_back(e.id());
    }

    // Collision rejected
    {
        RenameData collide_cmd(RenameDataParams{.old_key = "whisker_pts", .new_key = "existing_pts"});
        auto const res = collide_cmd.execute(ctx);
        REQUIRE_FALSE(res.success);
        CHECK(dm->hasData("whisker_pts"));
    }

    // Missing source rejected
    {
        RenameData missing_cmd(RenameDataParams{.old_key = "no_such_key", .new_key = "renamed_pts"});
        REQUIRE_FALSE(missing_cmd.execute(ctx).success);
    }

    // Happy path + round-trip JSON + undo
    auto cmd = CommandRegistry::instance().create(
            "RenameData", R"({"old_key":"whisker_pts","new_key":"whisker_pts_v2"})");
    REQUIRE(cmd != nullptr);
    REQUIRE(cmd->isUndoable());

    auto const exec_res = cmd->execute(ctx);
    REQUIRE(exec_res.success);
    CHECK_FALSE(dm->hasData("whisker_pts"));
    CHECK(dm->resolveDataKey("whisker_pts_v2") == cid);
    CHECK(pts->version() == initial_ver);
    requireWorkspaceInvariants(*dm);

    std::vector<EntityId> after_ids;
    for (auto const e: pts->elementsView()) {
        after_ids.push_back(e.id());
    }
    CHECK(after_ids == orig_ids);

    auto const undo_res = cmd->undo(ctx);
    REQUIRE(undo_res.success);
    CHECK_FALSE(dm->hasData("whisker_pts_v2"));
    CHECK(dm->resolveDataKey("whisker_pts") == cid);
    CHECK(pts->version() == initial_ver);
    requireWorkspaceInvariants(*dm);
}

TEST_CASE("RenameTimeFrame renames clock alias in O(1) updating containers and TimeEntities with undo",
          "[commands][identity][rename_timeframe]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    std::vector<int> const ticks{0, 10, 20, 30, 40};
    REQUIRE(dm->setTime(TimeKey("cam_30hz"), std::make_shared<TimeFrame>(ticks)));
    EntityId const clock_id = dm->resolveTimeKey(TimeKey("cam_30hz"));
    REQUIRE(clock_id.isValid());

    EntityId const time_eid =
            Neuralyzer::Entity::ensureTimeEntityId(*dm, TimeKey("cam_30hz"), TimeFrameIndex{2});
    REQUIRE(time_eid.isValid());

    {
        CommandGuard const guard;
        dm->setData<PointData>("cam_pts", TimeKey("cam_30hz"));
    }

    // Collision with default 'time' rejected
    {
        RenameTimeFrame collide_cmd(
                RenameTimeFrameParams{.old_time_key = "cam_30hz", .new_time_key = "time"});
        REQUIRE_FALSE(collide_cmd.execute(ctx).success);
    }

    RenameTimeFrame cmd(
            RenameTimeFrameParams{.old_time_key = "cam_30hz", .new_time_key = "highspeed_cam"});
    REQUIRE(cmd.execute(ctx).success);
    CHECK_FALSE(dm->hasTime(TimeKey("cam_30hz")));
    CHECK(dm->resolveTimeKey(TimeKey("highspeed_cam")) == clock_id);
    CHECK(dm->getTimeKey("cam_pts") == TimeKey("highspeed_cam"));

    auto const loc = dm->getEntityRegistry()->findLiveTimeEntity(time_eid);
    REQUIRE(loc.has_value());
    CHECK(dm->getEntityRegistry()->containerName(time_eid) == "highspeed_cam");
    requireWorkspaceInvariants(*dm);

    REQUIRE(cmd.undo(ctx).success);
    CHECK_FALSE(dm->hasTime(TimeKey("highspeed_cam")));
    CHECK(dm->resolveTimeKey(TimeKey("cam_30hz")) == clock_id);
    CHECK(dm->getTimeKey("cam_pts") == TimeKey("cam_30hz"));
    auto const restored_loc = dm->getEntityRegistry()->findLiveTimeEntity(time_eid);
    REQUIRE(restored_loc.has_value());
    CHECK(dm->getEntityRegistry()->containerName(time_eid) == "cam_30hz");
    requireWorkspaceInvariants(*dm);
}

TEST_CASE("SetTimeFrame rebinds container clock, bumps version when changed, and restores on undo",
          "[commands][identity][set_timeframe]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    REQUIRE(dm->setTime(TimeKey("daq_1khz"), std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3})));
    {
        CommandGuard const guard;
        auto ev = std::make_shared<DigitalEventSeries>();
        ev->addEvent(TimeFrameIndex{1});
        dm->setData("lick_events", ev, TimeKey("time"));
    }

    auto const ev = dm->getData<DigitalEventSeries>("lick_events");
    REQUIRE(ev != nullptr);
    std::uint32_t const v0 = ev->version();

    // Idempotent rebind to same clock does not bump version
    {
        SetTimeFrame same_cmd(SetTimeFrameParams{.data_key = "lick_events", .time_key = "time"});
        REQUIRE(same_cmd.execute(ctx).success);
        CHECK(ev->version() == v0);
        REQUIRE(same_cmd.undo(ctx).success);
        CHECK(ev->version() == v0);
    }

    // Rebind to different clock bumps version, and undo bumps version while restoring original clock
    SetTimeFrame rebind_cmd(SetTimeFrameParams{.data_key = "lick_events", .time_key = "daq_1khz"});
    REQUIRE(rebind_cmd.execute(ctx).success);
    CHECK(dm->getTimeKey("lick_events") == TimeKey("daq_1khz"));
    CHECK(ev->getTimeFrame() == dm->getTime(TimeKey("daq_1khz")));
    CHECK(ev->version() == v0 + 1U);
    requireWorkspaceInvariants(*dm);

    REQUIRE(rebind_cmd.undo(ctx).success);
    CHECK(dm->getTimeKey("lick_events") == TimeKey("time"));
    CHECK(ev->getTimeFrame() == dm->getTime(TimeKey("time")));
    CHECK(ev->version() == v0 + 2U);
    requireWorkspaceInvariants(*dm);
}

TEST_CASE("DeleteData tombstones container and elements and restores under fresh EntityIds on undo",
          "[commands][identity][delete_data]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    REQUIRE(dm->setTime(TimeKey("cam_clk"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20})));
    EntityId old_cid{0};
    std::vector<EntityId> old_elem_ids;
    {
        CommandGuard const guard;
        auto lines = std::make_shared<LineData>();
        (void) lines->addAtTime(
                TimeFrameIndex{0}, Line2D({1.0f, 2.0f}, {3.0f, 4.0f}), NotifyObservers::No);
        (void) lines->addAtTime(
                TimeFrameIndex{2}, Line2D({5.0f, 6.0f}, {7.0f, 8.0f}), NotifyObservers::No);
        auto const w = dm->writeData(
                "disk_lines",
                lines,
                TimeKey("cam_clk"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::LoadedFromFile});
        REQUIRE(w.ok());
        old_cid = w.container_id;
        for (auto const e: lines->elementsView()) {
            old_elem_ids.push_back(e.id());
        }
    }
    REQUIRE(old_elem_ids.size() == 2U);

    DeleteData del_cmd(DeleteDataParams{.data_key = "disk_lines"});
    REQUIRE(del_cmd.execute(ctx).success);
    CHECK_FALSE(dm->hasData("disk_lines"));
    CHECK_FALSE(dm->getEntityRegistry()->isAlive(old_cid));
    for (EntityId const eid: old_elem_ids) {
        CHECK_FALSE(dm->getEntityRegistry()->isAlive(eid));
    }
    requireWorkspaceInvariants(*dm);

    // Undo restores payload, clock, and ContainerOrigin under brand-new non-resurrected EntityIds
    REQUIRE(del_cmd.undo(ctx).success);
    EntityId const restored_cid = dm->resolveDataKey("disk_lines");
    REQUIRE(restored_cid.isValid());
    CHECK(restored_cid != old_cid);
    CHECK(dm->getTimeKey(restored_cid) == TimeKey("cam_clk"));
    CHECK(dm->getEntityRegistry()->containerOrigin(restored_cid) ==
          ContainerOrigin::LoadedFromFile);

    auto const restored_lines = dm->getData<LineData>(restored_cid);
    REQUIRE(restored_lines != nullptr);
    REQUIRE(restored_lines->getTotalEntryCount() == 2U);
    for (auto const e: restored_lines->elementsView()) {
        CHECK(dm->getEntityRegistry()->isAlive(e.id()));
        CHECK(std::ranges::find(old_elem_ids, e.id()) == old_elem_ids.end());
    }
    requireWorkspaceInvariants(*dm);
}

TEST_CASE("MoveByEntityIds supports explicit IDs, GroupIds, cross-clock conversion, and exact-timestamp undo",
          "[commands][identity][move_by_entity_ids]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    // 1000 Hz clock (ticks 0..100 step 1) vs 100 Hz clock (ticks 0..100 step 10)
    std::vector<int> fast_ticks(101);
    for (int i = 0; i <= 100; ++i) {
        fast_ticks[static_cast<std::size_t>(i)] = i;
    }
    std::vector<int> slow_ticks(11);
    for (int i = 0; i <= 10; ++i) {
        slow_ticks[static_cast<std::size_t>(i)] = i * 10;
    }
    REQUIRE(dm->setTime(TimeKey("fast_1khz"), std::make_shared<TimeFrame>(fast_ticks)));
    REQUIRE(dm->setTime(TimeKey("slow_100hz"), std::make_shared<TimeFrame>(slow_ticks)));

    SECTION("Ragged PointData cross-clock move by GroupId restores exact sub-frame timestamps on undo") {
        {
            CommandGuard const guard;
            auto src = std::make_shared<PointData>();
            (void) src->addAtTime(TimeFrameIndex{21}, Point2D<float>{1.0f, 1.0f}, NotifyObservers::No);
            (void) src->addAtTime(TimeFrameIndex{22}, Point2D<float>{2.0f, 2.0f}, NotifyObservers::No);
            (void) src->addAtTime(TimeFrameIndex{74}, Point2D<float>{3.0f, 3.0f}, NotifyObservers::No);
            dm->setData("src_pts", src, TimeKey("fast_1khz"));
            dm->setData<PointData>("dst_pts", TimeKey("slow_100hz"));
        }

        auto const src = dm->getData<PointData>("src_pts");
        auto const dst = dm->getData<PointData>("dst_pts");
        std::vector<EntityId> ids;
        for (auto const e: src->elementsView()) {
            ids.push_back(e.id());
        }
        REQUIRE(ids.size() == 3U);

        GroupId const gid = dm->getEntityGroupManager()->createGroup("selected_pts");
        dm->getEntityGroupManager()->addEntityToGroup(gid, ids[0]);// t=21 -> slow idx 2 (tick 20)
        dm->getEntityGroupManager()->addEntityToGroup(gid, ids[1]);// t=22 -> slow idx 2 (tick 20)

        // Cross-clock move without convert_clock=true is rejected
        {
            MoveByEntityIds reject_cmd(MoveByEntityIdsParams{
                    .source_key = "src_pts",
                    .destination_key = "dst_pts",
                    .group_id = gid.id,
                    .convert_clock = false});
            REQUIRE_FALSE(reject_cmd.execute(ctx).success);
            CHECK(src->getTotalEntryCount() == 3U);
            CHECK(dst->getTotalEntryCount() == 0U);
        }

        // Cross-clock move with convert_clock=true maps both t=21 and t=22 to slow frame 2
        MoveByEntityIds move_cmd(MoveByEntityIdsParams{
                .source_key = "src_pts",
                .destination_key = "dst_pts",
                .group_id = gid.id,
                .convert_clock = true});
        REQUIRE(move_cmd.execute(ctx).success);
        CHECK(src->getTotalEntryCount() == 1U);
        CHECK(dst->getTotalEntryCount() == 2U);
        CHECK(dst->findTimeByEntityId(ids[0]) == TimeFrameIndex{2});
        CHECK(dst->findTimeByEntityId(ids[1]) == TimeFrameIndex{2});
        CHECK(dm->getEntityGroupManager()->isEntityInGroup(gid, ids[0]));
        CHECK(dm->getEntityGroupManager()->isEntityInGroup(gid, ids[1]));
        requireWorkspaceInvariants(*dm);

        // Undo restores exact original sub-frame timestamps 21 and 22 (not lossy 20!)
        REQUIRE(move_cmd.undo(ctx).success);
        CHECK(src->getTotalEntryCount() == 3U);
        CHECK(dst->getTotalEntryCount() == 0U);
        CHECK(src->findTimeByEntityId(ids[0]) == TimeFrameIndex{21});
        CHECK(src->findTimeByEntityId(ids[1]) == TimeFrameIndex{22});
        CHECK(src->findTimeByEntityId(ids[2]) == TimeFrameIndex{74});
        requireWorkspaceInvariants(*dm);
    }

    SECTION("DigitalEventSeries cross-clock move skips colliding coarse timestamps cleanly") {
        {
            CommandGuard const guard;
            auto src = std::make_shared<DigitalEventSeries>();
            src->addEvent(TimeFrameIndex{21});// maps to slow idx 2
            src->addEvent(TimeFrameIndex{22});// also maps to slow idx 2 -> collides in batch!
            src->addEvent(TimeFrameIndex{53});// maps to slow idx 5
            dm->setData("src_ev", src, TimeKey("fast_1khz"));
            dm->setData<DigitalEventSeries>("dst_ev", TimeKey("slow_100hz"));
        }

        auto const src = dm->getData<DigitalEventSeries>("src_ev");
        auto const dst = dm->getData<DigitalEventSeries>("dst_ev");
        std::vector<std::uint64_t> raw_ids;
        raw_ids.reserve(src->size());
        for (std::size_t i = 0U; i < src->size(); ++i) {
            raw_ids.push_back(src->getStoredEntityId(i).id);
        }
        REQUIRE(raw_ids.size() == 3U);

        MoveByEntityIds move_cmd(MoveByEntityIdsParams{
                .source_key = "src_ev",
                .destination_key = "dst_ev",
                .entity_ids = raw_ids,
                .convert_clock = true});
        REQUIRE(move_cmd.execute(ctx).success);
        // Event at 21 and event at 53 move to slow indices 2 and 5; colliding event at 22 stays in src_ev!
        CHECK(dst->size() == 2U);
        CHECK(src->size() == 1U);
        CHECK(src->getStoredEvent(0U) == TimeFrameIndex{22});
        requireWorkspaceInvariants(*dm);

        // Undo returns the 2 moved events to exact fast indices 21 and 53
        REQUIRE(move_cmd.undo(ctx).success);
        CHECK(dst->size() == 0U);
        REQUIRE(src->size() == 3U);
        CHECK(src->getStoredEvent(0U) == TimeFrameIndex{21});
        CHECK(src->getStoredEvent(1U) == TimeFrameIndex{22});
        CHECK(src->getStoredEvent(2U) == TimeFrameIndex{53});
        requireWorkspaceInvariants(*dm);
    }

    SECTION("Storage ownership and cross-clock guards run before empty-ID and self-move shortcuts") {
        REQUIRE(dm->setTime(TimeKey("empty_clk"), std::make_shared<TimeFrame>(std::vector<int>{})));

        std::vector<EntityId> base_pt_ids;
        {
            CommandGuard const guard;
            auto base_pts = std::make_shared<PointData>();
            (void) base_pts->addAtTime(TimeFrameIndex{10}, Point2D<float>{1.0f, 1.0f}, NotifyObservers::No);
            (void) base_pts->addAtTime(TimeFrameIndex{20}, Point2D<float>{2.0f, 2.0f}, NotifyObservers::No);
            (void) base_pts->addAtTime(TimeFrameIndex{30}, Point2D<float>{3.0f, 3.0f}, NotifyObservers::No);
            dm->setData("base_pts", base_pts, TimeKey("fast_1khz"));
            for (auto const e: base_pts->elementsView()) {
                base_pt_ids.push_back(e.id());
            }
            REQUIRE(base_pt_ids.size() == 3U);

            // Non-contiguous 2-element view ({id0, id2}) so isStorageContiguous() == false
            auto view_pts = PointData::createView(
                    base_pts, std::unordered_set<EntityId>{base_pt_ids[0], base_pt_ids[2]});
            REQUIRE_FALSE(view_pts->isStorageContiguous());
            dm->setData("view_pts", view_pts, TimeKey("fast_1khz"));

            dm->setData<PointData>("slow_pts", TimeKey("slow_100hz"));
            dm->setData<PointData>("empty_clk_pts", TimeKey("empty_clk"));

            auto base_ev = std::make_shared<DigitalEventSeries>();
            base_ev->addEvent(TimeFrameIndex{10});
            base_ev->addEvent(TimeFrameIndex{30});
            dm->setData("base_ev", base_ev, TimeKey("fast_1khz"));

            auto view_ev = DigitalEventSeries::createView(
                    std::const_pointer_cast<DigitalEventSeries const>(base_ev),
                    TimeFrameIndex{0},
                    TimeFrameIndex{50});
            REQUIRE(view_ev->isView());
            dm->setData("view_ev", view_ev, TimeKey("fast_1khz"));
        }

        GroupId const empty_gid = dm->getEntityGroupManager()->createGroup("empty_group");

        // 1. View storage rejected even on self-move or empty entity_ids / empty group
        {
            MoveByEntityIds self_view_pts(MoveByEntityIdsParams{
                    .source_key = "view_pts",
                    .destination_key = "view_pts",
                    .entity_ids = std::vector<std::uint64_t>{base_pt_ids[0].id}});
            CHECK_FALSE(self_view_pts.execute(ctx).success);

            MoveByEntityIds empty_ids_view_pts(MoveByEntityIdsParams{
                    .source_key = "view_pts",
                    .destination_key = "base_pts",
                    .entity_ids = std::vector<std::uint64_t>{}});
            CHECK_FALSE(empty_ids_view_pts.execute(ctx).success);

            MoveByEntityIds self_view_ev(MoveByEntityIdsParams{
                    .source_key = "view_ev",
                    .destination_key = "view_ev",
                    .entity_ids = std::vector<std::uint64_t>{}});
            CHECK_FALSE(self_view_ev.execute(ctx).success);

            MoveByEntityIds dst_view_ev(MoveByEntityIdsParams{
                    .source_key = "base_ev",
                    .destination_key = "view_ev",
                    .group_id = empty_gid.id});
            CHECK_FALSE(dst_view_ev.execute(ctx).success);
        }

        // 2. Cross-clock mismatch and empty-TimeFrame rejected even when requested_ids is empty
        {
            MoveByEntityIds cross_clock_empty_ids(MoveByEntityIdsParams{
                    .source_key = "base_pts",
                    .destination_key = "slow_pts",
                    .entity_ids = std::vector<std::uint64_t>{},
                    .convert_clock = false});
            CHECK_FALSE(cross_clock_empty_ids.execute(ctx).success);

            MoveByEntityIds cross_clock_empty_group(MoveByEntityIdsParams{
                    .source_key = "base_pts",
                    .destination_key = "slow_pts",
                    .group_id = empty_gid.id,
                    .convert_clock = false});
            CHECK_FALSE(cross_clock_empty_group.execute(ctx).success);

            MoveByEntityIds empty_tf_convert(MoveByEntityIdsParams{
                    .source_key = "base_pts",
                    .destination_key = "empty_clk_pts",
                    .entity_ids = std::vector<std::uint64_t>{},
                    .convert_clock = true});
            CHECK_FALSE(empty_tf_convert.execute(ctx).success);
        }

        // 3. Valid owning containers still succeed as no-ops on self-move or empty IDs
        {
            MoveByEntityIds valid_self_move(MoveByEntityIdsParams{
                    .source_key = "base_pts",
                    .destination_key = "base_pts",
                    .entity_ids = std::vector<std::uint64_t>{base_pt_ids[0].id}});
            REQUIRE(valid_self_move.execute(ctx).success);
            REQUIRE(valid_self_move.undo(ctx).success);

            MoveByEntityIds valid_cross_clock_empty(MoveByEntityIdsParams{
                    .source_key = "base_pts",
                    .destination_key = "slow_pts",
                    .entity_ids = std::vector<std::uint64_t>{},
                    .convert_clock = true});
            REQUIRE(valid_cross_clock_empty.execute(ctx).success);
            REQUIRE(valid_cross_clock_empty.undo(ctx).success);
        }
    }
}

TEST_CASE("DeleteByEntityIds deletes and restores across all 5 discrete container types",
          "[commands][identity][delete_by_entity_ids]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    {
        CommandGuard const guard;
        auto pts = std::make_shared<PointData>();
        (void) pts->addAtTime(TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        (void) pts->addAtTime(TimeFrameIndex{2}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
        dm->setData("pts", pts, TimeKey("time"));

        auto lines = std::make_shared<LineData>();
        (void) lines->addAtTime(
                TimeFrameIndex{3}, Line2D({1.0f, 2.0f}, {3.0f, 4.0f}), NotifyObservers::No);
        dm->setData("lines", lines, TimeKey("time"));

        auto masks = std::make_shared<MaskData>();
        (void) masks->addAtTime(
                TimeFrameIndex{4},
                Mask2D(std::vector<Point2D<uint32_t>>{{1U, 1U}, {2U, 2U}}),
                NotifyObservers::No);
        dm->setData("masks", masks, TimeKey("time"));

        auto ev = std::make_shared<DigitalEventSeries>();
        ev->addEvent(TimeFrameIndex{10});
        ev->addEvent(TimeFrameIndex{20});
        dm->setData("events", ev, TimeKey("time"));

        auto iv = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{15}},
                 TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{25}}});
        dm->setData("intervals", iv, TimeKey("time"));
    }

    GroupId const gid = dm->getEntityGroupManager()->createGroup("trash_bin");
    EntityId const del_pt = dm->getData<PointData>("pts")->elementsView().begin().operator*().id();
    EntityId const del_line =
            dm->getData<LineData>("lines")->elementsView().begin().operator*().id();
    EntityId const del_mask =
            dm->getData<MaskData>("masks")->elementsView().begin().operator*().id();
    EntityId const del_ev = dm->getData<DigitalEventSeries>("events")->getStoredEntityId(0U);
    EntityId const del_iv = dm->getData<DigitalIntervalSeries>("intervals")->getStoredEntityId(0U);

    for (EntityId const id: {del_pt, del_line, del_mask, del_ev, del_iv}) {
        dm->getEntityGroupManager()->addEntityToGroup(gid, id);
    }

    std::vector<std::unique_ptr<ICommand>> undo_stack;
    for (std::string const & key: {"pts", "lines", "masks", "events", "intervals"}) {
        auto cmd = std::make_unique<DeleteByEntityIds>(
                DeleteByEntityIdsParams{.data_key = key, .group_id = gid.id});
        REQUIRE(cmd->execute(ctx).success);
        undo_stack.push_back(std::move(cmd));
    }

    CHECK(dm->getData<PointData>("pts")->getTotalEntryCount() == 1U);
    CHECK(dm->getData<LineData>("lines")->getTotalEntryCount() == 0U);
    CHECK(dm->getData<MaskData>("masks")->getTotalEntryCount() == 0U);
    CHECK(dm->getData<DigitalEventSeries>("events")->size() == 1U);
    CHECK(dm->getData<DigitalIntervalSeries>("intervals")->size() == 1U);
    CHECK(dm->getData<DigitalIntervalSeries>("intervals")->getStoredInterval(0U) ==
          TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{25}});
    for (EntityId const id: {del_pt, del_line, del_mask, del_ev, del_iv}) {
        CHECK_FALSE(dm->getEntityRegistry()->isAlive(id));
    }
    requireWorkspaceInvariants(*dm);

    // LIFO undo restores every deleted element under fresh non-resurrected EntityIds
    while (!undo_stack.empty()) {
        REQUIRE(undo_stack.back()->undo(ctx).success);
        undo_stack.pop_back();
    }

    CHECK(dm->getData<PointData>("pts")->getTotalEntryCount() == 2U);
    CHECK(dm->getData<LineData>("lines")->getTotalEntryCount() == 1U);
    CHECK(dm->getData<MaskData>("masks")->getTotalEntryCount() == 1U);
    CHECK(dm->getData<DigitalEventSeries>("events")->size() == 2U);
    CHECK(dm->getData<DigitalIntervalSeries>("intervals")->size() == 2U);
    for (EntityId const id: {del_pt, del_line, del_mask, del_ev, del_iv}) {
        CHECK_FALSE(dm->getEntityRegistry()->isAlive(id));
    }
    requireWorkspaceInvariants(*dm);
}

TEST_CASE("validateSequence validates container and element identity commands",
          "[commands][identity][validation]") {
    auto dm = std::make_shared<DataManager>();
    {
        CommandGuard const guard;
        dm->setData<PointData>("pts_a", TimeKey("time"));
        dm->setData<LineData>("lines_b", TimeKey("time"));
        dm->setData<AnalogTimeSeries>("analog_c", TimeKey("time"));
    }
    CommandContext ctx;
    ctx.data_manager = dm;

    // Missing entity_ids AND group_id fails structural validation
    {
        CommandSequenceDescriptor seq;
        seq.commands = {makeDesc(
                "MoveByEntityIds", R"({"source_key":"pts_a","destination_key":"pts_a"})")};
        auto const res = validateSequence(seq, ctx);
        CHECK_FALSE(res.valid);
    }

    // Incompatible MoveByEntityIds types fail validation
    {
        CommandSequenceDescriptor seq;
        seq.commands = {makeDesc(
                "MoveByEntityIds",
                R"({"source_key":"pts_a","destination_key":"lines_b","entity_ids":[1]})")};
        auto const res = validateSequence(seq, ctx);
        CHECK_FALSE(res.valid);
    }

    // DeleteByEntityIds on non-discrete AnalogTimeSeries fails validation
    {
        CommandSequenceDescriptor seq;
        seq.commands = {makeDesc(
                "DeleteByEntityIds", R"({"data_key":"analog_c","entity_ids":[1]})")};
        auto const res = validateSequence(seq, ctx);
        CHECK_FALSE(res.valid);
    }

    // Valid multi-step sequence passes validation and executes cleanly
    {
        CommandSequenceDescriptor seq;
        seq.commands = {
                makeDesc("RenameData", R"({"old_key":"pts_a","new_key":"pts_renamed"})"),
                makeDesc("DeleteData", R"({"data_key":"pts_renamed"})")};
        auto const val = validateSequence(seq, ctx);
        CHECK(val.valid);
        auto const exec = executeSequence(seq, ctx);
        CHECK(exec.result.success);
        CHECK_FALSE(dm->hasData("pts_a"));
        CHECK_FALSE(dm->hasData("pts_renamed"));
        requireWorkspaceInvariants(*dm);
    }
}

TEST_CASE("CloneData, CopyByEntityIds, interval coalescing, and undo emit multi-hop OpNodes and export DAGs",
          "[commands][identity][provenance][exporters]") {
    using Neuralyzer::Entity::Lineage::FileOriginRecord;

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    REQUIRE(dm->setTime(
            TimeKey("fast_clk"),
            std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50})));
    REQUIRE(dm->setTime(
            TimeKey("slow_clk"),
            std::make_shared<TimeFrame>(std::vector<int>{0, 20, 40})));

    auto * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);

    std::vector<EntityId> root_pt_ids;
    EntityId root_pts_cid{0};
    {
        CommandGuard const guard;
        auto pts = std::make_shared<PointData>();
        (void) pts->addAtTime(TimeFrameIndex{0}, Point2D<float>{1.0f, 1.0f}, NotifyObservers::No);
        (void) pts->addAtTime(TimeFrameIndex{2}, Point2D<float>{2.0f, 2.0f}, NotifyObservers::No);
        (void) pts->addAtTime(TimeFrameIndex{4}, Point2D<float>{3.0f, 3.0f}, NotifyObservers::No);
        auto const w = dm->writeData(
                "root_pts",
                pts,
                TimeKey("fast_clk"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::LoadedFromFile});
        REQUIRE(w.ok());
        root_pts_cid = w.container_id;
        reg->setFileOrigin(
                root_pts_cid,
                FileOriginRecord{
                        .filepath = "/data/root_pts.csv",
                        .format = "csv",
                        .data_type = "PointData",
                        .load_params_json = "{}"});
        for (auto const e: pts->elementsView()) {
            root_pt_ids.push_back(e.id());
        }
        REQUIRE(root_pt_ids.size() == 3U);

        dm->setData<PointData>("staging_pts", TimeKey("slow_clk"));
        dm->setData<PointData>("final_pts", TimeKey("slow_clk"));
    }

    // 1. CloneData: collision rejected when overwrite=false; fresh clone mints new IDs and 1:1 OpNode
    {
        CloneData bad_collide(CloneDataParams{
                .source_key = "root_pts",
                .destination_key = "staging_pts",
                .overwrite = false});
        CHECK_FALSE(bad_collide.execute(ctx).success);
    }

    CloneData clone_cmd(CloneDataParams{
            .source_key = "root_pts",
            .destination_key = "cloned_pts",
            .overwrite = false});
    REQUIRE(clone_cmd.execute(ctx).success);
    EntityId const cloned_cid = dm->resolveDataKey("cloned_pts");
    REQUIRE(cloned_cid.isValid());
    CHECK(cloned_cid != root_pts_cid);
    CHECK(reg->containerOrigin(cloned_cid) == ContainerOrigin::Derived);

    auto const cloned_pts = dm->getData<PointData>(cloned_cid);
    REQUIRE(cloned_pts != nullptr);
    std::vector<EntityId> cloned_ids;
    for (auto const e: cloned_pts->elementsView()) {
        cloned_ids.push_back(e.id());
    }
    REQUIRE(cloned_ids.size() == 3U);
    for (std::size_t i = 0U; i < 3U; ++i) {
        CHECK(cloned_ids[i] != root_pt_ids[i]);
        CHECK(dm->resolveEntityToRootIds(cloned_ids[i]) == std::vector<EntityId>{root_pt_ids[i]});
    }

    // 2. CopyByEntityIds (cross-clock fast_clk -> slow_clk) + MoveByEntityIds -> final_pts -> undo()
    CopyByEntityIds copy_cmd(CopyByEntityIdsParams{
            .source_key = "cloned_pts",
            .destination_key = "staging_pts",
            .entity_ids = std::vector<std::uint64_t>{cloned_ids[1].id, cloned_ids[2].id},
            .convert_clock = true});
    REQUIRE(copy_cmd.execute(ctx).success);

    auto const staging_pts = dm->getData<PointData>("staging_pts");
    REQUIRE(staging_pts != nullptr);
    std::vector<EntityId> staging_ids;
    for (auto const e: staging_pts->elementsView()) {
        staging_ids.push_back(e.id());
    }
    REQUIRE(staging_ids.size() == 2U);
    // Multi-hop resolution: staging_pts -> CopyByEntityIds -> cloned_pts -> CloneData -> root_pts!
    CHECK(dm->resolveEntityToRootIds(staging_ids[0]) == std::vector<EntityId>{root_pt_ids[1]});
    CHECK(dm->resolveEntityToRootIds(staging_ids[1]) == std::vector<EntityId>{root_pt_ids[2]});

    MoveByEntityIds move_cmd(MoveByEntityIdsParams{
            .source_key = "staging_pts",
            .destination_key = "final_pts",
            .entity_ids = std::vector<std::uint64_t>{staging_ids[1].id},
            .convert_clock = false});
    REQUIRE(move_cmd.execute(ctx).success);
    CHECK(dm->getData<PointData>("final_pts")->getTotalEntryCount() == 1U);
    // 3-hop resolution: final_pts -> MoveByEntityIds -> staging_pts -> CopyByEntityIds -> cloned_pts -> CloneData -> root_pts
    CHECK(dm->resolveEntityToRootIds(staging_ids[1]) == std::vector<EntityId>{root_pt_ids[2]});
    // Remaining element in staging_pts still resolves via BitmaskSurvivor1To1 to root_pt_ids[1]
    CHECK(dm->resolveEntityToRootIds(staging_ids[0]) == std::vector<EntityId>{root_pt_ids[1]});

    // Undo MoveByEntityIds emits Undo(MoveByEntityIds) OpNode and preserves multi-hop root resolution
    REQUIRE(move_cmd.undo(ctx).success);
    CHECK(dm->getData<PointData>("staging_pts")->getTotalEntryCount() == 2U);
    CHECK(dm->resolveEntityToRootIds(staging_ids[1]) == std::vector<EntityId>{root_pt_ids[2]});

    // Undo CopyByEntityIds removes copied elements cleanly
    REQUIRE(copy_cmd.undo(ctx).success);
    CHECK(dm->getData<PointData>("staging_pts")->getTotalEntryCount() == 0U);

    // DeleteByEntityIds on cloned_pts emits RemovalReceipt BitmaskSurvivor1To1 OpNode and preserves survivor root lineage
    DeleteByEntityIds del_cloned_mid(DeleteByEntityIdsParams{
            .data_key = "cloned_pts",
            .entity_ids = std::vector<std::uint64_t>{cloned_ids[1].id}});
    REQUIRE(del_cloned_mid.execute(ctx).success);
    REQUIRE(cloned_pts->getTotalEntryCount() == 2U);
    CHECK(dm->resolveEntityToRootIds(cloned_ids[0]) == std::vector<EntityId>{root_pt_ids[0]});
    CHECK(dm->resolveEntityToRootIds(cloned_ids[2]) == std::vector<EntityId>{root_pt_ids[2]});
    REQUIRE(del_cloned_mid.undo(ctx).success);
    REQUIRE(cloned_pts->getTotalEntryCount() == 3U);
    CHECK(dm->resolveEntityToRootIds(cloned_ids[0]) == std::vector<EntityId>{root_pt_ids[0]});
    CHECK(dm->resolveEntityToRootIds(cloned_ids[2]) == std::vector<EntityId>{root_pt_ids[2]});

    // Cross-clock DigitalEventSeries MoveByEntityIds into non-empty destination verifies dst_retained + dst_from_src + undo
    std::vector<EntityId> root_ev_a_ids;
    std::vector<EntityId> root_ev_b_ids;
    {
        CommandGuard const guard;
        auto ev_a = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{4}});
        auto ev_b = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{1}});
        dm->setData("root_ev_a", ev_a, TimeKey("fast_clk"));
        dm->setData("root_ev_b", ev_b, TimeKey("slow_clk"));
        for (std::size_t i = 0U; i < ev_a->size(); ++i) {
            root_ev_a_ids.push_back(ev_a->getStoredEntityId(i));
        }
        root_ev_b_ids.push_back(ev_b->getStoredEntityId(0U));
    }
    CloneData clone_ev_a({.source_key = "root_ev_a", .destination_key = "work_ev_a"});
    CloneData clone_ev_b({.source_key = "root_ev_b", .destination_key = "work_ev_b"});
    REQUIRE(clone_ev_a.execute(ctx).success);
    REQUIRE(clone_ev_b.execute(ctx).success);

    auto const work_ev_a = dm->getData<DigitalEventSeries>("work_ev_a");
    auto const work_ev_b = dm->getData<DigitalEventSeries>("work_ev_b");
    EntityId const moved_ev0 = work_ev_a->getStoredEntityId(0U);
    EntityId const surv_ev1 = work_ev_a->getStoredEntityId(1U);
    EntityId const retained_evb = work_ev_b->getStoredEntityId(0U);

    MoveByEntityIds xclk_move_ev(MoveByEntityIdsParams{
            .source_key = "work_ev_a",
            .destination_key = "work_ev_b",
            .entity_ids = std::vector<std::uint64_t>{moved_ev0.id},
            .convert_clock = true});
    REQUIRE(xclk_move_ev.execute(ctx).success);
    CHECK(dm->resolveEntityToRootIds(moved_ev0) == std::vector<EntityId>{root_ev_a_ids[0]});
    CHECK(dm->resolveEntityToRootIds(surv_ev1) == std::vector<EntityId>{root_ev_a_ids[1]});
    CHECK(dm->resolveEntityToRootIds(retained_evb) == std::vector<EntityId>{root_ev_b_ids[0]});

    REQUIRE(xclk_move_ev.undo(ctx).success);
    CHECK(dm->resolveEntityToRootIds(moved_ev0) == std::vector<EntityId>{root_ev_a_ids[0]});
    CHECK(dm->resolveEntityToRootIds(surv_ev1) == std::vector<EntityId>{root_ev_a_ids[1]});
    CHECK(dm->resolveEntityToRootIds(retained_evb) == std::vector<EntityId>{root_ev_b_ids[0]});
    requireWorkspaceInvariants(*dm);

    // 3. Disjoint DigitalIntervalSeries coalescing & splitting OpNodes + CopyByEntityIds absorbed-interval undo
    std::vector<EntityId> iv_orig_ids;
    {
        CommandGuard const guard;
        auto iv_orig = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{3}},
                        TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{7}},
                        TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{12}}});
        dm->setData("iv_orig", iv_orig, TimeKey("fast_clk"));
        for (std::size_t i = 0U; i < iv_orig->size(); ++i) {
            iv_orig_ids.push_back(iv_orig->getStoredEntityId(i));
        }
        REQUIRE(iv_orig_ids.size() == 3U);
    }

    CloneData clone_iv(CloneDataParams{
            .source_key = "iv_orig",
            .destination_key = "iv_work",
            .overwrite = false});
    REQUIRE(clone_iv.execute(ctx).success);

    // AddInterval([3, 5]) coalesces [1, 3] + [5, 7] -> [1, 7] while leaving [10, 12] intact!
    AddInterval bridge_cmd(AddIntervalParams{
            .interval_key = "iv_work",
            .start_frame = 3,
            .end_frame = 5,
            .create_if_missing = false});
    REQUIRE(bridge_cmd.execute(ctx).success);

    auto const iv_work = dm->getData<DigitalIntervalSeries>("iv_work");
    REQUIRE(iv_work != nullptr);
    REQUIRE(iv_work->size() == 2U);
    EntityId const merged_iv_id = iv_work->getStoredEntityId(0U);
    EntityId const untouched_iv_id = iv_work->getStoredEntityId(1U);
    CHECK(dm->resolveEntityToRootIds(merged_iv_id) ==
          std::vector<EntityId>{iv_orig_ids[0], iv_orig_ids[1]});
    CHECK(dm->resolveEntityToRootIds(untouched_iv_id) == std::vector<EntityId>{iv_orig_ids[2]});

    // SetEventAtTime(t=4, false) splits [1, 7] -> [1, 3] and [5, 7]; both children trace back to {iv_orig_ids[0], iv_orig_ids[1]}
    SetEventAtTime split_cmd(SetEventAtTimeParams{
            .data_key = "iv_work",
            .time = 4,
            .event = false});
    REQUIRE(split_cmd.execute(ctx).success);
    REQUIRE(iv_work->size() == 3U);
    CHECK(dm->resolveEntityToRootIds(iv_work->getStoredEntityId(0U)) ==
          std::vector<EntityId>{iv_orig_ids[0], iv_orig_ids[1]});
    CHECK(dm->resolveEntityToRootIds(iv_work->getStoredEntityId(1U)) ==
          std::vector<EntityId>{iv_orig_ids[0], iv_orig_ids[1]});

    // CopyByEntityIds onto a Disjoint interval destination that absorbs an existing interval restores it on undo
    {
        CommandGuard const guard;
        auto dst_iv = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{6}}});
        dm->setData("iv_dst", dst_iv, TimeKey("fast_clk"));
    }
    CopyByEntityIds copy_iv(CopyByEntityIdsParams{
            .source_key = "iv_orig",
            .destination_key = "iv_dst",
            .entity_ids = std::vector<std::uint64_t>{iv_orig_ids[0].id, iv_orig_ids[1].id},
            .convert_clock = false});
    REQUIRE(copy_iv.execute(ctx).success);
    auto const iv_dst = dm->getData<DigitalIntervalSeries>("iv_dst");
    REQUIRE(iv_dst->size() == 1U);
    CHECK(iv_dst->getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{7}});
    REQUIRE(copy_iv.undo(ctx).success);
    REQUIRE(iv_dst->size() == 1U);
    CHECK(iv_dst->getStoredInterval(0U) == TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{6}});

    // 4. SetTimeFrame + Undo(SetTimeFrame) and UpsampleTimeFrame emit clock OpNodes
    SetTimeFrame rebind_cmd(SetTimeFrameParams{
            .data_key = "cloned_pts",
            .time_key = "slow_clk"});
    REQUIRE(rebind_cmd.execute(ctx).success);
    CHECK(dm->resolveEntityToRootIds(cloned_ids[0]) == std::vector<EntityId>{root_pt_ids[0]});
    REQUIRE(rebind_cmd.undo(ctx).success);
    CHECK(dm->resolveEntityToRootIds(cloned_ids[0]) == std::vector<EntityId>{root_pt_ids[0]});

    UpsampleTimeFrame upsample_cmd(UpsampleTimeFrameParams{
            .source_time_key = "slow_clk",
            .output_time_key = "upsampled_clk",
            .upsampling_factor = 2,
            .overwrite = false});
    REQUIRE(upsample_cmd.execute(ctx).success);
    EntityId const up_clk_id = dm->resolveTimeKey(TimeKey("upsampled_clk"));
    REQUIRE(up_clk_id.isValid());
    CHECK(reg->containerOrigin(up_clk_id) == ContainerOrigin::Derived);
    REQUIRE(reg->findProducerOp(VersionedEntityId{.id = up_clk_id, .version = 0U}).has_value());

    // 5. Verify Mermaid, Graphviz DOT, and JSON provenance exporters
    std::string const mermaid = reg->exportProvenanceMermaid();
    CHECK(mermaid.find("flowchart LR") != std::string::npos);
    CHECK(mermaid.find("CloneData") != std::string::npos);
    CHECK(mermaid.find("CopyByEntityIds") != std::string::npos);
    CHECK(mermaid.find("MoveByEntityIds") != std::string::npos);
    CHECK(mermaid.find("AddInterval") != std::string::npos);
    CHECK(mermaid.find("SetTimeFrame") != std::string::npos);
    CHECK(mermaid.find("UpsampleTimeFrame") != std::string::npos);

    std::string const dot = reg->exportProvenanceDot();
    CHECK(dot.find("digraph ProvenanceDag") != std::string::npos);
    CHECK(dot.find("CloneData") != std::string::npos);
    CHECK(dot.find("Undo(MoveByEntityIds)") != std::string::npos);

    std::string const json_export = reg->exportProvenanceJson();
    CHECK(json_export.find("\"/data/root_pts.csv\"") != std::string::npos);
    CHECK(json_export.find("\"CloneData\"") != std::string::npos);
    CHECK(json_export.find("\"CopyByEntityIds\"") != std::string::npos);
    CHECK(json_export.find("\"AddInterval\"") != std::string::npos);
    CHECK(json_export.find("\"UpsampleTimeFrame\"") != std::string::npos);

    REQUIRE(clone_iv.undo(ctx).success);
    REQUIRE(clone_cmd.undo(ctx).success);
    requireWorkspaceInvariants(*dm);
}

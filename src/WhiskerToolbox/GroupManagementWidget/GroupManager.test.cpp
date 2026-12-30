#include "GroupManager.hpp"
#include "GroupCommandObserver.hpp"

#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/Identity/DeleteData.hpp"
#include "Commands/register_core_commands.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

#include <algorithm>
#include <numeric>
#include <unordered_set>
#include <vector>

TEST_CASE("GroupManager - Group CRUD", "[groupmanager][groups][crud]") {
    auto dm = std::make_shared<DataManager>();
    auto & egm = dm->getEntityRegistry()->groupManager();
    GroupManager gm(dm);

    SECTION("Create groups and retrieve") {
        int g1 = gm.createGroup(QString("Alpha"));
        int g2 = gm.createGroup(QString("Beta"));

        REQUIRE(g1 != g2);

        // Verify presence through EntityGroupManager
        REQUIRE(egm.hasGroup(GroupId{static_cast<std::uint64_t>(g1)}));
        REQUIRE(egm.hasGroup(GroupId{static_cast<std::uint64_t>(g2)}));

        // Verify GroupManager view
        auto groups = gm.getGroups();
        REQUIRE(groups.contains(g1));
        REQUIRE(groups.contains(g2));
        REQUIRE(groups[g1].name == QString("Alpha"));
        REQUIRE(groups[g2].name == QString("Beta"));

        // Member counts start at 0
        REQUIRE(gm.getGroupMemberCount(g1) == 0);
        REQUIRE(gm.getGroupMemberCount(g2) == 0);
    }

    SECTION("Rename and color updates") {
        int g = gm.createGroup(QString("OldName"));
        REQUIRE(gm.setGroupName(g, QString("NewName")));

        // Verify via descriptor in EntityGroupManager
        auto desc = egm.getGroupDescriptor(GroupId{static_cast<std::uint64_t>(g)});
        REQUIRE(desc.has_value());
        REQUIRE(desc->name == std::string("NewName"));

        // Update color and verify round-trip
        QColor c(10, 20, 30);
        REQUIRE(gm.setGroupColor(g, c));
        auto group_opt = gm.getGroup(g);
        REQUIRE(group_opt.has_value());
        REQUIRE(group_opt->color == c);
    }

    SECTION("Remove groups") {
        int g = gm.createGroup(QString("ToRemove"));
        REQUIRE(gm.removeGroup(g));
        REQUIRE_FALSE(egm.hasGroup(GroupId{static_cast<std::uint64_t>(g)}));

        // Removing again should fail
        REQUIRE_FALSE(gm.removeGroup(g));
    }
}

TEST_CASE("GroupManager - Assign and Remove Entities", "[groupmanager][entities]") {
    auto dm = std::make_shared<DataManager>();
    auto & egm = dm->getEntityRegistry()->groupManager();
    GroupManager gm(dm);

    int g = gm.createGroup(QString("Members"));
    GroupId const gid{static_cast<std::uint64_t>(g)};

    SECTION("Assign unique entities") {
        std::unordered_set<EntityId> ids = {EntityId(1), EntityId(2), EntityId(3), EntityId(4), EntityId(5)};
        REQUIRE(gm.assignEntitiesToGroup(g, ids));

        REQUIRE(gm.getGroupMemberCount(g) == 5);
        REQUIRE(egm.getGroupSize(gid) == 5);

        // Assigning the same set again should add zero and return false
        REQUIRE_FALSE(gm.assignEntitiesToGroup(g, ids));
        REQUIRE(gm.getGroupMemberCount(g) == 5);
    }

    SECTION("Remove subset of entities") {
        std::unordered_set<EntityId> ids = {EntityId(10), EntityId(20), EntityId(30), EntityId(40), EntityId(50)};
        REQUIRE(gm.assignEntitiesToGroup(g, ids));
        REQUIRE(gm.getGroupMemberCount(g) == 5);

        std::unordered_set<EntityId> to_remove = {EntityId(20), EntityId(40)};
        REQUIRE(gm.removeEntitiesFromGroup(g, to_remove));
        REQUIRE(gm.getGroupMemberCount(g) == 3);
        REQUIRE(egm.getGroupSize(gid) == 3);

        // Removing non-members should return false (no changes)
        std::unordered_set<EntityId> not_in_group = {EntityId(99), EntityId(100)};
        REQUIRE_FALSE(gm.removeEntitiesFromGroup(g, not_in_group));
        REQUIRE(gm.getGroupMemberCount(g) == 3);
    }

    SECTION("Ungroup entities across multiple groups") {
        int g2 = gm.createGroup(QString("Other"));
        GroupId const gid2{static_cast<std::uint64_t>(g2)};

        // Entity 7 belongs to both groups; 8 only to g
        std::unordered_set<EntityId> ids_g = {EntityId(7), EntityId(8)};
        std::unordered_set<EntityId> ids_g2 = {EntityId(7)};
        REQUIRE(gm.assignEntitiesToGroup(g, ids_g));
        REQUIRE(gm.assignEntitiesToGroup(g2, ids_g2));

        REQUIRE(egm.isEntityInGroup(gid, EntityId(7)));
        REQUIRE(egm.isEntityInGroup(gid2, EntityId(7)));
        REQUIRE(egm.isEntityInGroup(gid, EntityId(8)));

        // Ungroup entity 7 from all groups; 8 remains in g
        gm.ungroupEntities({EntityId(7)});

        REQUIRE_FALSE(egm.isEntityInGroup(gid, EntityId(7)));
        REQUIRE_FALSE(egm.isEntityInGroup(gid2, EntityId(7)));
        REQUIRE(egm.isEntityInGroup(gid, EntityId(8)));
    }
}

TEST_CASE("GroupManager - Group Visibility", "[groupmanager][visibility]") {
    auto dm = std::make_shared<DataManager>();
    GroupManager gm(dm);

    int g = gm.createGroup(QString("VisibleGroup"));

    SECTION("Default visibility is true") {
        auto group = gm.getGroup(g);
        REQUIRE(group.has_value());
        REQUIRE(group->visible == true);
    }

    SECTION("Set group visibility") {
        REQUIRE(gm.setGroupVisibility(g, false));

        auto group = gm.getGroup(g);
        REQUIRE(group.has_value());
        REQUIRE(group->visible == false);

        REQUIRE(gm.setGroupVisibility(g, true));

        group = gm.getGroup(g);
        REQUIRE(group.has_value());
        REQUIRE(group->visible == true);
    }

    SECTION("Entity group visibility check") {
        std::unordered_set<EntityId> ids = {EntityId(1), EntityId(2), EntityId(3)};
        REQUIRE(gm.assignEntitiesToGroup(g, ids));

        // Group is visible by default
        REQUIRE(gm.isEntityGroupVisible(EntityId(1)) == true);
        REQUIRE(gm.isEntityGroupVisible(EntityId(2)) == true);
        REQUIRE(gm.isEntityGroupVisible(EntityId(3)) == true);

        // Hide the group
        REQUIRE(gm.setGroupVisibility(g, false));
        REQUIRE(gm.isEntityGroupVisible(EntityId(1)) == false);
        REQUIRE(gm.isEntityGroupVisible(EntityId(2)) == false);
        REQUIRE(gm.isEntityGroupVisible(EntityId(3)) == false);

        // Show the group again
        REQUIRE(gm.setGroupVisibility(g, true));
        REQUIRE(gm.isEntityGroupVisible(EntityId(1)) == true);
        REQUIRE(gm.isEntityGroupVisible(EntityId(2)) == true);
        REQUIRE(gm.isEntityGroupVisible(EntityId(3)) == true);
    }

    SECTION("Entities not in groups are always visible") {
        // Entity 999 is not in any group
        REQUIRE(gm.isEntityGroupVisible(EntityId(999)) == true);
    }

    SECTION("Set visibility on non-existent group fails") {
        REQUIRE_FALSE(gm.setGroupVisibility(999, false));
    }
}

TEST_CASE("GroupManager - Group Merge", "[groupmanager][merge]") {
    auto dm = std::make_shared<DataManager>();
    auto & egm = dm->getEntityRegistry()->groupManager();
    GroupManager gm(dm);

    int g1 = gm.createGroup(QString("Group1"));
    int g2 = gm.createGroup(QString("Group2"));
    int g3 = gm.createGroup(QString("Group3"));
    GroupId const gid1{static_cast<std::uint64_t>(g1)};
    GroupId const gid2{static_cast<std::uint64_t>(g2)};
    GroupId const gid3{static_cast<std::uint64_t>(g3)};

    SECTION("Merge two groups") {
        // Add entities to both groups
        std::unordered_set<EntityId> ids1 = {EntityId(1), EntityId(2), EntityId(3)};
        std::unordered_set<EntityId> ids2 = {EntityId(4), EntityId(5), EntityId(6)};
        REQUIRE(gm.assignEntitiesToGroup(g1, ids1));
        REQUIRE(gm.assignEntitiesToGroup(g2, ids2));

        REQUIRE(gm.getGroupMemberCount(g1) == 3);
        REQUIRE(gm.getGroupMemberCount(g2) == 3);

        // Merge g2 into g1
        std::vector<int> source_groups = {g2};
        REQUIRE(gm.mergeGroups(g1, source_groups));

        // Check that g1 now has all entities
        REQUIRE(gm.getGroupMemberCount(g1) == 6);
        REQUIRE(egm.getGroupSize(gid1) == 6);

        // Check that g2 no longer exists
        REQUIRE_FALSE(egm.hasGroup(gid2));
        REQUIRE(gm.getGroupMemberCount(g2) == 0);

        // Verify entities are in the merged group
        REQUIRE(egm.isEntityInGroup(gid1, EntityId(1)));
        REQUIRE(egm.isEntityInGroup(gid1, EntityId(2)));
        REQUIRE(egm.isEntityInGroup(gid1, EntityId(3)));
        REQUIRE(egm.isEntityInGroup(gid1, EntityId(4)));
        REQUIRE(egm.isEntityInGroup(gid1, EntityId(5)));
        REQUIRE(egm.isEntityInGroup(gid1, EntityId(6)));
    }

    SECTION("Merge multiple groups") {
        // Add entities to all three groups
        std::unordered_set<EntityId> ids1 = {EntityId(1), EntityId(2)};
        std::unordered_set<EntityId> ids2 = {EntityId(3), EntityId(4)};
        std::unordered_set<EntityId> ids3 = {EntityId(5), EntityId(6)};
        REQUIRE(gm.assignEntitiesToGroup(g1, ids1));
        REQUIRE(gm.assignEntitiesToGroup(g2, ids2));
        REQUIRE(gm.assignEntitiesToGroup(g3, ids3));

        // Merge g2 and g3 into g1
        std::vector<int> source_groups = {g2, g3};
        REQUIRE(gm.mergeGroups(g1, source_groups));

        // Check that g1 now has all entities
        REQUIRE(gm.getGroupMemberCount(g1) == 6);
        REQUIRE(egm.getGroupSize(gid1) == 6);

        // Check that source groups no longer exist
        REQUIRE_FALSE(egm.hasGroup(gid2));
        REQUIRE_FALSE(egm.hasGroup(gid3));
    }

    SECTION("Merge into non-existent group fails") {
        std::vector<int> source_groups = {g2};
        REQUIRE_FALSE(gm.mergeGroups(99, source_groups));
    }

    SECTION("Merge non-existent group fails") {
        std::vector<int> source_groups = {999};
        REQUIRE_FALSE(gm.mergeGroups(g1, source_groups));
    }

    SECTION("Merge group into itself fails") {
        std::vector<int> source_groups = {g1};
        REQUIRE_FALSE(gm.mergeGroups(g1, source_groups));
    }
}

TEST_CASE("GroupManager - Signals emit once per logical change", "[groupmanager][signals]") {
    auto dm = std::make_shared<DataManager>();
    GroupManager gm(dm);

    int g = gm.createGroup(QString("G1"));
    REQUIRE(g >= 0);

    SECTION("setGroupName unchanged does not emit groupModified; change emits once") {
        QSignalSpy modSpy(&gm, &GroupManager::groupModified);
        REQUIRE(gm.setGroupName(g, QString("G1")));// unchanged
        REQUIRE(modSpy.count() == 0);
        REQUIRE(gm.setGroupName(g, QString("G2")));// changed
        REQUIRE(modSpy.count() == 1);
    }

    SECTION("assignEntitiesToGroup emits once on first add, none on re-add") {
        QSignalSpy modSpy(&gm, &GroupManager::groupModified);
        std::unordered_set<EntityId> ids = {EntityId(101), EntityId(102)};
        REQUIRE(gm.assignEntitiesToGroup(g, ids) == true);
        REQUIRE(modSpy.count() == 1);
        // Re-assign same entities -> no change
        REQUIRE(gm.assignEntitiesToGroup(g, ids) == false);
        REQUIRE(modSpy.count() == 1);
    }

    SECTION("removeEntitiesFromGroup emits once when removing present members only") {
        std::unordered_set<EntityId> ids = {EntityId(201), EntityId(202), EntityId(203)};
        REQUIRE(gm.assignEntitiesToGroup(g, ids));
        QSignalSpy modSpy(&gm, &GroupManager::groupModified);
        REQUIRE(gm.removeEntitiesFromGroup(g, std::unordered_set<EntityId>{EntityId(202)}) == true);
        REQUIRE(modSpy.count() == 1);
        // Removing non-members -> no emission
        REQUIRE(gm.removeEntitiesFromGroup(g, std::unordered_set<EntityId>{EntityId(999), EntityId(1000)}) == false);
        REQUIRE(modSpy.count() == 1);
    }
}

TEST_CASE("GroupManager - Reactive live count refresh via GroupCommandObserver and catalogObservers",
          "[groupmanager][commands][observer]") {
    commands::register_core_commands();

    auto dm = std::make_shared<DataManager>();
    std::vector<int> times(20);
    std::ranges::iota(times, 0);
    dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), true);

    auto points_builder = PointData::builder();
    points_builder.append(TimeFrameIndex(1), Point2D<float>{10.0f, 20.0f});
    points_builder.append(TimeFrameIndex(2), Point2D<float>{30.0f, 40.0f});
    auto points = std::move(points_builder).build();
    dm->setData<PointData>("pts", points, TimeKey("time"));

    auto const ids_t1 = points->getEntityIdsAtTime(ClockTicks{1});
    auto const ids_t2 = points->getEntityIdsAtTime(ClockTicks{2});
    REQUIRE(ids_t1.size() == 1);
    REQUIRE(ids_t2.size() == 1);

    EntityId const e1 = ids_t1[0];
    EntityId const e2 = ids_t2[0];

    auto * egm = dm->getEntityGroupManager();
    REQUIRE(egm != nullptr);

    GroupManager gm(dm);
    commands::CommandDispatcher dispatcher(dm);
    commands::CommandRecorder recorder;
    GroupCommandObserver group_observer(&gm);
    dispatcher.addObserver(&recorder);
    dispatcher.addObserver(&group_observer);
    gm.setCommandDispatcher(&dispatcher);

    int const g = gm.createGroup(QString("Tracked"));
    REQUIRE(gm.assignEntitiesToGroup(g, {e1, e2}));
    REQUIRE(gm.getGroupMemberCount(g) == 2);

    QSignalSpy modSpy(&gm, &GroupManager::groupModified);

    // Delete one entity via CommandDispatcher without manual ungroupEntities()
    commands::DeleteByEntityIdsParams del_params;
    del_params.data_key = "pts";
    del_params.entity_ids = std::vector<std::uint64_t>{e1.id};
    auto const del_res = dispatcher.dispatchSingle("DeleteByEntityIds", rfl::json::write(del_params));
    REQUIRE(del_res.success);

    REQUIRE(gm.getGroupMemberCount(g) == 1);
    REQUIRE(modSpy.count() == 1);
    REQUIRE(modSpy.at(0).at(0).toInt() == g);

    // Delete entire container via DeleteData -> remaining member becomes tombstoned
    commands::DeleteDataParams del_data_params;
    del_data_params.data_key = "pts";
    auto const del_data_res = dispatcher.dispatchSingle("DeleteData", rfl::json::write(del_data_params));
    REQUIRE(del_data_res.success);

    REQUIRE(gm.getGroupMemberCount(g) == 0);
    REQUIRE(modSpy.count() == 2);
    REQUIRE(modSpy.at(1).at(0).toInt() == g);
    REQUIRE(recorder.size() == 2);
    REQUIRE(recorder.trace()[0].command_name == "DeleteByEntityIds");
    REQUIRE(recorder.trace()[1].command_name == "DeleteData");

    dispatcher.removeObserver(&group_observer);
    dispatcher.removeObserver(&recorder);
    gm.setCommandDispatcher(nullptr);
}

TEST_CASE("GroupManager - deleteGroupAndEntities routes all five discrete types through DeleteByEntityIds",
          "[groupmanager][commands][delete]") {
    commands::register_core_commands();

    auto dm = std::make_shared<DataManager>();
    std::vector<int> times(50);
    std::ranges::iota(times, 0);
    dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), true);

    auto points_builder = PointData::builder();
    points_builder.append(TimeFrameIndex(1), Point2D<float>{1.0f, 2.0f});
    auto points = std::move(points_builder).build();
    dm->setData<PointData>("pts", points, TimeKey("time"));

    auto lines_builder = LineData::builder();
    lines_builder.append(TimeFrameIndex(2), Line2D({Point2D<float>{0.0f, 0.0f}, Point2D<float>{5.0f, 5.0f}}));
    auto lines = std::move(lines_builder).build();
    dm->setData<LineData>("lines", lines, TimeKey("time"));

    auto masks_builder = MaskData::builder();
    masks_builder.append(TimeFrameIndex(3), Mask2D({Point2D<uint32_t>{1, 1}, Point2D<uint32_t>{2, 2}}));
    auto masks = std::move(masks_builder).build();
    dm->setData<MaskData>("masks", masks, TimeKey("time"));

    auto events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex(4)});
    dm->setData<DigitalEventSeries>("events", events, TimeKey("time"));

    auto intervals = std::make_shared<DigitalIntervalSeries>(
            std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(5), TimeFrameIndex(10)}});
    dm->setData<DigitalIntervalSeries>("intervals", intervals, TimeKey("time"));

    EntityId const pt_id = points->getEntityIdsAtTime(ClockTicks{1})[0];
    EntityId const ln_id = lines->getEntityIdsAtTime(ClockTicks{2})[0];
    EntityId const mk_id = masks->getEntityIdsAtTime(ClockTicks{3})[0];
    EntityId const ev_id = (*events->view().begin()).entity_id;
    EntityId const iv_id = (*intervals->view().begin()).entity_id;

    auto * egm = dm->getEntityGroupManager();
    GroupManager gm(dm);
    commands::CommandDispatcher dispatcher(dm);
    commands::CommandRecorder recorder;
    dispatcher.addObserver(&recorder);
    gm.setCommandDispatcher(&dispatcher);

    int const g = gm.createGroup(QString("AllFive"));
    REQUIRE(gm.assignEntitiesToGroup(g, {pt_id, ln_id, mk_id, ev_id, iv_id}));
    REQUIRE(gm.getGroupMemberCount(g) == 5);

    REQUIRE(gm.deleteGroupAndEntities(g));

    // Group removed and all 5 containers cleared
    REQUIRE_FALSE(egm->hasGroup(GroupId{static_cast<std::uint64_t>(g)}));
    REQUIRE(points->getTimesWithData().empty());
    REQUIRE(lines->getTimesWithData().empty());
    REQUIRE(masks->getTimesWithData().empty());
    REQUIRE(events->size() == 0);
    REQUIRE(intervals->size() == 0);

    // CommandRecorder captured one DeleteByEntityIds per discrete container
    REQUIRE(recorder.size() == 5);
    for (auto const & entry: recorder.trace()) {
        REQUIRE(entry.command_name == "DeleteByEntityIds");
    }

    dispatcher.removeObserver(&recorder);
    gm.setCommandDispatcher(nullptr);
}

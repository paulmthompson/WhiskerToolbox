/**
 * @file IdentityContractVerifier.test.cpp
 * @brief Unit tests feeding valid and synthetically corrupted transitions into Buckets 0-6
 */

#include "oracle_v2/IdentityContractVerifier.hpp"

#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::EntityInvariantOptions;
using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
using Neuralyzer::Entity::OracleV2::ContainerIdentitySnapshot;
using Neuralyzer::Entity::OracleV2::ContractTargetScope;
using Neuralyzer::Entity::OracleV2::ContractVerificationReport;
using Neuralyzer::Entity::OracleV2::ElementIdentityRecord;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::RegistrySlotSnapshot;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;
using Neuralyzer::Entity::OracleV2::verifyContractTransition;
using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

struct MultiContainerFixture {
    commands::CommandGuard command_guard;
    DataManager dm;

    EntityId p0{0};
    EntityId p1{0};
    EntityId ea_10{0};
    EntityId ea_20{0};
    EntityId eb_50{0};
    EntityId iv_0{0};
    EntityId iv_1{0};
    GroupId gid{0};

    MultiContainerFixture() {
        std::vector<int> cam_ticks(200);
        std::ranges::iota(cam_ticks, 0);
        std::vector<int> aux_ticks(200);
        std::ranges::iota(aux_ticks, 0);
        dm.setTime(TimeKey("cam"), std::make_shared<TimeFrame>(cam_ticks));
        dm.setTime(TimeKey("aux"), std::make_shared<TimeFrame>(aux_ticks));

        dm.setData<PointData>("pts", TimeKey("cam"));
        dm.setData<DigitalEventSeries>("events_a", TimeKey("cam"));
        dm.setData<DigitalEventSeries>("events_b", TimeKey("cam"));
        dm.setData<DigitalIntervalSeries>("intervals", TimeKey("cam"));
        dm.setData<LineData>("bystander_lines", TimeKey("aux"));

        auto pts = dm.getData<PointData>("pts");
        auto events_a = dm.getData<DigitalEventSeries>("events_a");
        auto events_b = dm.getData<DigitalEventSeries>("events_b");
        auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
        auto lines = dm.getData<LineData>("bystander_lines");

        p0 = pts->addAtTime(ClockTicks{5}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        p1 = pts->addAtTime(ClockTicks{6}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);

        events_a->addEvent(TimeFrameIndex{10});
        events_a->addEvent(TimeFrameIndex{20});
        ea_10 = events_a->getStoredEntityId(0);
        ea_20 = events_a->getStoredEntityId(1);

        events_b->addEvent(TimeFrameIndex{50});
        eb_50 = events_b->getStoredEntityId(0);

        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
        iv_0 = intervals->getStoredEntityId(0);
        iv_1 = intervals->getStoredEntityId(1);

        lines->addAtTime(
                ClockTicks{3},
                Line2D{std::vector<float>{0.0f, 1.0f}, std::vector<float>{1.0f, 2.0f}},
                NotifyObservers::No);

        (void) Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("cam"), TimeFrameIndex{15});

        gid = dm.getEntityGroupManager()->createGroup("tracked_entities");
        dm.getEntityGroupManager()->addEntitiesToGroup(
                gid, std::vector<EntityId>{p0, ea_10, ea_20, iv_0});
    }
};

bool reportContains(ContractVerificationReport const & report, std::string_view needle) {
    return std::ranges::any_of(report.violations, [&](std::string const & v) {
        return v.find(needle) != std::string::npos;
    });
}

void registerSyntheticSlot(
        IdentitySnapshot & snap,
        EntityId id,
        EntityKind kind,
        std::string_view owner_key,
        std::int64_t time_value,
        std::int32_t local_index = 0,
        bool alive = true) {
    if (id.id >= snap.registry_slots_by_id.size()) {
        snap.registry_slots_by_id.resize(static_cast<std::size_t>(id.id) + 1U);
    }
    std::int32_t const key_idx = snap.internRegistryKey(owner_key);
    snap.registry_slots_by_id[id.id] = RegistrySlotSnapshot{
            .registered = true,
            .alive = alive,
            .kind = kind,
            .owner_key_index = key_idx,
            .time_value = time_value,
            .local_index = local_index};
}

}// namespace

TEST_CASE("ShadowOracle - Bucket 0 (IdentityInvariant) accepts queries/renames and rejects mutations",
          "[entity][oracle_v2][contract][bucket0]") {
    MultiContainerFixture fix;
    IdentitySnapshot const before = captureIdentitySnapshot(fix.dm);

    SECTION("Valid read query and detached CoW view creation") {
        auto events_a = fix.dm.getData<DigitalEventSeries>("events_a");
        auto detached_view = DigitalEventSeries::createView(events_a, TimeFrameIndex{0}, TimeFrameIndex{25});
        REQUIRE(detached_view->size() == 2);

        IdentitySnapshot const after = captureIdentitySnapshot(fix.dm);
        TombstoneLedger ledger;
        EntityInvariantOptions const inv_opts{};

        auto const report = verifyLiveContractTransition(
                fix.dm,
                IdentityContract::IdentityInvariant,
                ContractTargetScope::readOnly("DigitalEventSeries::createView"),
                before,
                after,
                ledger,
                inv_opts);
        INFO(report.formatReport());
        CHECK(report.ok());
    }

    SECTION("Valid RenameData and RenameTimeFrame alias transitions") {
        IdentitySnapshot renamed = before;
        ContainerIdentitySnapshot pts_copy = renamed.containers_by_key.at("pts");
        pts_copy.current_key = "pts_renamed";
        renamed.containers_by_key.erase("pts");
        renamed.containers_by_key.emplace("pts_renamed", pts_copy);
        renamed.setRegistrySlotOwnerKey(pts_copy.container_id, "pts_renamed");
        renamed.setRegistrySlotOwnerKey(fix.p0, "pts_renamed");
        renamed.setRegistrySlotOwnerKey(fix.p1, "pts_renamed");

        TombstoneLedger ledger;
        auto const rep_data = verifyContractTransition(
                IdentityContract::IdentityInvariant,
                ContractTargetScope::forContainerRename("pts", "pts_renamed"),
                before,
                renamed,
                ledger);
        INFO(rep_data.formatReport());
        CHECK(rep_data.ok());

        // Corrupt RenameData by forgetting to rebind p0's registry owner alias
        IdentitySnapshot bad_rename = renamed;
        bad_rename.setRegistrySlotOwnerKey(fix.p0, "pts");
        TombstoneLedger ledger_bad;
        auto const rep_bad = verifyContractTransition(
                IdentityContract::IdentityInvariant,
                ContractTargetScope::forContainerRename("pts", "pts_renamed", "RenameData(leaked_owner)"),
                before,
                bad_rename,
                ledger_bad);
        CHECK_FALSE(rep_bad.ok());
        CHECK(reportContains(rep_bad, "EntityRegistry owner"));

        // Valid RenameTimeFrame("cam" -> "camera_0")
        IdentitySnapshot clock_renamed = before;
        auto clock_copy = clock_renamed.clocks_by_key.at("cam");
        clock_copy.time_key = "camera_0";
        clock_renamed.clocks_by_key.erase("cam");
        clock_renamed.clocks_by_key.emplace("camera_0", clock_copy);
        clock_renamed.setRegistrySlotOwnerKey(clock_copy.clock_entity_id, "camera_0");
        for (auto const & te: clock_copy.registered_time_entities) {
            clock_renamed.setRegistrySlotOwnerKey(te.id, "camera_0");
        }
        for (auto & [_, c]: clock_renamed.containers_by_key) {
            if (c.time_key == "cam") {
                c.time_key = "camera_0";
            }
        }
        TombstoneLedger ledger_clock;
        auto const rep_clock = verifyContractTransition(
                IdentityContract::IdentityInvariant,
                ContractTargetScope::forClockRename("cam", "camera_0"),
                before,
                clock_renamed,
                ledger_clock);
        INFO(rep_clock.formatReport());
        CHECK(rep_clock.ok());
    }

    SECTION("Corrupted transitions: mutated bystander, group edit, and silent registry tombstone") {
        IdentitySnapshot bad_bystander = before;
        bad_bystander.containers_by_key.at("bystander_lines").container_version += 1;
        TombstoneLedger l1;
        auto const r1 = verifyContractTransition(
                IdentityContract::IdentityInvariant, {}, before, bad_bystander, l1);
        CHECK_FALSE(r1.ok());
        CHECK(reportContains(r1, "bystander_lines"));

        IdentitySnapshot bad_group = before;
        bad_group.groups_by_id.at(fix.gid).sorted_member_ids.pop_back();
        TombstoneLedger l2;
        auto const r2 = verifyContractTransition(
                IdentityContract::IdentityInvariant, {}, before, bad_group, l2);
        CHECK_FALSE(r2.ok());
        CHECK(reportContains(r2, "EntityGroupManager"));

        IdentitySnapshot bad_reg = before;
        bad_reg.registry_slots_by_id.at(fix.p0.id).alive = false;
        bad_reg.rebuildDerivedIndexes();
        TombstoneLedger l3;
        auto const r3 = verifyContractTransition(
                IdentityContract::IdentityInvariant, {}, before, bad_reg, l3);
        CHECK_FALSE(r3.ok());
    }
}

TEST_CASE("ShadowOracle - Bucket 1 (InPlaceValueMutation) preserves EntityIds and catches silent replacements",
          "[entity][oracle_v2][contract][bucket1]") {
    MultiContainerFixture fix;
    auto pts = fix.dm.getData<PointData>("pts");

    IdentitySnapshot const before = captureIdentitySnapshot(fix.dm);
    {
        auto mod = pts->getMutableData(fix.p0, NotifyObservers::No);
        REQUIRE(mod.has_value());
        if (mod.has_value()) {
            **mod = Point2D<float>{42.0f, 99.0f};
        }
    }
    IdentitySnapshot const after = captureIdentitySnapshot(fix.dm);

    SECTION("Valid in-place geometry mutation passes live verifier") {
        TombstoneLedger ledger;
        EntityInvariantOptions const inv_opts{};

        ContractTargetScope scope = ContractTargetScope::forTarget("pts", "PointData::getMutableData");
        scope.check_registry_local_index = true;
        scope.require_version_increment = true;
        auto const report = verifyLiveContractTransition(
                fix.dm,
                IdentityContract::InPlaceValueMutation,
                scope,
                before,
                after,
                ledger,
                inv_opts);
        INFO(report.formatReport());
        CHECK(report.ok());
    }

    SECTION("Corrupted: swapped EntityId order, missing version increment, and bystander mutation") {
        IdentitySnapshot swapped = after;
        std::swap(
                swapped.containers_by_key.at("pts").elements[0].id,
                swapped.containers_by_key.at("pts").elements[1].id);
        swapped.rebuildDerivedIndexes();
        TombstoneLedger l1;
        auto const r1 = verifyContractTransition(
                IdentityContract::InPlaceValueMutation,
                ContractTargetScope::forTarget("pts"),
                before,
                swapped,
                l1);
        CHECK_FALSE(r1.ok());
        CHECK(reportContains(r1, "altered EntityId"));

        IdentitySnapshot stale_ver = after;
        stale_ver.containers_by_key.at("pts").container_version =
                before.containers_by_key.at("pts").container_version;
        TombstoneLedger l2;
        ContractTargetScope ver_scope = ContractTargetScope::forTarget("pts");
        ver_scope.require_version_increment = true;
        auto const r2 = verifyContractTransition(
                IdentityContract::InPlaceValueMutation,
                ver_scope,
                before,
                stale_ver,
                l2);
        CHECK_FALSE(r2.ok());
        CHECK(reportContains(r2, "container_version"));

        IdentitySnapshot bystander_mut = after;
        bystander_mut.containers_by_key.at("events_b").container_version += 1;
        TombstoneLedger l3;
        auto const r3 = verifyContractTransition(
                IdentityContract::InPlaceValueMutation,
                ContractTargetScope::forTarget("pts"),
                before,
                bystander_mut,
                l3);
        CHECK_FALSE(r3.ok());
        CHECK(reportContains(r3, "events_b"));
    }
}

TEST_CASE("ShadowOracle - Bucket 2 (PureMint) enforces fresh disjoint EntityIds and catches collisions/resurrections",
          "[entity][oracle_v2][contract][bucket2]") {
    MultiContainerFixture fix;
    auto pts = fix.dm.getData<PointData>("pts");
    auto events_a = fix.dm.getData<DigitalEventSeries>("events_a");
    auto events_b = fix.dm.getData<DigitalEventSeries>("events_b");

    SECTION("Valid addAtTime and copyByEntityIds pass live verifier") {
        TombstoneLedger ledger;
        EntityInvariantOptions const inv_opts{};

        IdentitySnapshot const s0 = captureIdentitySnapshot(fix.dm);
        (void) pts->addAtTime(ClockTicks{5}, Point2D<float>{7.0f, 8.0f}, NotifyObservers::No);
        IdentitySnapshot const s1 = captureIdentitySnapshot(fix.dm);

        ContractTargetScope add_scope = ContractTargetScope::forTarget("pts", "PointData::addAtTime");
        add_scope.check_registry_local_index = true;
        auto const r_add = verifyLiveContractTransition(
                fix.dm,
                IdentityContract::PureMint,
                add_scope,
                s0,
                s1,
                ledger,
                inv_opts);
        INFO(r_add.formatReport());
        CHECK(r_add.ok());

        // Copy from events_a -> events_b leaves events_a untouched and mints fresh IDs in events_b
        REQUIRE(events_a->copyByEntityIdsWithReceipt(*events_b, {fix.ea_10}, NotifyObservers::No).copied_count == 1);
        IdentitySnapshot const s2 = captureIdentitySnapshot(fix.dm);
        auto const r_copy = verifyLiveContractTransition(
                fix.dm,
                IdentityContract::PureMint,
                ContractTargetScope::forCopy("events_b", "events_a", "DigitalEventSeries::copyByEntityIdsWithReceipt"),
                s1,
                s2,
                ledger,
                inv_opts);
        INFO(r_copy.formatReport());
        CHECK(r_copy.ok());
    }

    SECTION("Corrupted: duplicate mint, tombstoned ID resurrection, borrowed source ID, and corrupted descriptor time") {
        TombstoneLedger ledger;
        IdentitySnapshot const s0 = captureIdentitySnapshot(fix.dm);

        // Delete ea_10 properly first so ea_10 enters TombstoneLedger as Tombstoned
        REQUIRE(events_a->deleteByEntityIdsWithReceipt({fix.ea_10}, NotifyObservers::No).removed_count == 1);
        IdentitySnapshot const s1 = captureIdentitySnapshot(fix.dm);
        auto const r_del = verifyContractTransition(
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("events_a"),
                s0,
                s1,
                ledger);
        REQUIRE(r_del.ok());
        REQUIRE(ledger.isTombstoned(fix.ea_10));

        // 1. Duplicate mint inside "pts" (Bug A class: two elements in "pts" share p0)
        IdentitySnapshot dup_mint = s1;
        dup_mint.containers_by_key.at("pts").elements.push_back(
                ElementIdentityRecord{.id = fix.p0, .time_value = 5, .end_time_value = 5, .local_index = 1});
        dup_mint.rebuildDerivedIndexes();
        TombstoneLedger l_dup = ledger;
        auto const r_dup = verifyContractTransition(
                IdentityContract::PureMint,
                ContractTargetScope::forTarget("pts"),
                s1,
                dup_mint,
                l_dup);
        CHECK_FALSE(r_dup.ok());
        CHECK(reportContains(r_dup, "duplicate"));

        // 2. Resurrected tombstoned EntityId (ea_10 reused on subsequent PureMint)
        IdentitySnapshot resurrected = s1;
        resurrected.containers_by_key.at("events_a").elements.insert(resurrected.containers_by_key.at("events_a").elements.begin(), ElementIdentityRecord{.id = fix.ea_10, .time_value = 10, .end_time_value = 10, .local_index = 0});
        resurrected.registry_slots_by_id.at(fix.ea_10.id).alive = true;
        resurrected.rebuildDerivedIndexes();
        TombstoneLedger l_res = ledger;
        auto const r_res = verifyContractTransition(
                IdentityContract::PureMint,
                ContractTargetScope::forTarget("events_a"),
                s1,
                resurrected,
                l_res);
        CHECK_FALSE(r_res.ok());
        CHECK(reportContains(r_res, "TOMBSTONED"));

        // 3. Cross-container borrowed ID during copy (events_b reuses live ea_20 from events_a)
        IdentitySnapshot borrowed = s1;
        borrowed.containers_by_key.at("events_b").elements.insert(borrowed.containers_by_key.at("events_b").elements.begin(), ElementIdentityRecord{.id = fix.ea_20, .time_value = 20, .end_time_value = 20, .local_index = 0});
        borrowed.rebuildDerivedIndexes();
        TombstoneLedger l_bor = ledger;
        auto const r_bor = verifyContractTransition(
                IdentityContract::PureMint,
                ContractTargetScope::forCopy("events_b", "events_a"),
                s1,
                borrowed,
                l_bor);
        CHECK_FALSE(r_bor.ok());
        CHECK(reportContains(r_bor, "simultaneously owned"));

        // 4. Fresh ID minted, but EntityRegistry slot carries mismatched EntityKind / leaked TimeEntity time_value
        EntityId const fresh_id{s1.max_allocated_entity_id.id + 1U};
        IdentitySnapshot bad_slot = s1;
        bad_slot.containers_by_key.at("events_a").elements.push_back(ElementIdentityRecord{.id = fresh_id, .time_value = 75, .end_time_value = 75, .local_index = 0});
        registerSyntheticSlot(
                bad_slot, fresh_id, EntityKind::MaskEntity, "events_a", /*leaked time_value=*/99);
        bad_slot.rebuildDerivedIndexes();
        TombstoneLedger l_slot = ledger;
        auto const r_slot = verifyContractTransition(
                IdentityContract::PureMint,
                ContractTargetScope::forTarget("events_a"),
                s1,
                bad_slot,
                l_slot);
        CHECK_FALSE(r_slot.ok());
        CHECK(reportContains(r_slot, "EntityKind"));
        CHECK(reportContains(r_slot, "time_value"));
    }
}

TEST_CASE("ShadowOracle - Bucket 3 (MonotonicTombstone) catches missing tombstones, spurious tombstones, and unauthorized deletes",
          "[entity][oracle_v2][contract][bucket3]") {
    MultiContainerFixture fix;
    auto events_a = fix.dm.getData<DigitalEventSeries>("events_a");

    IdentitySnapshot const before = captureIdentitySnapshot(fix.dm);
    REQUIRE(events_a->deleteByEntityIdsWithReceipt({fix.ea_10}, NotifyObservers::No).removed_count == 1);
    IdentitySnapshot const after = captureIdentitySnapshot(fix.dm);

    SECTION("Valid deleteByEntityIdsWithReceipt and whole-container DeleteData") {
        TombstoneLedger ledger;
        EntityInvariantOptions const inv_opts{};

        auto const r_live = verifyLiveContractTransition(
                fix.dm,
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("events_a", "DigitalEventSeries::deleteByEntityIdsWithReceipt"),
                before,
                after,
                ledger,
                inv_opts);
        INFO(r_live.formatReport());
        CHECK(r_live.ok());

        // Valid whole-container DeleteData("pts") with group cascade on deleted p0
        IdentitySnapshot whole_del = after;
        EntityId const pts_cid = whole_del.containers_by_key.at("pts").container_id;
        whole_del.containers_by_key.erase("pts");
        if (pts_cid.isValid()) {
            whole_del.registry_slots_by_id.at(pts_cid.id).alive = false;
        }
        whole_del.registry_slots_by_id.at(fix.p0.id).alive = false;
        whole_del.registry_slots_by_id.at(fix.p1.id).alive = false;
        auto & grp_members = whole_del.groups_by_id.at(fix.gid).sorted_member_ids;
        std::erase(grp_members, fix.p0);
        whole_del.rebuildDerivedIndexes();

        ContractTargetScope whole_scope = ContractTargetScope::forTarget("pts", "DeleteData(pts)");
        whole_scope.allow_primary_container_removal = true;
        auto const r_whole = verifyContractTransition(
                IdentityContract::MonotonicTombstone,
                whole_scope,
                after,
                whole_del,
                ledger);
        INFO(r_whole.formatReport());
        CHECK(r_whole.ok());
    }

    SECTION("Corrupted: missing markDeleted tombstone, bystander tombstone, unauthorized container drop, and surviving group drop") {
        // 1. Missing tombstone (Bug D class: element removed from container, left alive in registry)
        IdentitySnapshot missing_tombstone = after;
        missing_tombstone.registry_slots_by_id.at(fix.ea_10.id).alive = true;
        missing_tombstone.rebuildDerivedIndexes();
        TombstoneLedger l1;
        auto const r1 = verifyContractTransition(
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("events_a"),
                before,
                missing_tombstone,
                l1);
        CHECK_FALSE(r1.ok());
        CHECK(reportContains(r1, "markDeleted"));

        // 2. Spurious bystander tombstone
        IdentitySnapshot extra_tomb = after;
        extra_tomb.registry_slots_by_id.at(fix.eb_50.id).alive = false;
        extra_tomb.rebuildDerivedIndexes();
        TombstoneLedger l2;
        auto const r2 = verifyContractTransition(
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("events_a"),
                before,
                extra_tomb,
                l2);
        CHECK_FALSE(r2.ok());
        CHECK(reportContains(r2, "unrelated bystander"));

        // 3. Whole container vanished without allow_primary_container_removal
        IdentitySnapshot unauth_drop = before;
        EntityId const unauth_pts_cid = unauth_drop.containers_by_key.at("pts").container_id;
        unauth_drop.containers_by_key.erase("pts");
        if (unauth_pts_cid.isValid()) {
            unauth_drop.registry_slots_by_id.at(unauth_pts_cid.id).alive = false;
        }
        unauth_drop.registry_slots_by_id.at(fix.p0.id).alive = false;
        unauth_drop.registry_slots_by_id.at(fix.p1.id).alive = false;
        unauth_drop.rebuildDerivedIndexes();
        TombstoneLedger l3;
        auto const r3 = verifyContractTransition(
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("pts"),
                before,
                unauth_drop,
                l3);
        CHECK_FALSE(r3.ok());
        CHECK(reportContains(r3, "allow_primary_container_removal"));

        // 4. Group lost surviving entity ea_20 when only ea_10 was deleted
        IdentitySnapshot bad_grp = after;
        std::erase(bad_grp.groups_by_id.at(fix.gid).sorted_member_ids, fix.ea_20);
        TombstoneLedger l4;
        auto const r4 = verifyContractTransition(
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("events_a"),
                before,
                bad_grp,
                l4);
        CHECK_FALSE(r4.ok());
        CHECK(reportContains(r4, "lost surviving EntityId"));
    }
}

TEST_CASE("ShadowOracle - Bucket 4 (PartitionTransfer) enforces set conservation and catches leaked owners",
          "[entity][oracle_v2][contract][bucket4]") {
    MultiContainerFixture fix;
    auto events_a = fix.dm.getData<DigitalEventSeries>("events_a");
    auto events_b = fix.dm.getData<DigitalEventSeries>("events_b");

    IdentitySnapshot const before = captureIdentitySnapshot(fix.dm);
    REQUIRE(events_a->moveByEntityIdsWithReceipt(*events_b, {fix.ea_20}, NotifyObservers::No).moved_count == 1);
    IdentitySnapshot const after = captureIdentitySnapshot(fix.dm);

    SECTION("Valid moveByEntityIdsWithReceipt passes live verifier with group membership conserved") {
        TombstoneLedger ledger;
        EntityInvariantOptions const inv_opts{};

        auto const report = verifyLiveContractTransition(
                fix.dm,
                IdentityContract::PartitionTransfer,
                ContractTargetScope::forTransfer("events_a", "events_b", "DigitalEventSeries::moveByEntityIdsWithReceipt"),
                before,
                after,
                ledger,
                inv_opts);
        INFO(report.formatReport());
        CHECK(report.ok());
    }

    SECTION("Corrupted: leaked old owner, orphaned conservation drop, dual ownership, and mint-plus-delete") {
        // 1. Leaked old owner in EntityRegistry (missing rebindDataKey)
        IdentitySnapshot leaked_owner = after;
        leaked_owner.setRegistrySlotOwnerKey(fix.ea_20, "events_a");
        TombstoneLedger l1;
        auto const r1 = verifyContractTransition(
                IdentityContract::PartitionTransfer,
                ContractTargetScope::forTransfer("events_a", "events_b"),
                before,
                leaked_owner,
                l1);
        CHECK_FALSE(r1.ok());
        CHECK(reportContains(r1, "EntityRegistry owner"));

        // 2. Orphaned drop (removed from events_a, never inserted into events_b)
        IdentitySnapshot orphaned = after;
        std::erase_if(
                orphaned.containers_by_key.at("events_b").elements,
                [&](ElementIdentityRecord const & e) { return e.id == fix.ea_20; });
        orphaned.rebuildDerivedIndexes();
        TombstoneLedger l2;
        auto const r2 = verifyContractTransition(
                IdentityContract::PartitionTransfer,
                ContractTargetScope::forTransfer("events_a", "events_b"),
                before,
                orphaned,
                l2);
        CHECK_FALSE(r2.ok());
        CHECK(reportContains(r2, "conservation"));

        // 3. Dual ownership (copied to events_b without removing from events_a)
        IdentitySnapshot dual = after;
        dual.containers_by_key.at("events_a").elements.push_back(ElementIdentityRecord{.id = fix.ea_20, .time_value = 20, .end_time_value = 20, .local_index = 0});
        dual.rebuildDerivedIndexes();
        TombstoneLedger l3;
        auto const r3 = verifyContractTransition(
                IdentityContract::PartitionTransfer,
                ContractTargetScope::forTransfer("events_a", "events_b"),
                before,
                dual,
                l3);
        CHECK_FALSE(r3.ok());
        CHECK((reportContains(r3, "both containers") || reportContains(r3, "simultaneously owned")));

        // 4. Mint-and-tombstone instead of identity-preserving transfer
        EntityId const fake_mint{after.max_allocated_entity_id.id + 1U};
        IdentitySnapshot mint_del = after;
        for (ElementIdentityRecord & e: mint_del.containers_by_key.at("events_b").elements) {
            if (e.id == fix.ea_20) {
                e.id = fake_mint;
            }
        }
        mint_del.registry_slots_by_id.at(fix.ea_20.id).alive = false;
        registerSyntheticSlot(mint_del, fake_mint, EntityKind::EventEntity, "events_b", 0);
        mint_del.rebuildDerivedIndexes();
        TombstoneLedger l4;
        auto const r4 = verifyContractTransition(
                IdentityContract::PartitionTransfer,
                ContractTargetScope::forTransfer("events_a", "events_b"),
                before,
                mint_del,
                l4);
        CHECK_FALSE(r4.ok());
        CHECK(reportContains(r4, "conservation"));
    }
}

TEST_CASE("ShadowOracle - Bucket 5 (CoalesceOrBranch) & Bucket 6 (DerivedTransformMapping) verifiers",
          "[entity][oracle_v2][contract][bucket5][bucket6]") {
    MultiContainerFixture fix;
    IdentitySnapshot const before = captureIdentitySnapshot(fix.dm);

    SECTION("Bucket 5: valid interval coalesce and synthetic corruptions") {
        // Coalesce iv_0 [10,20] + iv_1 [30,40] via bridge [18,32] -> keep fresh merged_id [10,40], tombstone iv_0 & iv_1
        EntityId const merged_id{before.max_allocated_entity_id.id + 1U};
        IdentitySnapshot coalesced = before;
        auto & iv_c = coalesced.containers_by_key.at("intervals");
        iv_c.elements = {
                ElementIdentityRecord{
                        .id = merged_id,
                        .time_value = 10,
                        .end_time_value = 40,
                        .local_index = 0}};
        coalesced.registry_slots_by_id.at(fix.iv_0.id).alive = false;
        coalesced.registry_slots_by_id.at(fix.iv_1.id).alive = false;
        registerSyntheticSlot(coalesced, merged_id, EntityKind::IntervalEntity, "intervals", 0, 0, true);
        coalesced.rebuildDerivedIndexes();

        TombstoneLedger ledger;
        auto const r_ok = verifyContractTransition(
                IdentityContract::CoalesceOrBranch,
                ContractTargetScope::forTarget("intervals", "IntervalCoalesce"),
                before,
                coalesced,
                ledger);
        INFO(r_ok.formatReport());
        CHECK(r_ok.ok());

        // Corrupted 1: Coalesced loser iv_1 dropped from container without tombstoning in EntityRegistry
        IdentitySnapshot missing_tomb = coalesced;
        missing_tomb.registry_slots_by_id.at(fix.iv_1.id).alive = true;
        missing_tomb.rebuildDerivedIndexes();
        TombstoneLedger l_bad1;
        auto const r_bad1 = verifyContractTransition(
                IdentityContract::CoalesceOrBranch,
                ContractTargetScope::forTarget("intervals"),
                before,
                missing_tomb,
                l_bad1);
        CHECK_FALSE(r_bad1.ok());
        CHECK(reportContains(r_bad1, "without tombstoning"));

        // Corrupted 2: Subsequent branch reuses tombstoned iv_0 from ledger
        IdentitySnapshot bad_branch = coalesced;
        bad_branch.containers_by_key.at("intervals").elements.push_back(ElementIdentityRecord{.id = fix.iv_0, .time_value = 50, .end_time_value = 60, .local_index = 0});
        bad_branch.registry_slots_by_id.at(fix.iv_0.id).alive = true;
        bad_branch.registry_slots_by_id.at(fix.iv_0.id).time_value = 50;
        bad_branch.rebuildDerivedIndexes();
        TombstoneLedger l_bad2 = ledger;
        auto const r_bad2 = verifyContractTransition(
                IdentityContract::CoalesceOrBranch,
                ContractTargetScope::forTarget("intervals"),
                coalesced,
                bad_branch,
                l_bad2);
        CHECK_FALSE(r_bad2.ok());
        CHECK(reportContains(r_bad2, "TOMBSTONED"));
    }

    SECTION("Bucket 6: valid out-of-place derived container and upstream-mutation detection") {
        EntityId const c_derived{before.max_allocated_entity_id.id + 1U};
        EntityId const d0{before.max_allocated_entity_id.id + 2U};
        IdentitySnapshot derived = before;
        ContainerIdentitySnapshot out_c;
        out_c.container_id = c_derived;
        out_c.current_key = "derived_masks";
        out_c.data_type = DM_DataType::Mask;
        out_c.time_key = "cam";
        out_c.is_owning = true;
        out_c.elements = {
                ElementIdentityRecord{.id = d0, .time_value = 5, .end_time_value = 5, .local_index = 0}};
        derived.containers_by_key.emplace("derived_masks", std::move(out_c));
        registerSyntheticSlot(derived, c_derived, EntityKind::ContainerEntity, "derived_masks", 0, 0, true);
        registerSyntheticSlot(derived, d0, EntityKind::MaskEntity, "derived_masks", 0, 0, true);
        derived.rebuildDerivedIndexes();

        TombstoneLedger ledger;
        auto const r_ok = verifyContractTransition(
                IdentityContract::DerivedTransformMapping,
                ContractTargetScope::forDerived("derived_masks", {"pts"}, "PointsToMask"),
                before,
                derived,
                ledger);
        INFO(r_ok.formatReport());
        CHECK(r_ok.ok());

        // Corrupted: upstream input "pts" was mutated during out-of-place transform
        IdentitySnapshot mutated_up = derived;
        mutated_up.containers_by_key.at("pts").container_version += 1;
        TombstoneLedger l_bad;
        auto const r_bad = verifyContractTransition(
                IdentityContract::DerivedTransformMapping,
                ContractTargetScope::forDerived("derived_masks", {"pts"}),
                before,
                mutated_up,
                l_bad);
        CHECK_FALSE(r_bad.ok());
        CHECK(reportContains(r_bad, "mutated upstream"));
    }
}

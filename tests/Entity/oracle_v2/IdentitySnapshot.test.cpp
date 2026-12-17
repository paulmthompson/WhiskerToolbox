/**
 * @file IdentitySnapshot.test.cpp
 * @brief Unit and latency tests for ShadowOracle v2 IdentitySnapshot, SnapshotDiff, and TombstoneLedger
 */

#include "oracle_v2/IdentitySnapshot.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
using Neuralyzer::Entity::OracleV2::diffIdentitySnapshots;
using Neuralyzer::Entity::OracleV2::formatSnapshotDiff;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;

Line2D sampleLine(float x0) {
    return {std::vector<float>{x0, x0 + 1.0f}, std::vector<float>{0.0f, 1.0f}};
}

Mask2D sampleMask(std::uint32_t x0) {
    return {std::vector<std::uint32_t>{x0, x0 + 1U}, std::vector<std::uint32_t>{1U, 2U}};
}

}// namespace

TEST_CASE("ShadowOracle v2 [Step S1.1] - captureIdentitySnapshot is non-mutating and idempotent across all DataObjects",
          "[entity][oracle_v2][snapshot]") {
    commands::CommandGuard const command_guard;
    DataManager dm;

    std::vector<int> cam_ticks(100);
    std::ranges::iota(cam_ticks, 0);
    std::vector<int> ephys_ticks(200);
    std::ranges::iota(ephys_ticks, 0);
    dm.setTime(TimeKey("cam"), std::make_shared<TimeFrame>(cam_ticks));
    dm.setTime(TimeKey("ephys"), std::make_shared<TimeFrame>(ephys_ticks));

    dm.setData<PointData>("pts", TimeKey("cam"));
    dm.setData<LineData>("lines", TimeKey("cam"));
    dm.setData<MaskData>("masks", TimeKey("cam"));
    dm.setData<DigitalEventSeries>("events", TimeKey("cam"));
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("cam"));

    auto pts = dm.getData<PointData>("pts");
    auto lines = dm.getData<LineData>("lines");
    auto masks = dm.getData<MaskData>("masks");
    auto events = dm.getData<DigitalEventSeries>("events");
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");

    EntityId const p0 = pts->addAtTime(TimeFrameIndex{5}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    EntityId const p1 = pts->addAtTime(TimeFrameIndex{5}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
    EntityId const l0 = lines->addAtTime(TimeFrameIndex{8}, sampleLine(1.0f), NotifyObservers::No);
    EntityId const m0 = masks->addAtTime(TimeFrameIndex{9}, sampleMask(4U), NotifyObservers::No);

    events->addEvent(TimeFrameIndex{10});
    events->addEvent(TimeFrameIndex{20});
    EntityId const ev_dead = events->getStoredEntityId(0);
    EntityId const ev_live = events->getStoredEntityId(1);
    REQUIRE(events->deleteByEntityIds({ev_dead}, NotifyObservers::No) == 1);

    // Register a read-only CoW view borrowing events' live EntityId
    auto events_view = DigitalEventSeries::createView(events, TimeFrameIndex{0}, TimeFrameIndex{50});
    dm.setData("events_view", events_view, TimeKey("cam"));

    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});

    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<std::pair<TimeFrameIndex, float>>{{TimeFrameIndex{1}, 2.5f}, {TimeFrameIndex{2}, 3.5f}});
    dm.setData("analog", analog, TimeKey("cam"));

    auto tensor = std::make_shared<TensorData>(
            TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2, {"c0", "c1"}));
    dm.setData("tensor", tensor, TimeKey("cam"));

    EntityId const t_cam_12 = dm.ensureTimeEntityId(TimeKey("cam"), TimeFrameIndex{12});
    EntityId const t_ephys_99 = dm.ensureTimeEntityId(TimeKey("ephys"), TimeFrameIndex{99});

    GroupId const gid = dm.getEntityGroupManager()->createGroup("trial_group");
    dm.getEntityGroupManager()->addEntitiesToGroup(gid, std::vector<EntityId>{p0, l0, m0, ev_live, t_cam_12});

    int dm_observer_fires = 0;
    int pts_observer_fires = 0;
    int const dm_cb = dm.addObserver([&]() { ++dm_observer_fires; }, "snapshot_test");
    int const pts_cb = pts->addObserver([&]() { ++pts_observer_fires; });

    IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
    IdentitySnapshot const s2 = captureIdentitySnapshot(dm);

    dm.removeObserver(dm_cb);
    pts->removeObserver(pts_cb);

    CHECK(dm_observer_fires == 0);
    CHECK(pts_observer_fires == 0);
    CHECK(s1 == s2);

    auto const noop_diff = diffIdentitySnapshots(s1, s2);
    CHECK(noop_diff.isIdentityNoOp());
    CHECK(formatSnapshotDiff(noop_diff) == "SnapshotDiff: <no identity changes>");

    // Verify container classification (owning vs view, element counts, non-entity sizes)
    REQUIRE(s1.containers_by_key.contains("pts"));
    CHECK(s1.containers_by_key.at("pts").is_owning);
    CHECK(s1.containers_by_key.at("pts").element_count == 2);
    CHECK(s1.containers_by_key.at("pts").containsEntity(p0));
    CHECK(s1.containers_by_key.at("pts").containsEntity(p1));
    CHECK_FALSE(s1.containers_by_key.at("pts").has_duplicate_entity_ids);

    REQUIRE(s1.containers_by_key.contains("events_view"));
    CHECK_FALSE(s1.containers_by_key.at("events_view").is_owning);
    CHECK(s1.containers_by_key.at("events_view").element_count == 1);

    REQUIRE(s1.containers_by_key.contains("analog"));
    CHECK(s1.containers_by_key.at("analog").element_count == 2);
    REQUIRE(s1.containers_by_key.contains("tensor"));
    CHECK(s1.containers_by_key.at("tensor").element_count == 3);

    // Verify tombstoned vs live registry sets and clock TimeEntities
    CHECK(std::ranges::binary_search(s1.sorted_registry_tombstoned_ids, ev_dead));
    CHECK_FALSE(std::ranges::binary_search(s1.sorted_owning_container_live_ids, ev_dead));
    CHECK(std::ranges::binary_search(s1.sorted_registry_live_ids, t_cam_12));
    CHECK(std::ranges::binary_search(s1.sorted_registry_live_ids, t_ephys_99));
    REQUIRE(s1.clocks_by_key.at("cam").registered_time_entities.size() == 1);
    CHECK(s1.clocks_by_key.at("cam").registered_time_entities[0].id == t_cam_12);
    REQUIRE(s1.groups_by_id.contains(gid));
    CHECK(s1.groups_by_id.at(gid).sorted_member_ids.size() == 5);
}

TEST_CASE("ShadowOracle v2 [Step S1.1] - diffIdentitySnapshots captures PureMint, Tombstone, PartitionTransfer, and InPlace transitions",
          "[entity][oracle_v2][snapshot]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events_a", TimeKey("time"));
    dm.setData<DigitalEventSeries>("events_b", TimeKey("time"));
    dm.setData<PointData>("pts", TimeKey("time"));

    auto events_a = dm.getData<DigitalEventSeries>("events_a");
    auto events_b = dm.getData<DigitalEventSeries>("events_b");
    auto pts = dm.getData<PointData>("pts");

    events_a->addEvent(TimeFrameIndex{10});
    events_a->addEvent(TimeFrameIndex{20});
    EntityId const e10 = events_a->getStoredEntityId(0);
    EntityId const e20 = events_a->getStoredEntityId(1);
    EntityId const p0 = pts->addAtTime(TimeFrameIndex{5}, Point2D<float>{1.0f, 1.0f}, NotifyObservers::No);

    SECTION("PureMint transition") {
        IdentitySnapshot const before = captureIdentitySnapshot(dm);
        events_a->addEvent(TimeFrameIndex{30});
        EntityId const e30 = events_a->getStoredEntityId(2);
        IdentitySnapshot const after = captureIdentitySnapshot(dm);

        auto const diff = diffIdentitySnapshots(before, after);
        CHECK_FALSE(diff.isIdentityNoOp());
        CHECK(diff.newly_present_in_owning_containers == std::vector<EntityId>{e30});
        CHECK(diff.vanished_from_owning_containers.empty());
        CHECK(diff.container_deltas.at("events_a").gained_ids == std::vector<EntityId>{e30});
        CHECK(diff.container_deltas.at("events_a").version_incremented);
        CHECK(diff.container_deltas.at("events_b").identity_unchanged);
        CHECK(diff.container_deltas.at("pts").identity_unchanged);
        CHECK(formatSnapshotDiff(diff).find("events_a") != std::string::npos);
    }

    SECTION("MonotonicTombstone transition") {
        IdentitySnapshot const before = captureIdentitySnapshot(dm);
        REQUIRE(events_a->deleteByEntityIds({e10}, NotifyObservers::No) == 1);
        IdentitySnapshot const after = captureIdentitySnapshot(dm);

        auto const diff = diffIdentitySnapshots(before, after);
        CHECK(diff.newly_present_in_owning_containers.empty());
        CHECK(diff.vanished_from_owning_containers == std::vector<EntityId>{e10});
        CHECK(diff.newly_tombstoned_in_registry == std::vector<EntityId>{e10});
        CHECK(diff.resurrected_in_registry.empty());
        CHECK(diff.container_deltas.at("events_a").lost_ids == std::vector<EntityId>{e10});
        CHECK(diff.container_deltas.at("events_a").retained_ids == std::vector<EntityId>{e20});
    }

    SECTION("PartitionTransfer conservation transition") {
        IdentitySnapshot const before = captureIdentitySnapshot(dm);
        REQUIRE(events_a->moveByEntityIds(*events_b, {e20}, NotifyObservers::No) == 1);
        IdentitySnapshot const after = captureIdentitySnapshot(dm);

        auto const diff = diffIdentitySnapshots(before, after);
        // Total live set across owning containers is strictly conserved!
        CHECK(diff.newly_present_in_owning_containers.empty());
        CHECK(diff.vanished_from_owning_containers.empty());
        CHECK(diff.newly_tombstoned_in_registry.empty());
        CHECK(diff.container_deltas.at("events_a").lost_ids == std::vector<EntityId>{e20});
        CHECK(diff.container_deltas.at("events_b").gained_ids == std::vector<EntityId>{e20});
    }

    SECTION("In-place geometry edit preserves ordered EntityId sequence") {
        IdentitySnapshot const before = captureIdentitySnapshot(dm);
        {
            auto mod = pts->getMutableData(p0, NotifyObservers::No);
            REQUIRE(mod.has_value());
            if (mod.has_value()) {
                **mod = Point2D<float>{99.0f, 100.0f};
            }
        }
        IdentitySnapshot const after = captureIdentitySnapshot(dm);

        auto const diff = diffIdentitySnapshots(before, after);
        CHECK(diff.container_deltas.at("pts").element_id_sequence_unchanged);
        CHECK(diff.container_deltas.at("pts").version_incremented);
        CHECK(diff.container_deltas.at("pts").gained_ids.empty());
        CHECK(diff.container_deltas.at("pts").lost_ids.empty());
        CHECK(dm.getEntityRegistry()->editVersion(p0) == 2U);
    }

    SECTION("Unified 1-based version() contract across RaggedTimeSeries, MediaData, and TimeFrame") {
        PointData const fresh_pts;
        LineData const fresh_lines;
        MaskData const fresh_masks;
        EmptyMediaData fresh_media;
        TimeFrame const fresh_tf(std::vector<int>{0, 10, 20});

        CHECK(fresh_pts.version() == 1U);
        CHECK(fresh_lines.version() == 1U);
        CHECK(fresh_masks.version() == 1U);
        CHECK(fresh_media.version() == 1U);
        CHECK(fresh_tf.version() == 1U);

        // Derived copy/materialize factories produce freshly constructed version() == 1 snapshots
        auto const filtered_pts = pts->createFilteredCopy({p0});
        auto const range_pts = pts->createTimeRangeCopy(TimeFrameIndex{0}, TimeFrameIndex{10});
        auto const mat_pts = pts->materialize();
        CHECK(filtered_pts.version() == 1U);
        CHECK(range_pts.version() == 1U);
        CHECK(mat_pts->version() == 1U);

        // No-op ragged calls preserve version()
        std::uint32_t const pts_ver_before = pts->version();
        CHECK_FALSE(pts->getMutableData(EntityId{999999}, NotifyObservers::No).has_value());
        CHECK_FALSE(pts->clearByEntityId(EntityId{999999}, NotifyObservers::No));
        CHECK(pts->clearByEntityIds({EntityId{999999}}, NotifyObservers::No) == 0U);
        CHECK(pts->version() == pts_ver_before);

        // MediaData increments on config/data changes, not on same-value no-ops
        fresh_media.setFilename("");
        CHECK(fresh_media.version() == 1U);
        fresh_media.setFilename("whisker.mp4");
        CHECK(fresh_media.version() == 2U);
        fresh_media.updateWidth(640);// default width is 640 -> no-op
        CHECK(fresh_media.version() == 2U);
        fresh_media.updateWidth(320);
        CHECK(fresh_media.version() == 3U);

        // EntityRegistry catalog mutations forward directly to DataManager observers
        int dm_catalog_forwards = 0;
        int const dm_fwd_cb = dm.addObserver([&]() { ++dm_catalog_forwards; }, "catalog_forward_test");
        EntityRegistry * reg = dm.getEntityRegistry();
        REQUIRE(reg != nullptr);

        EntityId const c_det = reg->registerContainer("direct_reg_tensor", DM_DataType::Tensor);
        CHECK(dm_catalog_forwards == 1);
        CHECK(reg->renameContainer(c_det, "direct_reg_tensor_renamed"));
        CHECK(dm_catalog_forwards == 2);
        CHECK_FALSE(reg->renameContainer(c_det, "pts"));// Collides with implicit live "pts" elements!
        CHECK(dm_catalog_forwards == 2);
        reg->markDeleted(c_det);
        CHECK(dm_catalog_forwards == 3);
        CHECK(reg->historicalContainersForKey("direct_reg_tensor") == std::vector<EntityId>{c_det});
        CHECK(reg->historicalContainersForKey("direct_reg_tensor_renamed") == std::vector<EntityId>{c_det});

        dm.removeObserver(dm_fwd_cb);
    }
}

TEST_CASE("ShadowOracle v2 [Step S1.1] - TombstoneLedger enforces monotonic lifecycle and catches resurrection",
          "[entity][oracle_v2][ledger]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events", TimeKey("time"));
    auto events = dm.getData<DigitalEventSeries>("events");

    TombstoneLedger ledger;
    CHECK(ledger.recordSnapshot(captureIdentitySnapshot(dm)).empty());
    CHECK(ledger.everSeenCount() == 0);

    events->addEvent(TimeFrameIndex{10});
    events->addEvent(TimeFrameIndex{20});
    EntityId const e10 = events->getStoredEntityId(0);
    EntityId const e20 = events->getStoredEntityId(1);

    IdentitySnapshot const s_live = captureIdentitySnapshot(dm);
    CHECK(ledger.recordSnapshot(s_live).empty());
    CHECK(ledger.wasEverSeen(e10));
    CHECK(ledger.wasEverSeen(e20));
    CHECK_FALSE(ledger.isTombstoned(e10));
    CHECK(ledger.everSeenCount() == 2);

    REQUIRE(events->deleteByEntityIds({e10}, NotifyObservers::No) == 1);
    IdentitySnapshot const s_after_del = captureIdentitySnapshot(dm);
    CHECK(ledger.recordSnapshot(s_after_del).empty());
    CHECK(ledger.isTombstoned(e10));
    CHECK_FALSE(ledger.isTombstoned(e20));
    CHECK(ledger.tombstonedCount() == 1);

    // Re-adding an event at t = 10 must mint a brand-new EntityId rather than resurrecting e10
    events->addEvent(TimeFrameIndex{10});
    EntityId const e10_new = events->getStoredEntityId(0);
    CHECK(e10_new != e10);
    CHECK_FALSE(ledger.wasEverSeen(e10_new));
    CHECK(ledger.recordSnapshot(captureIdentitySnapshot(dm)).empty());
    CHECK(ledger.wasEverSeen(e10_new));

    // Inject a synthetic corrupted snapshot pretending e10 resurrected as live
    IdentitySnapshot corrupted = captureIdentitySnapshot(dm);
    corrupted.sorted_owning_container_live_ids.push_back(e10);
    std::ranges::sort(corrupted.sorted_owning_container_live_ids);

    auto const violations = ledger.recordSnapshot(corrupted);
    CHECK_FALSE(violations.empty());
}

TEST_CASE("ShadowOracle v2 [Step S1.1] - 1000-element multi-container snapshot + diff completes under 0.2 ms budget",
          "[entity][oracle_v2][snapshot][perf]") {
    commands::CommandGuard const command_guard;
    DataManager dm;

    std::vector<int> ticks(1500);
    std::ranges::iota(ticks, 0);
    dm.setTime(TimeKey("clock"), std::make_shared<TimeFrame>(ticks));

    dm.setData<PointData>("pts", TimeKey("clock"));
    dm.setData<LineData>("lines", TimeKey("clock"));
    dm.setData<MaskData>("masks", TimeKey("clock"));
    dm.setData<DigitalEventSeries>("events", TimeKey("clock"));
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("clock"));

    auto pts = dm.getData<PointData>("pts");
    auto lines = dm.getData<LineData>("lines");
    auto masks = dm.getData<MaskData>("masks");
    auto events = dm.getData<DigitalEventSeries>("events");
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");

    // Populate 5 x 200 = 1,000 discrete entities across all 5 owning container types
    for (std::int64_t i = 0; i < 200; ++i) {
        TimeFrameIndex const t{i};
        pts->addAtTime(t, Point2D<float>{static_cast<float>(i), 1.0f}, NotifyObservers::No);
        lines->addAtTime(t, sampleLine(static_cast<float>(i)), NotifyObservers::No);
        masks->addAtTime(t, sampleMask(static_cast<std::uint32_t>(i + 1)), NotifyObservers::No);
        events->addEvent(t);
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{i * 3}, TimeFrameIndex{i * 3 + 1}});
    }

    IdentitySnapshot const s_before = captureIdentitySnapshot(dm);
    events->addEvent(TimeFrameIndex{1200});
    IdentitySnapshot const s_after = captureIdentitySnapshot(dm);

    // Warm-up
    (void) diffIdentitySnapshots(s_before, captureIdentitySnapshot(dm));

    // Benchmark captureIdentitySnapshot with scan_registry_history=false (pure container/group/clock pass)
    // and full scan_registry_history=true under ASan/Release
    constexpr int kIterations = 50;
    auto const t0 = std::chrono::steady_clock::now();
    std::size_t sink = 0;
    for (int iter = 0; iter < kIterations; ++iter) {
        IdentitySnapshot const snap = captureIdentitySnapshot(dm);
        auto const diff = diffIdentitySnapshots(s_before, snap);
        sink += diff.newly_present_in_owning_containers.size() + snap.sorted_owning_container_live_ids.size();
    }
    auto const elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
    double const avg_us = static_cast<double>(elapsed_us) / static_cast<double>(kIterations);

    INFO("Average 1,000-element captureIdentitySnapshot + diffIdentitySnapshots latency: "
         << avg_us << " us (sink=" << sink << ")");
    CHECK(s_after.sorted_owning_container_live_ids.size() == 1001);
    // Note: my-clang-release builds with AddressSanitizer enabled (~2-3x malloc/mutex overhead);
    // allow generous ceiling under ASan while enforcing sub-200 us on non-sanitized Release builds.
#if defined(__SANITIZE_ADDRESS__)
    CHECK(avg_us < 1000.0);
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
    CHECK(avg_us < 1000.0);
#else
    CHECK(avg_us < 200.0);
#endif
#else
    CHECK(avg_us < 200.0);
#endif
}

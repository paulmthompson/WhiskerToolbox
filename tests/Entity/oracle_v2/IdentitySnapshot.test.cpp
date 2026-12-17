/**
 * @file IdentitySnapshot.test.cpp
 * @brief Unit and latency tests for ShadowOracle v2 IdentitySnapshot, SnapshotDiff, and TombstoneLedger
 */

#include "oracle_v2/IdentitySnapshot.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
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
    IdentitySnapshot const s_initial = captureIdentitySnapshot(dm);
    CHECK(ledger.recordSnapshot(s_initial).empty());
    // Default "time" TimeFrameEntity, default "media" ContainerEntity, and "events" ContainerEntity
    CHECK(dm.getTime(TimeKey("time"))->containerId().isValid());
    CHECK(dm.getData<MediaData>("media")->containerId().isValid());
    CHECK(events->containerId().isValid());
    CHECK(ledger.everSeenCount() == 3);

    events->addEvent(TimeFrameIndex{10});
    events->addEvent(TimeFrameIndex{20});
    EntityId const e10 = events->getStoredEntityId(0);
    EntityId const e20 = events->getStoredEntityId(1);

    IdentitySnapshot const s_live = captureIdentitySnapshot(dm);
    CHECK(ledger.recordSnapshot(s_live).empty());
    CHECK(ledger.wasEverSeen(e10));
    CHECK(ledger.wasEverSeen(e20));
    CHECK_FALSE(ledger.isTombstoned(e10));
    CHECK(ledger.everSeenCount() == 5);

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

TEST_CASE("Entity Track A [Step 2.1] - ContainerIdentity embedding, zero-registry construction, preview reuse, and outliving DataManager safety",
          "[entity][container_identity][step2_1]") {
    commands::CommandGuard const command_guard;

    SECTION("Zero-registry default construction, copy non-aliasing, move transfer, and CoW views") {
        DataManager dm;
        EntityRegistry const * reg = dm.getEntityRegistry();
        REQUIRE(reg != nullptr);

        dm.setData<PointData>("pts", TimeKey("time"));
        dm.setData<DigitalEventSeries>("events", TimeKey("time"));
        dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
        auto analog_src = std::make_shared<AnalogTimeSeries>(
                std::vector<std::pair<TimeFrameIndex, float>>{
                        {TimeFrameIndex{0}, 1.0f},
                        {TimeFrameIndex{1}, 2.0f}});
        dm.setData("analog", analog_src, TimeKey("time"));
        auto tensor_src = std::make_shared<TensorData>(
                TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f}, 2, 2, {"a", "b"}));
        dm.setData("tensor", tensor_src, TimeKey("time"));

        auto pts = dm.getData<PointData>("pts");
        auto events = dm.getData<DigitalEventSeries>("events");
        auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
        (void) pts->addAtTime(TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        events->addEvent(TimeFrameIndex{2});
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{5}});

        std::size_t const slots_before = reg->slotCount();
        std::uint64_t const locks_before = reg->mutexLockCount();

        // Default-constructed instances of all DataObjects + TimeFrame remain unbound (0 locks, 0 slots)
        PointData const def_pts;
        LineData const def_lines;
        MaskData const def_masks;
        DigitalEventSeries const def_ev;
        DigitalIntervalSeries const def_iv;
        AnalogTimeSeries const def_ana;
        RaggedAnalogTimeSeries const def_rana;
        TensorData const def_ten;
        EmptyMediaData const def_med;
        TimeFrame const def_tf(std::vector<int>{0, 1, 2});

        CHECK_FALSE(def_pts.containerId().isValid());
        CHECK_FALSE(def_lines.containerId().isValid());
        CHECK_FALSE(def_masks.containerId().isValid());
        CHECK_FALSE(def_ev.containerId().isValid());
        CHECK_FALSE(def_iv.containerId().isValid());
        CHECK_FALSE(def_ana.containerId().isValid());
        CHECK_FALSE(def_rana.containerId().isValid());
        CHECK_FALSE(def_ten.containerId().isValid());
        CHECK_FALSE(def_med.containerId().isValid());
        CHECK_FALSE(def_tf.containerId().isValid());

        // Copy construction/cloning from bound DataObjects never aliases containerId()
        auto const range_pts = pts->createTimeRangeCopy(TimeFrameIndex{0}, TimeFrameIndex{10});
        DigitalEventSeries copied_ev(*events);
        DigitalIntervalSeries copied_iv(*intervals);
        TensorData copied_ten(*tensor_src);
        TimeFrame const copied_tf(*dm.getTime(TimeKey("time")));
        copied_ev.addEvent(TimeFrameIndex{99});
        copied_iv.addEvent(TimeFrameInterval{TimeFrameIndex{90}, TimeFrameIndex{95}});
        copied_ten.setColumnNames({"c0", "c1"});
        CHECK_FALSE(range_pts.containerId().isValid());
        CHECK_FALSE(copied_ev.containerId().isValid());
        CHECK_FALSE(copied_iv.containerId().isValid());
        CHECK_FALSE(copied_ten.containerId().isValid());
        CHECK_FALSE(copied_tf.containerId().isValid());
        CHECK(range_pts.version() == 1U);
        CHECK(copied_ev.version() == 2U);
        CHECK(copied_iv.version() == 2U);
        CHECK(copied_ten.version() == 2U);
        CHECK(copied_tf.version() == 1U);

        // CoW views remain unbound with 0 EntityRegistry locks
        auto const ev_view = DigitalEventSeries::createView(events, TimeFrameIndex{0}, TimeFrameIndex{10});
        auto const iv_view = DigitalIntervalSeries::createView(intervals, TimeFrameIndex{0}, TimeFrameIndex{10});
        auto const ana_view = AnalogTimeSeries::createView(analog_src, TimeFrameIndex{0}, TimeFrameIndex{1});
        CHECK_FALSE(ev_view->containerId().isValid());
        CHECK_FALSE(iv_view->containerId().isValid());
        CHECK_FALSE(ana_view->containerId().isValid());

        CHECK(reg->mutexLockCount() == locks_before);
        CHECK(reg->slotCount() == slots_before);

        // Move construction transfers ContainerIdentity cleanly
        TensorData movable_ten = TensorData::createOrdinal2D({7.0f, 8.0f}, 1, 2, {"p", "q"});
        EntityId const movable_cid = movable_ten.bindDetachedPreview(dm.getEntityRegistryShared());
        REQUIRE(movable_cid.isValid());
        TensorData const moved_ten(std::move(movable_ten));
        CHECK(moved_ten.containerId() == movable_cid);
    }

    SECTION("All hosted DataObjects and TimeFrames carry ContainerEntity/TimeFrameEntity ownership and version sync") {
        DataManager dm;
        EntityRegistry const * reg = dm.getEntityRegistry();
        REQUIRE(reg != nullptr);

        std::vector<int> ticks(50);
        std::ranges::iota(ticks, 0);
        dm.setTime(TimeKey("cam"), std::make_shared<TimeFrame>(ticks));
        auto cam_tf = dm.getTime(TimeKey("cam"));
        REQUIRE(cam_tf != nullptr);
        CHECK(cam_tf->containerId().isValid());
        CHECK(reg->findTimeFrameByKey("cam") == cam_tf->containerId());

        dm.setData<PointData>("pts", TimeKey("cam"));
        dm.setData<LineData>("lines", TimeKey("cam"));
        dm.setData<MaskData>("masks", TimeKey("cam"));
        dm.setData<DigitalEventSeries>("events", TimeKey("cam"));
        dm.setData<DigitalIntervalSeries>("intervals", TimeKey("cam"));
        dm.setData<AnalogTimeSeries>("analog", TimeKey("cam"));
        dm.setData<RaggedAnalogTimeSeries>("ragged_analog", TimeKey("cam"));
        dm.setData("tensor", std::make_shared<TensorData>(TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2, {"x", "y"})),
                   TimeKey("cam"));

        auto pts = dm.getData<PointData>("pts");
        auto lines = dm.getData<LineData>("lines");
        auto masks = dm.getData<MaskData>("masks");
        auto events = dm.getData<DigitalEventSeries>("events");
        auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
        auto analog = dm.getData<AnalogTimeSeries>("analog");
        auto ragged_analog = dm.getData<RaggedAnalogTimeSeries>("ragged_analog");
        auto tensor = dm.getData<TensorData>("tensor");
        auto media = dm.getData<MediaData>("media");

        EntityId const p0 = pts->addAtTime(TimeFrameIndex{3}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        EntityId const l0 = lines->addAtTime(TimeFrameIndex{4}, sampleLine(2.0f), NotifyObservers::No);
        EntityId const m0 = masks->addAtTime(TimeFrameIndex{5}, sampleMask(3U), NotifyObservers::No);
        events->addEvent(TimeFrameIndex{6});
        EntityId const e0 = events->getStoredEntityId(0);
        intervals->addEvent(TimeFrameInterval{TimeFrameIndex{7}, TimeFrameIndex{9}});
        EntityId const iv0 = intervals->getStoredEntityId(0);
        EntityId const t0 = dm.ensureTimeEntityId(TimeKey("cam"), TimeFrameIndex{10});
        auto const t_seq = dm.ensureTimeEntityIds(TimeKey("cam"), TimeFrameIndex{20}, TimeFrameIndex{22});
        REQUIRE(t_seq.size() == 3U);

        // Direct ContainerEntity / TimeFrameEntity ownership (zero implicit 0-owner orphans!)
        CHECK(reg->ownerContainer(p0) == pts->containerId());
        CHECK(reg->ownerContainer(l0) == lines->containerId());
        CHECK(reg->ownerContainer(m0) == masks->containerId());
        CHECK(reg->ownerContainer(e0) == events->containerId());
        CHECK(reg->ownerContainer(iv0) == intervals->containerId());
        CHECK(reg->ownerContainer(t0) == cam_tf->containerId());
        CHECK(reg->ownerContainer(t_seq[1]) == cam_tf->containerId());

        // Container mutations keep DataObject::version() and EntityRegistry::editVersion() in lockstep
        ragged_analog->setDataAtTime(
                TimeFrameIndex{1}, std::vector<float>{1.5f, 2.5f}, NotifyObservers::No);
        tensor->setColumnNames({"u", "v"});
        media->updateWidth(320);
        CHECK(ragged_analog->version() == reg->editVersion(ragged_analog->containerId()));
        CHECK(tensor->version() == reg->editVersion(tensor->containerId()));
        CHECK(media->version() == reg->editVersion(media->containerId()));
        CHECK(analog->version() == reg->editVersion(analog->containerId()));

        auto const inv = Neuralyzer::Entity::validateEntityInvariants(dm);
        INFO("validateEntityInvariants violations = " << inv.violations.size());
        CHECK(inv.ok());

        // Deleting a registered CoW view tombstones only the view's ContainerEntity, NOT borrowed elements!
        auto ev_view = DigitalEventSeries::createView(events, TimeFrameIndex{0}, TimeFrameIndex{20});
        dm.setData("ev_view", ev_view, TimeKey("cam"));
        EntityId const view_cid = ev_view->containerId();
        CHECK(view_cid.isValid());
        REQUIRE(dm.deleteData("ev_view"));
        CHECK_FALSE(reg->isAlive(view_cid));
        CHECK(reg->isAlive(e0));
        CHECK(reg->ownerContainer(e0) == events->containerId());

        // Overwriting an owning key tombstones old container & owned elements and mints a fresh ContainerEntity
        EntityId const old_pts_cid = pts->containerId();
        dm.setData<PointData>("pts", TimeKey("cam"));
        auto new_pts = dm.getData<PointData>("pts");
        CHECK(new_pts->containerId().isValid());
        CHECK(new_pts->containerId() != old_pts_cid);
        CHECK_FALSE(reg->isAlive(old_pts_cid));
        CHECK_FALSE(reg->isAlive(p0));
        CHECK_FALSE(pts->containerId().isValid());
        CHECK(reg->historicalContainersForKey("pts") ==
              std::vector<EntityId>{old_pts_cid, new_pts->containerId()});
    }

    SECTION("Detached widget preview single-slot reuse, RAII cleanup, and promotion") {
        DataManager dm;
        auto reg = dm.getEntityRegistryShared();
        REQUIRE(reg != nullptr);
        EntityId const clock_id = dm.getTime(TimeKey("time"))->containerId();

        EntityId unsaved_preview_cid{0};
        std::size_t slots_after_first_bind = 0;
        {
            TensorData slider_preview = TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2, {"bin", "hz"});
            unsaved_preview_cid = slider_preview.bindDetachedPreview(reg, clock_id);
            REQUIRE(unsaved_preview_cid.isValid());
            CHECK(reg->isAlive(unsaved_preview_cid));
            CHECK(reg->containerName(unsaved_preview_cid).empty());
            slots_after_first_bind = reg->slotCount();

            // 50 simulated 60 FPS slider updates allocate ZERO new arena slots!
            for (int drag = 0; drag < 50; ++drag) {
                EntityId const reused_cid = slider_preview.bindDetachedPreview(reg, clock_id);
                CHECK(reused_cid == unsaved_preview_cid);
            }
            CHECK(reg->slotCount() == slots_after_first_bind);
            CHECK(slider_preview.version() == 51U);
            CHECK(reg->editVersion(unsaved_preview_cid) == 51U);
        }
        // Unsaved preview destructed -> automatically tombstoned in EntityRegistry!
        CHECK_FALSE(reg->isAlive(unsaved_preview_cid));

        // Promoted preview ("Save to DataManager") retains its exact ContainerEntity ID and stays alive
        EntityId promoted_cid{0};
        {
            auto saved_preview = std::make_shared<TensorData>(
                    TensorData::createOrdinal2D({3.0f, 4.0f}, 1, 2, {"bin", "hz"}));
            promoted_cid = saved_preview->bindDetachedPreview(reg, clock_id);
            REQUIRE(promoted_cid.isValid());
            dm.setData("psth_saved", saved_preview, TimeKey("time"));
            CHECK(saved_preview->containerId() == promoted_cid);
            CHECK_FALSE(saved_preview->containerIdentity().owns_detached_preview_slot);
        }
        CHECK(reg->isAlive(promoted_cid));
        CHECK(reg->findContainerByKey("psth_saved") == promoted_cid);
        CHECK(Neuralyzer::Entity::validateEntityInvariants(dm).ok());
    }

    SECTION("Outliving DataManager and stack EntityRegistry lifetime safety under ASan") {
        std::shared_ptr<PointData> outliving_pts;
        std::shared_ptr<TensorData> outliving_preview;
        {
            DataManager ephemeral_dm;
            ephemeral_dm.setData<PointData>("pts", TimeKey("time"));
            outliving_pts = ephemeral_dm.getData<PointData>("pts");
            (void) outliving_pts->addAtTime(
                    TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);

            outliving_preview = std::make_shared<TensorData>(
                    TensorData::createOrdinal2D({5.0f, 6.0f}, 1, 2, {"a", "b"}));
            (void) outliving_preview->bindDetachedPreview(ephemeral_dm.getEntityRegistryShared());
        }// ephemeral_dm and its EntityRegistry are destroyed here!

        // Post-destruction mutations and RAII teardown degrade cleanly without dangling pointers
        EntityId const post_dm_id = outliving_pts->addAtTime(
                TimeFrameIndex{2}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
        CHECK(post_dm_id == EntityId{0});
        outliving_preview->setColumnNames({"c", "d"});
        outliving_preview.reset();
        outliving_pts.reset();

        // Also verify standalone stack-allocated EntityRegistry outlived by a DataObject
        PointData outliving_stack_pts;
        {
            EntityRegistry stack_reg;
            outliving_stack_pts.setIdentityContext("stack_pts", &stack_reg);
            EntityId const live_id = outliving_stack_pts.addAtTime(
                    TimeFrameIndex{0}, Point2D<float>{9.0f, 9.0f}, NotifyObservers::No);
            CHECK(live_id.isValid());
        }// stack_reg destroyed here -> m_stack_token cleared!

        EntityId const post_stack_id = outliving_stack_pts.addAtTime(
                TimeFrameIndex{1}, Point2D<float>{8.0f, 8.0f}, NotifyObservers::No);
        CHECK(post_stack_id == EntityId{0});
    }
}

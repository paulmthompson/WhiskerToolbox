/**
 * @file IdentitySnapshot.test.cpp
 * @brief Unit and latency tests for ShadowOracle v2 IdentitySnapshot, SnapshotDiff, and TombstoneLedger
 */

#include "oracle_v2/IdentitySnapshot.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/Identity/DeleteData.hpp"
#include "Commands/Identity/MoveByEntityIds.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "Commands/Identity/RenameTimeFrame.hpp"
#include "Commands/Identity/SetTimeFrame.hpp"
#include "Commands/MutationGuard.hpp"
#include "Commands/register_core_commands.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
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

#include <rfl/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <random>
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

TEST_CASE("ShadowOracle - captureIdentitySnapshot is non-mutating and idempotent across all DataObjects",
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

    EntityId const p0 = pts->addAtTime(ClockTicks{5}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    EntityId const p1 = pts->addAtTime(ClockTicks{5}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
    EntityId const l0 = lines->addAtTime(ClockTicks{8}, sampleLine(1.0f), NotifyObservers::No);
    EntityId const m0 = masks->addAtTime(ClockTicks{9}, sampleMask(4U), NotifyObservers::No);

    events->addEvent(ClockTicks{10});
    events->addEvent(ClockTicks{20});
    EntityId const ev_dead = events->getStoredEntityId(0);
    EntityId const ev_live = events->getStoredEntityId(1);
    REQUIRE(events->deleteByEntityIdsWithReceipt({ev_dead}, NotifyObservers::No).removed_count == 1);

    // Register a read-only CoW view borrowing events' live EntityId
    auto events_view = DigitalEventSeries::createView(events, ClockTicks{0}, ClockTicks{50});
    dm.setData("events_view", events_view, TimeKey("cam"));

    intervals->addEvent(ClockTicksInterval{ClockTicks{30}, ClockTicks{40}});

    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<std::pair<TimeFrameIndex, float>>{{TimeFrameIndex{1}, 2.5f}, {TimeFrameIndex{2}, 3.5f}});
    dm.setData("analog", analog, TimeKey("cam"));

    auto tensor = std::make_shared<TensorData>(
            TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2, {"c0", "c1"}));
    dm.setData("tensor", tensor, TimeKey("cam"));

    EntityId const t_cam_12 = Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("cam"), TimeFrameIndex{12});
    EntityId const t_ephys_99 = Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("ephys"), TimeFrameIndex{99});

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

TEST_CASE("ShadowOracle - diffIdentitySnapshots captures PureMint, Tombstone, PartitionTransfer, and InPlace transitions",
          "[entity][oracle_v2][snapshot]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    std::vector<int> time_ticks(100);
    std::ranges::iota(time_ticks, 0);
    dm.setTime(TimeKey("time"), std::make_shared<TimeFrame>(std::move(time_ticks)), /*overwrite=*/true);
    dm.setData<DigitalEventSeries>("events_a", TimeKey("time"));
    dm.setData<DigitalEventSeries>("events_b", TimeKey("time"));
    dm.setData<PointData>("pts", TimeKey("time"));

    auto events_a = dm.getData<DigitalEventSeries>("events_a");
    auto events_b = dm.getData<DigitalEventSeries>("events_b");
    auto pts = dm.getData<PointData>("pts");

    events_a->addEvent(ClockTicks{10});
    events_a->addEvent(ClockTicks{20});
    EntityId const e10 = events_a->getStoredEntityId(0);
    EntityId const e20 = events_a->getStoredEntityId(1);
    EntityId const p0 = pts->addAtTime(ClockTicks{5}, Point2D<float>{1.0f, 1.0f}, NotifyObservers::No);

    SECTION("PureMint transition") {
        IdentitySnapshot const before = captureIdentitySnapshot(dm);
        events_a->addEvent(ClockTicks{30});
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
        REQUIRE(events_a->deleteByEntityIdsWithReceipt({e10}, NotifyObservers::No).removed_count == 1);
        IdentitySnapshot const after = captureIdentitySnapshot(dm);

        auto const diff = diffIdentitySnapshots(before, after);
        CHECK(diff.newly_present_in_owning_containers.empty());
        CHECK(diff.vanished_from_owning_containers == std::vector<EntityId>{e10});
        CHECK(diff.newly_tombstoned_in_registry == std::vector<EntityId>{e10});
        CHECK(diff.resurrected_in_registry.empty());
        CHECK(diff.container_deltas.at("events_a").lost_ids == std::vector<EntityId>{e10});
        CHECK(after.containers_by_key.at("events_a").sorted_unique_ids == std::vector<EntityId>{e20});
    }

    SECTION("PartitionTransfer conservation transition") {
        IdentitySnapshot const before = captureIdentitySnapshot(dm);
        REQUIRE(events_a->moveByEntityIdsWithReceipt(*events_b, {e20}, NotifyObservers::No).moved_count == 1);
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
        MediaData fresh_media;
        TimeFrame const fresh_tf(std::vector<int>{0, 10, 20});

        CHECK(fresh_pts.version() == 1U);
        CHECK(fresh_lines.version() == 1U);
        CHECK(fresh_masks.version() == 1U);
        CHECK(fresh_media.version() == 1U);
        CHECK(fresh_tf.version() == 1U);

        // Derived copy/materialize factories produce freshly constructed version() == 1 snapshots
        auto const filtered_pts = PointData::createView(pts, std::unordered_set<EntityId>{p0})->materialize();
        auto const range_pts = PointData::createView(pts, ClockTicks{0}, ClockTicks{10})->materialize();
        auto const mat_pts = pts->materialize();
        CHECK(filtered_pts->version() == 1U);
        CHECK(range_pts->version() == 1U);
        CHECK(mat_pts->version() == 1U);

        // No-op ragged calls preserve version()
        std::uint32_t const pts_ver_before = pts->version();
        CHECK_FALSE(pts->getMutableData(EntityId{999999}, NotifyObservers::No).has_value());
        CHECK_FALSE(pts->clearByEntityId(EntityId{999999}, NotifyObservers::No));
        CHECK(pts->clearByEntityIdsWithReceipt({EntityId{999999}}, NotifyObservers::No).removed_count == 0U);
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

TEST_CASE("ShadowOracle - TombstoneLedger enforces monotonic lifecycle and catches resurrection",
          "[entity][oracle_v2][ledger]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    std::vector<int> time_ticks(100);
    std::ranges::iota(time_ticks, 0);
    dm.setTime(TimeKey("time"), std::make_shared<TimeFrame>(std::move(time_ticks)), /*overwrite=*/true);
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

    events->addEvent(ClockTicks{10});
    events->addEvent(ClockTicks{20});
    EntityId const e10 = events->getStoredEntityId(0);
    EntityId const e20 = events->getStoredEntityId(1);

    IdentitySnapshot const s_live = captureIdentitySnapshot(dm);
    CHECK(ledger.recordSnapshot(s_live).empty());
    CHECK(ledger.wasEverSeen(e10));
    CHECK(ledger.wasEverSeen(e20));
    CHECK_FALSE(ledger.isTombstoned(e10));
    CHECK(ledger.everSeenCount() == 5);

    REQUIRE(events->deleteByEntityIdsWithReceipt({e10}, NotifyObservers::No).removed_count == 1);
    IdentitySnapshot const s_after_del = captureIdentitySnapshot(dm);
    CHECK(ledger.recordSnapshot(s_after_del).empty());
    CHECK(ledger.isTombstoned(e10));
    CHECK_FALSE(ledger.isTombstoned(e20));
    CHECK(ledger.tombstonedCount() == 1);

    // Re-adding an event at t = 10 must mint a brand-new EntityId rather than resurrecting e10
    events->addEvent(ClockTicks{10});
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

TEST_CASE("ShadowOracle - 1000-element multi-container snapshot + diff completes under 0.2 ms budget",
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
        ClockTicks const ct{i};
        pts->addAtTime(ct, Point2D<float>{static_cast<float>(i), 1.0f}, NotifyObservers::No);
        lines->addAtTime(ct, sampleLine(static_cast<float>(i)), NotifyObservers::No);
        masks->addAtTime(ct, sampleMask(static_cast<std::uint32_t>(i + 1)), NotifyObservers::No);
        events->addEvent(ct);
        intervals->addEvent(ClockTicksInterval{ClockTicks{i * 3}, ClockTicks{i * 3 + 1}});
    }

    IdentitySnapshot const s_before = captureIdentitySnapshot(dm);
    events->addEvent(ClockTicks{1200});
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

TEST_CASE("ContainerIdentity - Embedding, zero-registry construction, preview reuse, and outliving DataManager safety",
          "[entity][container_identity]") {
    commands::CommandGuard const command_guard;

    SECTION("Zero-registry default construction, copy non-aliasing, move transfer, and CoW views") {
        DataManager dm;
        std::vector<int> time_ticks(128);
        std::ranges::iota(time_ticks, 0);
        dm.setTime(TimeKey("time"), std::make_shared<TimeFrame>(std::move(time_ticks)), /*overwrite=*/true);
        EntityRegistry const * reg = dm.getEntityRegistry();
        REQUIRE(reg != nullptr);

        auto pts_builder = PointData::builder();
        pts_builder.append(TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f});
        dm.setData("pts", std::move(pts_builder).build(), TimeKey("time"));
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
        auto const default_tf = dm.getTime(TimeKey("time"));
        REQUIRE(default_tf != nullptr);
        events->addEvent(ClockTicks{2});
        intervals->addEvent(ClockTicksInterval{ClockTicks{3}, ClockTicks{5}});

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
        MediaData const def_med;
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
        auto const range_pts = PointData::createView(pts, ClockTicks{0}, ClockTicks{10})->materialize();
        DigitalEventSeries copied_ev(*events);
        DigitalIntervalSeries copied_iv(*intervals);
        TensorData copied_ten(*tensor_src);
        TimeFrame const copied_tf(*default_tf);// NOLINT(performance-unnecessary-copy-initialization)
        copied_ev.addEvent(ClockTicks{99});
        copied_iv.addEvent(ClockTicksInterval{ClockTicks{90}, ClockTicks{95}});
        copied_ten.setColumnNames({"c0", "c1"});
        CHECK_FALSE(range_pts->containerId().isValid());
        CHECK_FALSE(copied_ev.containerId().isValid());
        CHECK_FALSE(copied_iv.containerId().isValid());
        CHECK_FALSE(copied_ten.containerId().isValid());
        CHECK_FALSE(copied_tf.containerId().isValid());
        CHECK(range_pts->version() == 1U);
        CHECK(copied_ev.version() == 2U);
        CHECK(copied_iv.version() == 2U);
        CHECK(copied_ten.version() == 2U);
        CHECK(copied_tf.version() == 1U);

        // CoW views remain unbound with 0 EntityRegistry locks
        auto const ev_view = DigitalEventSeries::createView(events, ClockTicks{0}, ClockTicks{10});
        auto const iv_view = DigitalIntervalSeries::createView(intervals, ClockTicks{0}, ClockTicks{10});
        auto const ana_view = AnalogTimeSeries::createView(analog_src, ClockTicks{0}, ClockTicks{1});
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

        EntityId const p0 = pts->addAtTime(ClockTicks{3}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        EntityId const l0 = lines->addAtTime(ClockTicks{4}, sampleLine(2.0f), NotifyObservers::No);
        EntityId const m0 = masks->addAtTime(ClockTicks{5}, sampleMask(3U), NotifyObservers::No);
        events->addEvent(ClockTicks{6});
        EntityId const e0 = events->getStoredEntityId(0);
        intervals->addEvent(ClockTicksInterval{ClockTicks{7}, ClockTicks{9}});
        EntityId const iv0 = intervals->getStoredEntityId(0);
        EntityId const t0 = Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("cam"), TimeFrameIndex{10});
        auto const t_seq = Neuralyzer::Entity::ensureTimeEntityIds(dm, TimeKey("cam"), TimeFrameIndex{20}, TimeFrameIndex{22});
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
        ragged_analog->addAtTime(
                ClockTicks{1}, std::vector<float>{1.5f, 2.5f}, NotifyObservers::No);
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
        auto ev_view = DigitalEventSeries::createView(events, ClockTicks{0}, ClockTicks{20});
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
            ephemeral_dm.setTime(
                    TimeKey("time"),
                    std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3}),
                    /*overwrite=*/true);
            ephemeral_dm.setData<PointData>("pts", TimeKey("time"));
            outliving_pts = ephemeral_dm.getData<PointData>("pts");
            (void) outliving_pts->addAtTime(
                    ClockTicks{1}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);

            outliving_preview = std::make_shared<TensorData>(
                    TensorData::createOrdinal2D({5.0f, 6.0f}, 1, 2, {"a", "b"}));
            (void) outliving_preview->bindDetachedPreview(ephemeral_dm.getEntityRegistryShared());
        }// ephemeral_dm and its EntityRegistry are destroyed here!

        // Post-destruction mutations and RAII teardown degrade cleanly without dangling pointers
        EntityId const post_dm_id = outliving_pts->addAtTime(
                ClockTicks{2}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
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
                    ClockTicks{0}, Point2D<float>{9.0f, 9.0f}, NotifyObservers::No);
            CHECK(live_id.isValid());
        }// stack_reg destroyed here -> m_stack_token cleared!

        EntityId const post_stack_id = outliving_stack_pts.addAtTime(
                ClockTicks{1}, Point2D<float>{8.0f, 8.0f}, NotifyObservers::No);
        CHECK(post_stack_id == EntityId{0});
    }
}

TEST_CASE("DataManager - EntityId-primary lookup, IPayloadProvider, ContainerOrigin, and Three Write Modes",
          "[entity][oracle_v2][write_modes]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::ContractTargetScope;
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

    commands::CommandGuard const command_guard;
    DataManager dm;
    EntityRegistry * reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);

    std::vector<int> cam_ticks(64);
    std::ranges::iota(cam_ticks, 0);
    REQUIRE(dm.setTime(
            TimeKey("cam_clk"),
            std::make_shared<TimeFrame>(cam_ticks),
            /*overwrite=*/false,
            ContainerOrigin::LoadedFromFile));
    EntityId const cam_clock_id = dm.resolveTimeKey(TimeKey("cam_clk"));
    REQUIRE(cam_clock_id.isValid());
    CHECK(dm.hasTime(cam_clock_id));
    CHECK(dm.hasTime(TimeKey("cam_clk")));
    CHECK(dm.getTime(cam_clock_id) == dm.getTime(TimeKey("cam_clk")));
    CHECK(reg->containerOrigin(cam_clock_id) == ContainerOrigin::LoadedFromFile);

    // Register a TimeEntity on cam_clk so clock rename also tests TimeEntity dynamic owner resolution
    EntityId const cam_te_5 = Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("cam_clk"), TimeFrameIndex{5});
    REQUIRE(cam_te_5.isValid());

    TombstoneLedger ledger;

    SECTION("Mode 1 (NewContainer), EntityId accessors, and zero-drift container/clock rename via EntityRegistry") {
        auto pb = PointData::builder();
        pb.append(TimeFrameIndex{2}, Point2D<float>{1.0f, 2.0f});
        pb.append(TimeFrameIndex{2}, Point2D<float>{3.0f, 4.0f});
        pb.append(TimeFrameIndex{7}, Point2D<float>{5.0f, 6.0f});
        auto pts = std::move(pb).build();

        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        ContainerWriteResult const w1 = dm.writeData(
                "whisker_pts",
                pts,
                TimeKey("cam_clk"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::LoadedFromFile});
        REQUIRE(w1.ok());
        REQUIRE(w1.container_id == pts->containerId());
        CHECK(w1.version == pts->version());
        CHECK(w1.version == reg->editVersion(w1.container_id));
        CHECK(reg->containerOrigin(w1.container_id) == ContainerOrigin::LoadedFromFile);

        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        auto r_mint = verifyLiveContractTransition(
                dm,
                IdentityContract::PureMint,
                ContractTargetScope::forTarget("whisker_pts", "writeData(NewContainer)"),
                s0,
                s1,
                ledger);
        INFO(r_mint.formatReport());
        REQUIRE(r_mint.ok());

        // Mode 1 on an already-populated key refuses collision without mutating existing container
        auto colliding_pb = PointData::builder();
        colliding_pb.append(TimeFrameIndex{9}, Point2D<float>{9.0f, 9.0f});
        auto colliding_pts = std::move(colliding_pb).build();
        ContainerWriteResult const w_collide = dm.writeData(
                "whisker_pts",
                colliding_pts,
                TimeKey("cam_clk"),
                ContainerWriteOptions{.mode = ContainerWriteMode::NewContainer});
        CHECK(w_collide.status == ContainerWriteStatus::KeyAlreadyExists);
        CHECK(w_collide.container_id == w1.container_id);
        CHECK(dm.getData<PointData>("whisker_pts") == pts);

        // Direct O(1) EntityId lookup APIs
        CHECK(dm.hasData(w1.container_id));
        CHECK(dm.hasData("whisker_pts"));
        CHECK(dm.resolveDataKey("whisker_pts") == w1.container_id);
        CHECK(dm.getData<PointData>(w1.container_id) == pts);
        CHECK(dm.getType(w1.container_id) == DM_DataType::Points);
        CHECK(dm.getClockId(w1.container_id) == cam_clock_id);
        CHECK(dm.getTimeKey(w1.container_id) == TimeKey("cam_clk"));
        auto const pt_cids = dm.getContainerIds<PointData>();
        REQUIRE(pt_cids.size() == 1U);
        CHECK(pt_cids[0] == w1.container_id);

        // Put one point in an EntityGroupManager group before renaming
        GroupId const gid = dm.getEntityGroupManager()->createGroup("tracked_pts");
        EntityId const first_pt_id = (*pts->elementsView().begin()).id();
        dm.getEntityGroupManager()->addEntityToGroup(gid, first_pt_id);

        // Rename container directly in EntityRegistry -> DataManager updates immediately with zero drift
        IdentitySnapshot const s_pre_rename = captureIdentitySnapshot(dm);
        REQUIRE(reg->renameContainer(w1.container_id, "whisker_pts_renamed"));
        IdentitySnapshot const s_post_rename = captureIdentitySnapshot(dm);

        auto r_rename = verifyLiveContractTransition(
                dm,
                IdentityContract::IdentityInvariant,
                ContractTargetScope::forContainerRename("whisker_pts", "whisker_pts_renamed"),
                s_pre_rename,
                s_post_rename,
                ledger);
        INFO(r_rename.formatReport());
        REQUIRE(r_rename.ok());

        CHECK_FALSE(dm.hasData("whisker_pts"));
        CHECK(dm.getData<PointData>("whisker_pts") == nullptr);
        CHECK(dm.hasData("whisker_pts_renamed"));
        CHECK(dm.getData<PointData>("whisker_pts_renamed") == pts);
        CHECK(dm.getData<PointData>(w1.container_id) == pts);
        CHECK(dm.getKeys<PointData>() == std::vector<std::string>{"whisker_pts_renamed"});

        // Rename clock directly in EntityRegistry -> DataManager & TimeEntity owner resolve immediately
        REQUIRE(reg->renameContainer(cam_clock_id, "cam_clk_v2"));
        IdentitySnapshot const s_post_clk_rename = captureIdentitySnapshot(dm);
        auto r_clk_rename = verifyLiveContractTransition(
                dm,
                IdentityContract::IdentityInvariant,
                ContractTargetScope::forClockRename("cam_clk", "cam_clk_v2"),
                s_post_rename,
                s_post_clk_rename,
                ledger);
        INFO(r_clk_rename.formatReport());
        REQUIRE(r_clk_rename.ok());

        CHECK_FALSE(dm.hasTime(TimeKey("cam_clk")));
        CHECK(dm.hasTime(TimeKey("cam_clk_v2")));
        CHECK(dm.getTimeKey(w1.container_id) == TimeKey("cam_clk_v2"));
        CHECK(dm.getTimeKey("whisker_pts_renamed") == TimeKey("cam_clk_v2"));
        auto const resolved_te = Neuralyzer::Entity::resolveTimeEntity(dm, cam_te_5);
        REQUIRE(resolved_te.has_value());
        CHECK(resolved_te->first == TimeKey("cam_clk_v2"));
        CHECK(resolved_te->second == TimeFrameIndex{5});

        // Delete by EntityId
        REQUIRE(dm.deleteData(w1.container_id));
        IdentitySnapshot const s_post_del = captureIdentitySnapshot(dm);
        ContractTargetScope del_scope =
                ContractTargetScope::forTarget("whisker_pts_renamed", "deleteData(EntityId)");
        del_scope.allow_primary_container_removal = true;
        auto r_del = verifyLiveContractTransition(
                dm,
                IdentityContract::MonotonicTombstone,
                del_scope,
                s_post_clk_rename,
                s_post_del,
                ledger);
        INFO(r_del.formatReport());
        REQUIRE(r_del.ok());
        CHECK_FALSE(dm.hasData(w1.container_id));
    }

    SECTION("Mode 2 (InPlaceRevision), ManualInMemory protection, BitmaskSurvivor1To1 drops, IPayloadProvider, and Mode 3") {
        // 1. Unbacked ManualInMemory container is protected from accidental destructive Mode 2 overwrite
        auto mem_analog = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0f, 2.0f, 3.0f},
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
        dm.setData("raw_mem_analog", mem_analog, TimeKey("cam_clk"));
        EntityId const mem_cid = mem_analog->containerId();
        REQUIRE(mem_cid.isValid());
        CHECK(reg->containerOrigin(mem_cid) == ContainerOrigin::ManualInMemory);

        auto filtered_analog = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{0.5f, 1.5f, 2.5f},
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
        ContainerWriteResult const blocked_rev = dm.reviseDataInPlace(
                mem_cid,
                filtered_analog,
                ContainerWriteOptions{.mode = ContainerWriteMode::InPlaceRevision});
        CHECK(blocked_rev.status == ContainerWriteStatus::ProtectedManualOrigin);
        CHECK(dm.getData<AnalogTimeSeries>(mem_cid) == mem_analog);
        CHECK(mem_analog->version() == 1U);

        // Explicit opt-in allows ManualInMemory destructive revision and preserves historical v=1 in OverlayPayloadProvider
        OverlayPayloadProvider overlay(&dm);
        auto const v1_snapshot_payload = dm.getPayload(VersionedEntityId{.id = mem_cid, .version = 1U});
        REQUIRE(v1_snapshot_payload.has_value());
        overlay.putPayload(VersionedEntityId{.id = mem_cid, .version = 1U}, *v1_snapshot_payload);

        ContainerWriteResult const allowed_rev = dm.reviseDataInPlace(
                mem_cid,
                filtered_analog,
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::InPlaceRevision,
                        .allow_destructive_manual_overwrite = true});
        REQUIRE(allowed_rev.ok());
        CHECK(allowed_rev.container_id == mem_cid);
        CHECK(allowed_rev.version == 2U);
        CHECK(filtered_analog->containerId() == mem_cid);
        CHECK(filtered_analog->version() == 2U);
        // Gap 5: An opted-in destructive revision of an unbacked ManualInMemory container remains ManualInMemory
        CHECK(reg->containerOrigin(mem_cid) == ContainerOrigin::ManualInMemory);

        // DataManager IPayloadProvider checks exact version match
        CHECK_FALSE(dm.getPayload(VersionedEntityId{.id = mem_cid, .version = 1U}).has_value());
        REQUIRE(dm.getPayload(VersionedEntityId{.id = mem_cid, .version = 2U}).has_value());
        REQUIRE(dm.getLatestPayload(mem_cid).has_value());

        // OverlayPayloadProvider serves both historical v=1 and live v=2 + clocks with 0 EntityRegistry locks
        auto const locks_before_ov = reg->mutexLockCount();
        auto const ov_v1 = overlay.getPayload(VersionedEntityId{.id = mem_cid, .version = 1U});
        auto const ov_v2 = overlay.getPayload(VersionedEntityId{.id = mem_cid, .version = 2U});
        auto const ov_clk = overlay.getClock(cam_clock_id);
        CHECK(reg->mutexLockCount() == locks_before_ov);
        REQUIRE(ov_v1.has_value());
        REQUIRE(ov_v2.has_value());
        CHECK(std::get<std::shared_ptr<AnalogTimeSeries>>(*ov_v1) == mem_analog);
        CHECK(std::get<std::shared_ptr<AnalogTimeSeries>>(*ov_v2) == filtered_analog);
        CHECK(ov_clk == dm.getTime(cam_clock_id));

        // 2. DiskBackedAnchor discrete container: Mode 2 1:1 revision + filtered surviving_source_indices revision
        auto disk_lb = LineData::builder();
        disk_lb.append(TimeFrameIndex{4}, sampleLine(1.0f));
        disk_lb.append(TimeFrameIndex{4}, sampleLine(2.0f));
        disk_lb.append(TimeFrameIndex{4}, sampleLine(3.0f));
        disk_lb.append(TimeFrameIndex{9}, sampleLine(4.0f));
        auto disk_lines = std::move(disk_lb).build();

        ContainerWriteResult const w_lines = dm.writeData(
                "whisker_lines",
                disk_lines,
                TimeKey("cam_clk"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::LoadedFromFile});
        REQUIRE(w_lines.ok());
        EntityId const lines_cid = w_lines.container_id;

        std::vector<EntityId> orig_line_ids;
        for (auto const elem: disk_lines->elementsView()) {
            orig_line_ids.push_back(elem.id());
        }
        REQUIRE(orig_line_ids.size() == 4U);

        GroupId const line_gid = dm.getEntityGroupManager()->createGroup("curated_whiskers");
        for (EntityId const lid: orig_line_ids) {
            dm.getEntityGroupManager()->addEntityToGroup(line_gid, lid);
        }

        // Mode 2a: 1:1 Affine1To1 smoothed revision (all 4 lines survive at identical timestamps)
        IdentitySnapshot const s_lines_v1 = captureIdentitySnapshot(dm);
        auto smoothed_lb = LineData::builder();
        smoothed_lb.append(TimeFrameIndex{4}, sampleLine(10.0f));
        smoothed_lb.append(TimeFrameIndex{4}, sampleLine(20.0f));
        smoothed_lb.append(TimeFrameIndex{4}, sampleLine(30.0f));
        smoothed_lb.append(TimeFrameIndex{9}, sampleLine(40.0f));
        auto smoothed_lines = std::move(smoothed_lb).build();

        ContainerWriteResult const rev_1to1 = dm.reviseDataInPlace(lines_cid, smoothed_lines);
        REQUIRE(rev_1to1.ok());
        CHECK(rev_1to1.version == w_lines.version + 1U);
        CHECK(smoothed_lines->version() == rev_1to1.version);
        // Revising a LoadedFromFile container in place transitions its current origin to Derived
        CHECK(reg->containerOrigin(lines_cid) == ContainerOrigin::Derived);
        IdentitySnapshot const s_lines_v2 = captureIdentitySnapshot(dm);

        ContractTargetScope rev1_scope =
                ContractTargetScope::forTarget("whisker_lines", "reviseDataInPlace(1:1)");
        rev1_scope.require_version_increment = true;
        rev1_scope.check_registry_local_index = true;
        auto r_rev1 = verifyLiveContractTransition(
                dm,
                IdentityContract::InPlaceValueMutation,
                rev1_scope,
                s_lines_v1,
                s_lines_v2,
                ledger);
        INFO(r_rev1.formatReport());
        REQUIRE(r_rev1.ok());

        // Mode 2b: Filtered surviving_source_indices revision dropping index 0 & index 2 at t=4
        // (index 1 at t=4 shifts from local_index=1 -> local_index=0 cleanly without tuple collision!)
        auto decimated_lb = LineData::builder();
        decimated_lb.append(TimeFrameIndex{4}, sampleLine(200.0f));
        decimated_lb.append(TimeFrameIndex{9}, sampleLine(400.0f));
        auto decimated_lines = std::move(decimated_lb).build();
        std::vector<std::size_t> const survivors{1U, 3U};

        ContainerWriteResult const rev_filtered = dm.writeData(
                "whisker_lines",
                decimated_lines,
                TimeKey("cam_clk"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::InPlaceRevision,
                        .surviving_source_indices = survivors});
        REQUIRE(rev_filtered.ok());
        CHECK(rev_filtered.container_id == lines_cid);
        CHECK(rev_filtered.version == rev_1to1.version + 1U);

        IdentitySnapshot const s_lines_v3 = captureIdentitySnapshot(dm);
        ContractTargetScope rev2_scope =
                ContractTargetScope::forTarget("whisker_lines", "reviseDataInPlace(BitmaskSurvivor1To1)");
        rev2_scope.check_registry_local_index = true;
        auto r_rev2 = verifyLiveContractTransition(
                dm,
                IdentityContract::MonotonicTombstone,
                rev2_scope,
                s_lines_v2,
                s_lines_v3,
                ledger);
        INFO(r_rev2.formatReport());
        REQUIRE(r_rev2.ok());

        // Survivors kept their exact EntityIds and live group memberships; dropped elements are tombstoned in O(1)
        std::vector<EntityId> v3_ids;
        for (auto const elem: decimated_lines->elementsView()) {
            v3_ids.push_back(elem.id());
        }
        REQUIRE(v3_ids == std::vector<EntityId>{orig_line_ids[1], orig_line_ids[3]});
        CHECK_FALSE(reg->isAlive(orig_line_ids[0]));
        CHECK_FALSE(reg->isAlive(orig_line_ids[2]));
        CHECK(reg->isAlive(orig_line_ids[1]));
        CHECK(reg->isAlive(orig_line_ids[3]));
        CHECK(dm.getEntityGroupManager()->isEntityInGroup(line_gid, orig_line_ids[1]));
        CHECK(dm.getEntityGroupManager()->isEntityInGroup(line_gid, orig_line_ids[3]));

        // Mode 3: WholesaleReplacement tombstones old ContainerEntity + elements and mints fresh ContainerEntity
        auto replacement_lb = LineData::builder();
        replacement_lb.append(TimeFrameIndex{12}, sampleLine(999.0f));
        auto replacement_lines = std::move(replacement_lb).build();
        ContainerWriteResult const w_mode3 = dm.writeData(
                "whisker_lines",
                replacement_lines,
                TimeKey("cam_clk"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::WholesaleReplacement,
                        .origin = ContainerOrigin::Synthesized});
        REQUIRE(w_mode3.ok());
        CHECK(w_mode3.container_id != lines_cid);
        CHECK(w_mode3.version == replacement_lines->version());
        CHECK(w_mode3.version == reg->editVersion(w_mode3.container_id));
        CHECK_FALSE(reg->isAlive(lines_cid));
        CHECK(reg->containerOrigin(w_mode3.container_id) == ContainerOrigin::Synthesized);

        IdentitySnapshot const s_lines_mode3 = captureIdentitySnapshot(dm);
        auto r_mode3 = verifyLiveContractTransition(
                dm,
                IdentityContract::DerivedTransformMapping,
                ContractTargetScope::forDerived("whisker_lines", {}, "writeData(WholesaleReplacement)"),
                s_lines_v3,
                s_lines_mode3,
                ledger);
        INFO(r_mode3.formatReport());
        REQUIRE(r_mode3.ok());

        auto const history = reg->historicalContainersForKey("whisker_lines");
        CHECK(history == std::vector<EntityId>{lines_cid, w_mode3.container_id});
    }
}

TEST_CASE("DataManager - Randomized ShadowOracle multi-step write/revise/rename/delete/promote fuzzer",
          "[entity][oracle_v2][write_modes][fuzz]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::captureIdentitySnapshotInto;
    using Neuralyzer::Entity::OracleV2::ContractTargetScope;
    using Neuralyzer::Entity::OracleV2::ContractVerificationReport;
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

    commands::CommandGuard const command_guard;

    for (std::uint32_t seed = 1U; seed <= 8U; ++seed) {
        std::mt19937 rng(0x52200000U + seed);
        DataManager dm;
        EntityRegistry * reg = dm.getEntityRegistry();
        std::shared_ptr<EntityRegistry> const reg_shared = dm.getEntityRegistryShared();
        REQUIRE(reg != nullptr);

        std::vector<int> aux_ticks(128);
        std::ranges::iota(aux_ticks, 0);
        std::string current_aux_clock = "aux_clk_0";
        REQUIRE(dm.setTime(
                TimeKey(current_aux_clock),
                std::make_shared<TimeFrame>(aux_ticks),
                /*overwrite=*/false,
                ContainerOrigin::LoadedFromFile));
        EntityId const aux_clock_id = dm.resolveTimeKey(TimeKey(current_aux_clock));
        REQUIRE(aux_clock_id.isValid());
        (void) Neuralyzer::Entity::ensureTimeEntityIds(dm, TimeKey(current_aux_clock), TimeFrameIndex{0}, TimeFrameIndex{7});

        GroupId const fuzz_group = dm.getEntityGroupManager()->createGroup("fuzz_tracked");

        std::vector<EntityId> live_cids;
        std::size_t key_serial = 0U;
        std::size_t clock_serial = 1U;

        auto make_random_container = [&](DM_DataType dt, std::size_t count) -> DataTypeVariant {
            switch (dt) {
                case DM_DataType::Points: {
                    auto pb = PointData::builder();
                    for (std::size_t i = 0U; i < count; ++i) {
                        TimeFrameIndex const t{static_cast<std::int64_t>((i / 2U) * 3U + (rng() % 2U))};
                        pb.append(
                                t,
                                Point2D<float>{static_cast<float>(i), static_cast<float>(rng() % 50U)});
                    }
                    return std::move(pb).build();
                }
                case DM_DataType::DigitalEvent: {
                    std::vector<TimeFrameIndex> event_times;
                    event_times.reserve(count);
                    std::int64_t cur_t = 1;
                    for (std::size_t i = 0U; i < count; ++i) {
                        cur_t += static_cast<std::int64_t>(1U + (rng() % 3U));
                        event_times.emplace_back(cur_t);
                    }
                    return std::make_shared<DigitalEventSeries>(std::move(event_times));
                }
                case DM_DataType::DigitalInterval: {
                    std::vector<TimeFrameInterval> intervals;
                    intervals.reserve(count);
                    std::int64_t cur_t = 1;
                    for (std::size_t i = 0U; i < count; ++i) {
                        cur_t += static_cast<std::int64_t>(4U + (rng() % 3U));
                        intervals.push_back(TimeFrameInterval{TimeFrameIndex{cur_t}, TimeFrameIndex{cur_t + 2}});
                    }
                    return std::make_shared<DigitalIntervalSeries>(std::move(intervals));
                }
                case DM_DataType::Analog: {
                    std::vector<float> vals(count);
                    std::vector<TimeFrameIndex> times(count, TimeFrameIndex{0});
                    for (std::size_t i = 0U; i < count; ++i) {
                        vals[i] = static_cast<float>(rng() % 100U) * 0.25f;
                        times[i] = TimeFrameIndex{static_cast<std::int64_t>(i)};
                    }
                    return std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));
                }
                default: {
                    std::size_t const rows = std::max<std::size_t>(1U, count);
                    std::vector<float> const flat(rows * 2U, 1.0f);
                    return std::make_shared<TensorData>(
                            TensorData::createOrdinal2D(flat, rows, 2U, {"f0", "f1"}));
                }
            }
        };

        auto enroll_some_in_group = [&](EntityId cid) {
            if (auto const pts = dm.getData<PointData>(cid)) {
                for (auto const elem: pts->elementsView()) {
                    if ((rng() & 1U) != 0U) {
                        dm.getEntityGroupManager()->addEntityToGroup(fuzz_group, elem.id());
                    }
                }
            } else if (auto const ev = dm.getData<DigitalEventSeries>(cid)) {
                for (std::size_t i = 0U; i < ev->size(); ++i) {
                    if ((rng() & 1U) != 0U) {
                        dm.getEntityGroupManager()->addEntityToGroup(fuzz_group, ev->getStoredEntityId(i));
                    }
                }
            } else if (auto const iv = dm.getData<DigitalIntervalSeries>(cid)) {
                for (std::size_t i = 0U; i < iv->size(); ++i) {
                    if ((rng() & 1U) != 0U) {
                        dm.getEntityGroupManager()->addEntityToGroup(fuzz_group, iv->getStoredEntityId(i));
                    }
                }
            }
        };

        constexpr std::array<DM_DataType, 5> kTypes{
                DM_DataType::Points,
                DM_DataType::DigitalEvent,
                DM_DataType::DigitalInterval,
                DM_DataType::Analog,
                DM_DataType::Tensor};
        constexpr std::array<ContainerOrigin, 3> kOrigins{
                ContainerOrigin::ManualInMemory,
                ContainerOrigin::LoadedFromFile,
                ContainerOrigin::Synthesized};

        TombstoneLedger ledger;
        IdentitySnapshot s_before;
        IdentitySnapshot s_after;
        captureIdentitySnapshotInto(dm, s_before);

        for (std::size_t step = 0U; step < 80U; ++step) {
            auto op = static_cast<std::uint32_t>(rng() % 8U);
            if (live_cids.empty() && op >= 2U && op != 6U) {
                op = static_cast<std::uint32_t>(rng() % 2U);
            }

            IdentityContract contract = IdentityContract::IdentityInvariant;
            ContractTargetScope scope = ContractTargetScope::readOnly("noop");

            if (op == 0U || op == 1U) {
                // Mode 1 NewContainer (op == 1 promotes a pre-bound detached preview container!)
                DM_DataType const dt = kTypes[rng() % kTypes.size()];
                std::size_t const cnt = 2U + (rng() % 6U);
                DataTypeVariant payload = make_random_container(dt, cnt);

                if (op == 1U) {
                    std::visit(
                            [&](auto & ptr) {
                                (void) ptr->bindDetachedPreview(reg_shared);
                            },
                            payload);
                    // Capture snapshot AFTER detached preview slot exists so promotion is audited directly!
                    captureIdentitySnapshotInto(dm, s_before);
                }

                std::string const new_key = "c_" + std::to_string(++key_serial);
                TimeKey const tk((rng() & 1U) != 0U ? current_aux_clock : std::string("time"));
                ContainerOrigin const origin = kOrigins[rng() % kOrigins.size()];

                ContainerWriteResult const res = dm.writeData(
                        new_key,
                        std::move(payload),
                        tk,
                        ContainerWriteOptions{
                                .mode = ContainerWriteMode::NewContainer,
                                .origin = origin});
                REQUIRE(res.ok());
                live_cids.push_back(res.container_id);

                captureIdentitySnapshotInto(dm, s_after);
                contract = IdentityContract::PureMint;
                scope = ContractTargetScope::forTarget(
                        new_key,
                        op == 1U ? "PromoteDetachedPreview->NewContainer" : "writeData(NewContainer)");
                ContractVerificationReport const rep =
                        verifyLiveContractTransition(dm, contract, scope, s_before, s_after, ledger);
                INFO("seed=" << seed << " step=" << step << " " << rep.formatReport());
                REQUIRE(rep.ok());

                enroll_some_in_group(res.container_id);
                captureIdentitySnapshotInto(dm, s_before);
                continue;
            }

            if (op == 2U) {
                // Mode 2 1:1 InPlaceRevision
                EntityId const cid = live_cids[rng() % live_cids.size()];
                std::string const key = reg->containerName(cid);
                DM_DataType const dt = dm.getType(cid);
                bool const was_manual_origin =
                        (reg->containerOrigin(cid) == ContainerOrigin::ManualInMemory);

                DataTypeVariant next_payload;
                if (dt == DM_DataType::Points) {
                    auto const cur = dm.getData<PointData>(cid);
                    auto pb = PointData::builder();
                    for (auto const elem: cur->elementsView()) {
                        pb.append(
                                elem.time(),
                                Point2D<float>{elem.data().x + 1.0f, elem.data().y + 1.0f});
                    }
                    next_payload = std::move(pb).build();
                } else if (dt == DM_DataType::DigitalEvent) {
                    auto const cur = dm.getData<DigitalEventSeries>(cid);
                    std::vector<TimeFrameIndex> times;
                    times.reserve(cur->size());
                    for (std::size_t i = 0U; i < cur->size(); ++i) {
                        times.push_back(cur->getStoredEvent(i));
                    }
                    next_payload = std::make_shared<DigitalEventSeries>(std::move(times));
                } else if (dt == DM_DataType::DigitalInterval) {
                    auto const cur = dm.getData<DigitalIntervalSeries>(cid);
                    std::vector<TimeFrameInterval> ivs;
                    ivs.reserve(cur->size());
                    for (std::size_t i = 0U; i < cur->size(); ++i) {
                        ivs.push_back(cur->getStoredInterval(i));
                    }
                    next_payload = std::make_shared<DigitalIntervalSeries>(std::move(ivs));
                } else {
                    std::size_t const cur_n =
                            (dt == DM_DataType::Analog)
                                    ? dm.getData<AnalogTimeSeries>(cid)->getNumSamples()
                                    : dm.getData<TensorData>(cid)->numRows();
                    next_payload = make_random_container(dt, cur_n);
                }

                if (was_manual_origin && (rng() & 1U) == 0U) {
                    // Verify protection blocks unopted ManualInMemory overwrite with zero side effects
                    ContainerWriteResult const blocked = dm.reviseDataInPlace(
                            cid,
                            std::move(next_payload),
                            ContainerWriteOptions{.mode = ContainerWriteMode::InPlaceRevision});
                    REQUIRE(blocked.status == ContainerWriteStatus::ProtectedManualOrigin);
                    contract = IdentityContract::IdentityInvariant;
                    scope = ContractTargetScope::readOnly("ProtectedManualOriginNoOp");
                } else {
                    ContainerWriteResult const ok_rev = dm.reviseDataInPlace(
                            cid,
                            std::move(next_payload),
                            ContainerWriteOptions{
                                    .mode = ContainerWriteMode::InPlaceRevision,
                                    .allow_destructive_manual_overwrite = true});
                    REQUIRE(ok_rev.ok());
                    contract = IdentityContract::InPlaceValueMutation;
                    scope = ContractTargetScope::forTarget(key, "reviseDataInPlace(1:1)");
                    scope.require_version_increment = true;
                    scope.check_registry_local_index = true;
                }
            } else if (op == 3U) {
                // Mode 2 Filtered surviving_source_indices revision on discrete container (or Mode 3 fallback)
                EntityId const cid = live_cids[rng() % live_cids.size()];
                std::string const key = reg->containerName(cid);
                DM_DataType const dt = dm.getType(cid);

                if (dt == DM_DataType::Points || dt == DM_DataType::DigitalEvent ||
                    dt == DM_DataType::DigitalInterval) {
                    std::vector<std::size_t> survivors;
                    DataTypeVariant filtered_payload;
                    if (dt == DM_DataType::Points) {
                        auto const cur = dm.getData<PointData>(cid);
                        auto pb = PointData::builder();
                        std::size_t idx = 0U;
                        for (auto const elem: cur->elementsView()) {
                            if ((rng() % 3U) != 0U) {
                                survivors.push_back(idx);
                                pb.append(elem.time(), elem.data());
                            }
                            ++idx;
                        }
                        filtered_payload = std::move(pb).build();
                    } else if (dt == DM_DataType::DigitalEvent) {
                        auto const cur = dm.getData<DigitalEventSeries>(cid);
                        std::vector<TimeFrameIndex> times;
                        times.reserve(cur->size());
                        for (std::size_t i = 0U; i < cur->size(); ++i) {
                            if ((rng() % 3U) != 0U) {
                                survivors.push_back(i);
                                times.push_back(cur->getStoredEvent(i));
                            }
                        }
                        filtered_payload = std::make_shared<DigitalEventSeries>(std::move(times));
                    } else {
                        auto const cur = dm.getData<DigitalIntervalSeries>(cid);
                        std::vector<TimeFrameInterval> ivs;
                        ivs.reserve(cur->size());
                        for (std::size_t i = 0U; i < cur->size(); ++i) {
                            if ((rng() % 3U) != 0U) {
                                survivors.push_back(i);
                                ivs.push_back(cur->getStoredInterval(i));
                            }
                        }
                        filtered_payload = std::make_shared<DigitalIntervalSeries>(std::move(ivs));
                    }

                    ContainerWriteResult const rev = dm.reviseDataInPlace(
                            cid,
                            std::move(filtered_payload),
                            ContainerWriteOptions{
                                    .mode = ContainerWriteMode::InPlaceRevision,
                                    .surviving_source_indices = survivors,
                                    .allow_destructive_manual_overwrite = true});
                    REQUIRE(rev.ok());
                    contract = IdentityContract::MonotonicTombstone;
                    scope = ContractTargetScope::forTarget(key, "reviseDataInPlace(survivors)");
                    scope.check_registry_local_index = true;
                } else {
                    contract = IdentityContract::IdentityInvariant;
                    scope = ContractTargetScope::readOnly("SkipNonDiscreteFilter");
                }
            } else if (op == 4U) {
                // Mode 3 WholesaleReplacement on an existing key
                std::size_t const slot_idx = rng() % live_cids.size();
                EntityId const old_cid = live_cids[slot_idx];
                std::string const key = reg->containerName(old_cid);
                TimeKey const tk = dm.getTimeKey(old_cid);
                DM_DataType const next_dt = kTypes[rng() % kTypes.size()];

                ContainerWriteResult const rep_res = dm.writeData(
                        key,
                        make_random_container(next_dt, 2U + (rng() % 5U)),
                        tk,
                        ContainerWriteOptions{
                                .mode = ContainerWriteMode::WholesaleReplacement,
                                .origin = kOrigins[rng() % kOrigins.size()]});
                REQUIRE(rep_res.ok());
                REQUIRE(rep_res.container_id != old_cid);
                live_cids[slot_idx] = rep_res.container_id;

                contract = IdentityContract::DerivedTransformMapping;
                scope = ContractTargetScope::forDerived(key, {}, "writeData(WholesaleReplacement)");
            } else if (op == 5U) {
                // Rename hosted container in EntityRegistry
                EntityId const cid = live_cids[rng() % live_cids.size()];
                std::string const old_key = reg->containerName(cid);
                std::string const new_key = "renamed_c_" + std::to_string(++key_serial);
                REQUIRE(reg->renameContainer(cid, new_key));
                contract = IdentityContract::IdentityInvariant;
                scope = ContractTargetScope::forContainerRename(old_key, new_key);
            } else if (op == 6U) {
                // Rename secondary TimeFrame clock in EntityRegistry
                std::string const old_clk = current_aux_clock;
                std::string const new_clk = "aux_clk_" + std::to_string(clock_serial++);
                REQUIRE(reg->renameContainer(aux_clock_id, new_clk));
                current_aux_clock = new_clk;
                contract = IdentityContract::IdentityInvariant;
                scope = ContractTargetScope::forClockRename(old_clk, new_clk);
            } else {
                // Delete hosted container by EntityId
                std::size_t const slot_idx = rng() % live_cids.size();
                EntityId const victim_cid = live_cids[slot_idx];
                std::string const victim_key = reg->containerName(victim_cid);
                REQUIRE(dm.deleteData(victim_cid));
                live_cids.erase(live_cids.begin() + static_cast<std::ptrdiff_t>(slot_idx));
                contract = IdentityContract::MonotonicTombstone;
                scope = ContractTargetScope::forTarget(victim_key, "deleteData(EntityId)");
                scope.allow_primary_container_removal = true;
            }

            captureIdentitySnapshotInto(dm, s_after);
            ContractVerificationReport const rep =
                    verifyLiveContractTransition(dm, contract, scope, s_before, s_after, ledger);
            INFO("seed=" << seed << " step=" << step << " op=" << op << " " << rep.formatReport());
            REQUIRE(rep.ok());
            std::swap(s_before, s_after);
        }
    }
}

TEST_CASE("IdentityCommands - Randomized ShadowOracle identity command and LIFO undo fuzzer",
          "[entity][oracle_v2][identity_commands][fuzz]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::captureIdentitySnapshotInto;
    using Neuralyzer::Entity::OracleV2::ContractTargetScope;
    using Neuralyzer::Entity::OracleV2::ContractVerificationReport;
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

    commands::register_core_commands();
    auto & cmd_reg = commands::CommandRegistry::instance();

    struct UndoEntry {
        std::unique_ptr<commands::ICommand> cmd;
        IdentityContract undo_contract;
        ContractTargetScope undo_scope;
    };

    for (std::uint32_t seed = 1U; seed <= 8U; ++seed) {
        std::mt19937 rng(0x52300000U + seed);
        auto dm_ptr = std::make_shared<DataManager>();
        DataManager & dm = *dm_ptr;
        EntityRegistry const * reg = dm.getEntityRegistry();
        REQUIRE(reg != nullptr);

        commands::CommandContext ctx;
        ctx.data_manager = dm_ptr;

        // Replace default empty "time" with a populated 1000 Hz clock and add a secondary 100 Hz clock
        // so cross-clock MoveByEntityIds(convert_clock=true) exercises non-trivial timestamp conversion.
        std::vector<int> fast_ticks(200);
        for (int i = 0; i < 200; ++i) {
            fast_ticks[static_cast<std::size_t>(i)] = i;
        }
        std::vector<int> slow_ticks(40);
        for (int i = 0; i < 40; ++i) {
            slow_ticks[static_cast<std::size_t>(i)] = i * 5;
        }
        REQUIRE(dm.setTime(
                TimeKey("time"),
                std::make_shared<TimeFrame>(fast_ticks),
                /*overwrite=*/true,
                ContainerOrigin::LoadedFromFile));
        REQUIRE(dm.setTime(
                TimeKey("aux_clk_0"),
                std::make_shared<TimeFrame>(slow_ticks),
                /*overwrite=*/false,
                ContainerOrigin::LoadedFromFile));
        EntityId const primary_clock_id = dm.resolveTimeKey(TimeKey("time"));
        EntityId const aux_clock_id = dm.resolveTimeKey(TimeKey("aux_clk_0"));
        REQUIRE(primary_clock_id.isValid());
        REQUIRE(aux_clock_id.isValid());
        (void) Neuralyzer::Entity::ensureTimeEntityIds(
                dm, TimeKey("aux_clk_0"), TimeFrameIndex{0}, TimeFrameIndex{5});

        GroupId const group_a = dm.getEntityGroupManager()->createGroup("fuzz_grp_a");
        GroupId const group_b = dm.getEntityGroupManager()->createGroup("fuzz_grp_b");

        // Seed pairs of discrete containers (Points, Lines, DigitalEvents, DigitalIntervals) + Analog
        {
            commands::CommandGuard const guard;

            auto pts_0_b = PointData::builder();
            auto pts_1_b = PointData::builder();
            for (int i = 0; i < 6; ++i) {
                pts_0_b.append(
                        TimeFrameIndex{i * 7 + 1},
                        Point2D<float>{static_cast<float>(i), static_cast<float>(i * 2)});
            }
            for (int i = 0; i < 3; ++i) {
                pts_1_b.append(
                        TimeFrameIndex{i * 3 + 2},
                        Point2D<float>{10.0f + static_cast<float>(i), 5.0f});
            }
            dm.setData("pts_0", std::move(pts_0_b).build(), TimeKey("time"));
            dm.setData("pts_1", std::move(pts_1_b).build(), TimeKey("aux_clk_0"));

            auto lines_0_b = LineData::builder();
            auto lines_1 = std::make_shared<LineData>();
            for (int i = 0; i < 5; ++i) {
                lines_0_b.append(
                        TimeFrameIndex{i * 6 + 2},
                        sampleLine(static_cast<float>(i)));
            }
            dm.setData("lines_0", std::move(lines_0_b).build(), TimeKey("time"));
            dm.setData("lines_1", lines_1, TimeKey("time"));

            std::vector<TimeFrameIndex> ev0_times;
            ev0_times.reserve(6U);
            for (int i = 0; i < 6; ++i) {
                ev0_times.emplace_back(i * 11 + 3);
            }
            auto ev_0 = std::make_shared<DigitalEventSeries>(std::move(ev0_times));
            auto ev_1 = std::make_shared<DigitalEventSeries>(
                    std::vector<TimeFrameIndex>{TimeFrameIndex{1}});
            dm.setData("ev_0", ev_0, TimeKey("time"));
            dm.setData("ev_1", ev_1, TimeKey("aux_clk_0"));

            std::vector<TimeFrameInterval> iv0_intervals;
            iv0_intervals.reserve(4U);
            for (int i = 0; i < 4; ++i) {
                iv0_intervals.push_back(
                        TimeFrameInterval{TimeFrameIndex{i * 10 + 1}, TimeFrameIndex{i * 10 + 4}});
            }
            auto iv_0 = std::make_shared<DigitalIntervalSeries>(std::move(iv0_intervals));
            dm.setData("iv_0", iv_0, TimeKey("time"));

            dm.setData(
                    "analog_0",
                    std::make_shared<AnalogTimeSeries>(
                            std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f},
                            std::vector<TimeFrameIndex>{
                                    TimeFrameIndex{0},
                                    TimeFrameIndex{1},
                                    TimeFrameIndex{2},
                                    TimeFrameIndex{3}}),
                    TimeKey("time"));

            for (auto const e: dm.getData<PointData>("pts_0")->elementsView()) {
                dm.getEntityGroupManager()->addEntityToGroup(
                        ((e.id().id & 1ULL) != 0ULL) ? group_a : group_b, e.id());
            }
            for (auto const e: dm.getData<LineData>("lines_0")->elementsView()) {
                dm.getEntityGroupManager()->addEntityToGroup(group_a, e.id());
            }
            auto const seeded_ev0 = dm.getData<DigitalEventSeries>("ev_0");
            for (std::size_t i = 0U; i < seeded_ev0->size(); ++i) {
                dm.getEntityGroupManager()->addEntityToGroup(
                        group_b, seeded_ev0->getStoredEntityId(i));
            }
            auto const seeded_iv0 = dm.getData<DigitalIntervalSeries>("iv_0");
            for (std::size_t i = 0U; i < seeded_iv0->size(); ++i) {
                dm.getEntityGroupManager()->addEntityToGroup(
                        group_a, seeded_iv0->getStoredEntityId(i));
            }
        }

        auto collect_live_elements = [&](EntityId cid) -> std::vector<EntityId> {
            std::vector<EntityId> out;
            if (auto const pts = dm.getData<PointData>(cid)) {
                for (auto const e: pts->elementsView()) {
                    out.push_back(e.id());
                }
            } else if (auto const lines = dm.getData<LineData>(cid)) {
                for (auto const e: lines->elementsView()) {
                    out.push_back(e.id());
                }
            } else if (auto const masks = dm.getData<MaskData>(cid)) {
                for (auto const e: masks->elementsView()) {
                    out.push_back(e.id());
                }
            } else if (auto const ev = dm.getData<DigitalEventSeries>(cid)) {
                for (std::size_t i = 0U; i < ev->size(); ++i) {
                    out.push_back(ev->getStoredEntityId(i));
                }
            } else if (auto const iv = dm.getData<DigitalIntervalSeries>(cid)) {
                for (std::size_t i = 0U; i < iv->size(); ++i) {
                    out.push_back(iv->getStoredEntityId(i));
                }
            }
            return out;
        };

        auto to_raw_ids = [](std::vector<EntityId> const & ids) -> std::vector<std::uint64_t> {
            std::vector<std::uint64_t> raw;
            raw.reserve(ids.size());
            for (EntityId const id: ids) {
                raw.push_back(id.id);
            }
            return raw;
        };

        // Snapshot initial user container keys, clock assignments, and element counts to verify full stack drain!
        struct InitialContainerSummary {
            DM_DataType type;
            std::string time_key;
        };
        std::unordered_map<std::string, InitialContainerSummary> initial_summary;
        std::unordered_map<DM_DataType, std::size_t> initial_elements_by_type;
        for (EntityId const cid: dm.getAllContainerIds()) {
            std::string const k = reg->containerName(cid);
            DM_DataType const dt = dm.getType(cid);
            initial_summary.emplace(
                    k,
                    InitialContainerSummary{
                            .type = dt,
                            .time_key = dm.getTimeKey(cid).str()});
            initial_elements_by_type[dt] += collect_live_elements(cid).size();
        }

        TombstoneLedger ledger;
        IdentitySnapshot s_before;
        IdentitySnapshot s_after;
        captureIdentitySnapshotInto(dm, s_before);

        std::vector<UndoEntry> undo_stack;
        std::size_t rename_serial = 0U;
        std::size_t clock_serial = 1U;

        EntityId const default_media_cid = dm.resolveDataKey("media");
        auto non_media_containers = [&]() -> std::vector<EntityId> {
            std::vector<EntityId> out;
            for (EntityId const cid: dm.getAllContainerIds()) {
                if (cid != default_media_cid) {
                    out.push_back(cid);
                }
            }
            return out;
        };

        for (std::size_t step = 0U; step < 75U; ++step) {
            auto live_cids = non_media_containers();
            // Pop undo ~30% of the time (or whenever all non-media containers were deleted)
            bool const force_undo = live_cids.empty() && !undo_stack.empty();
            if (force_undo || (!undo_stack.empty() && (rng() % 10U) < 3U)) {
                UndoEntry top = std::move(undo_stack.back());
                undo_stack.pop_back();

                auto const undo_res = top.cmd->undo(ctx);
                INFO("seed=" << seed << " step=" << step << " undo(" << top.cmd->commandName()
                             << ") err=" << undo_res.error_message);
                REQUIRE(undo_res.success);

                captureIdentitySnapshotInto(dm, s_after);
                ContractVerificationReport const rep = verifyLiveContractTransition(
                        dm, top.undo_contract, top.undo_scope, s_before, s_after, ledger);
                INFO("seed=" << seed << " step=" << step << " undo(" << top.cmd->commandName()
                             << ") " << rep.formatReport());
                REQUIRE(rep.ok());
                std::swap(s_before, s_after);
                continue;
            }

            if (live_cids.empty()) {
                continue;
            }

            auto const op = static_cast<std::uint32_t>(rng() % 6U);
            std::unique_ptr<commands::ICommand> cmd;
            IdentityContract exec_contract = IdentityContract::IdentityInvariant;
            ContractTargetScope exec_scope = ContractTargetScope::readOnly("noop");
            IdentityContract undo_contract = IdentityContract::IdentityInvariant;
            ContractTargetScope undo_scope = ContractTargetScope::readOnly("noop_undo");

            if (op == 0U) {
                // RenameData
                EntityId const cid = live_cids[rng() % live_cids.size()];
                std::string const old_key = reg->containerName(cid);
                std::string const new_key = "ren_d_" + std::to_string(++rename_serial);
                std::string const json = rfl::json::write(
                        commands::RenameDataParams{.old_key = old_key, .new_key = new_key});
                cmd = cmd_reg.create("RenameData", json);
                exec_contract = IdentityContract::IdentityInvariant;
                exec_scope = ContractTargetScope::forContainerRename(old_key, new_key);
                undo_contract = IdentityContract::IdentityInvariant;
                undo_scope =
                        ContractTargetScope::forContainerRename(new_key, old_key, "Undo(RenameData)");
            } else if (op == 1U) {
                // RenameTimeFrame (pick either primary or aux clock)
                EntityId const clk_id = ((rng() & 1U) != 0U) ? aux_clock_id : primary_clock_id;
                std::string const old_tk = reg->containerName(clk_id);
                std::string const new_tk = "ren_clk_" + std::to_string(clock_serial++);
                std::string const json = rfl::json::write(commands::RenameTimeFrameParams{
                        .old_time_key = old_tk,
                        .new_time_key = new_tk});
                cmd = cmd_reg.create("RenameTimeFrame", json);
                exec_contract = IdentityContract::IdentityInvariant;
                exec_scope = ContractTargetScope::forClockRename(old_tk, new_tk);
                undo_contract = IdentityContract::IdentityInvariant;
                undo_scope =
                        ContractTargetScope::forClockRename(new_tk, old_tk, "Undo(RenameTimeFrame)");
            } else if (op == 2U) {
                // SetTimeFrame
                EntityId const cid = live_cids[rng() % live_cids.size()];
                std::string const data_key = reg->containerName(cid);
                std::string const prev_tk = dm.getTimeKey(cid).str();
                EntityId const next_clk_id =
                        ((rng() % 4U) == 0U)
                                ? dm.getClockId(cid)// occasional idempotent same-clock rebind!
                                : ((dm.getClockId(cid) == primary_clock_id) ? aux_clock_id
                                                                            : primary_clock_id);
                std::string const next_tk = reg->containerName(next_clk_id);
                std::string const json = rfl::json::write(
                        commands::SetTimeFrameParams{.data_key = data_key, .time_key = next_tk});
                cmd = cmd_reg.create("SetTimeFrame", json);
                exec_contract = IdentityContract::InPlaceValueMutation;
                exec_scope = ContractTargetScope::forClockRebind(data_key, next_tk);
                undo_contract = IdentityContract::InPlaceValueMutation;
                undo_scope =
                        ContractTargetScope::forClockRebind(data_key, prev_tk, "Undo(SetTimeFrame)");
            } else if (op == 3U && live_cids.size() >= 2U) {
                // DeleteData (keep at least 1 live container so moves/deletes stay active)
                EntityId const cid = live_cids[rng() % live_cids.size()];
                std::string const data_key = reg->containerName(cid);
                std::string const json =
                        rfl::json::write(commands::DeleteDataParams{.data_key = data_key});
                cmd = cmd_reg.create("DeleteData", json);
                exec_contract = IdentityContract::MonotonicTombstone;
                exec_scope = ContractTargetScope::forTarget(data_key, "DeleteData");
                exec_scope.allow_primary_container_removal = true;
                undo_contract = IdentityContract::PureMint;
                undo_scope = ContractTargetScope::forTarget(data_key, "Undo(DeleteData)");
                undo_scope.check_registry_local_index = true;
            } else if (op == 4U) {
                // MoveByEntityIds (same-type pair of Points, Lines, or DigitalEvents; same-clock or convert_clock=true)
                std::vector<std::pair<EntityId, EntityId>> pairs;
                for (std::size_t i = 0U; i < live_cids.size(); ++i) {
                    DM_DataType const dt = dm.getType(live_cids[i]);
                    if (dt != DM_DataType::Points && dt != DM_DataType::Line &&
                        dt != DM_DataType::Mask && dt != DM_DataType::DigitalEvent) {
                        continue;
                    }
                    for (std::size_t j = 0U; j < live_cids.size(); ++j) {
                        if (i != j && dm.getType(live_cids[j]) == dt) {
                            pairs.emplace_back(live_cids[i], live_cids[j]);
                        }
                    }
                }
                if (!pairs.empty()) {
                    auto const [src_cid, dst_cid] = pairs[rng() % pairs.size()];
                    std::string const src_key = reg->containerName(src_cid);
                    std::string const dst_key = reg->containerName(dst_cid);
                    auto const src_elems = collect_live_elements(src_cid);
                    bool const use_group = ((rng() % 3U) == 0U);
                    commands::MoveByEntityIdsParams move_params{
                            .source_key = src_key,
                            .destination_key = dst_key,
                            .convert_clock = true};
                    if (use_group) {
                        move_params.group_id = (((rng() & 1U) != 0U) ? group_a : group_b).id;
                    } else {
                        std::vector<EntityId> picked;
                        for (EntityId const eid: src_elems) {
                            if ((rng() & 1U) != 0U) {
                                picked.push_back(eid);
                            }
                        }
                        if (picked.empty() && !src_elems.empty()) {
                            picked.push_back(src_elems[rng() % src_elems.size()]);
                        }
                        move_params.entity_ids = to_raw_ids(picked);
                    }
                    std::string const json = rfl::json::write(move_params);
                    cmd = cmd_reg.create("MoveByEntityIds", json);
                    exec_contract = IdentityContract::PartitionTransfer;
                    exec_scope = ContractTargetScope::forTransfer(src_key, dst_key, "MoveByEntityIds");
                    exec_scope.check_registry_local_index = true;
                    undo_contract = IdentityContract::PartitionTransfer;
                    undo_scope = ContractTargetScope::forTransfer(
                            dst_key, src_key, "Undo(MoveByEntityIds)");
                    undo_scope.check_registry_local_index = true;
                }
            }

            if (!cmd) {
                // DeleteByEntityIds on any discrete container (or RenameData fallback if only Analog lives)
                std::vector<EntityId> discrete_cids;
                for (EntityId const cid: live_cids) {
                    DM_DataType const dt = dm.getType(cid);
                    if (dt == DM_DataType::Points || dt == DM_DataType::Line ||
                        dt == DM_DataType::Mask || dt == DM_DataType::DigitalEvent ||
                        dt == DM_DataType::DigitalInterval) {
                        discrete_cids.push_back(cid);
                    }
                }
                if (!discrete_cids.empty()) {
                    EntityId const cid = discrete_cids[rng() % discrete_cids.size()];
                    std::string const data_key = reg->containerName(cid);
                    auto const elems = collect_live_elements(cid);
                    bool const use_group = ((rng() % 3U) == 0U);
                    commands::DeleteByEntityIdsParams del_params{.data_key = data_key};
                    if (use_group) {
                        del_params.group_id = (((rng() & 1U) != 0U) ? group_a : group_b).id;
                    } else {
                        std::vector<EntityId> picked;
                        for (EntityId const eid: elems) {
                            if ((rng() % 3U) == 0U) {
                                picked.push_back(eid);
                            }
                        }
                        if (picked.empty() && !elems.empty()) {
                            picked.push_back(elems[rng() % elems.size()]);
                        }
                        del_params.entity_ids = to_raw_ids(picked);
                    }
                    std::string const json = rfl::json::write(del_params);
                    cmd = cmd_reg.create("DeleteByEntityIds", json);
                    exec_contract = IdentityContract::MonotonicTombstone;
                    exec_scope = ContractTargetScope::forTarget(data_key, "DeleteByEntityIds");
                    exec_scope.check_registry_local_index = true;
                    undo_contract = IdentityContract::PureMint;
                    undo_scope = ContractTargetScope::forTarget(data_key, "Undo(DeleteByEntityIds)");
                    undo_scope.check_registry_local_index = true;
                } else {
                    EntityId const cid = live_cids[rng() % live_cids.size()];
                    std::string const old_key = reg->containerName(cid);
                    std::string const new_key = "ren_d_" + std::to_string(++rename_serial);
                    std::string const json = rfl::json::write(
                            commands::RenameDataParams{.old_key = old_key, .new_key = new_key});
                    cmd = cmd_reg.create("RenameData", json);
                    exec_contract = IdentityContract::IdentityInvariant;
                    exec_scope = ContractTargetScope::forContainerRename(old_key, new_key);
                    undo_contract = IdentityContract::IdentityInvariant;
                    undo_scope =
                            ContractTargetScope::forContainerRename(new_key, old_key, "Undo(RenameData)");
                }
            }

            REQUIRE(cmd != nullptr);
            auto const exec_res = cmd->execute(ctx);
            INFO("seed=" << seed << " step=" << step << " exec(" << cmd->commandName()
                         << ") err=" << exec_res.error_message);
            REQUIRE(exec_res.success);

            captureIdentitySnapshotInto(dm, s_after);
            ContractVerificationReport const rep = verifyLiveContractTransition(
                    dm, exec_contract, exec_scope, s_before, s_after, ledger);
            INFO("seed=" << seed << " step=" << step << " exec(" << cmd->commandName() << ") "
                         << rep.formatReport());
            REQUIRE(rep.ok());
            std::swap(s_before, s_after);

            undo_stack.push_back(UndoEntry{
                    .cmd = std::move(cmd),
                    .undo_contract = undo_contract,
                    .undo_scope = std::move(undo_scope)});
        }

        // Drain the entire remaining LIFO undo stack and verify every reverse transition + full workspace restoration!
        while (!undo_stack.empty()) {
            UndoEntry top = std::move(undo_stack.back());
            undo_stack.pop_back();

            auto const undo_res = top.cmd->undo(ctx);
            INFO("seed=" << seed << " drain_undo(" << top.cmd->commandName()
                         << ") err=" << undo_res.error_message);
            REQUIRE(undo_res.success);

            captureIdentitySnapshotInto(dm, s_after);
            ContractVerificationReport const rep = verifyLiveContractTransition(
                    dm, top.undo_contract, top.undo_scope, s_before, s_after, ledger);
            INFO("seed=" << seed << " drain_undo(" << top.cmd->commandName() << ") "
                         << rep.formatReport());
            REQUIRE(rep.ok());
            std::swap(s_before, s_after);
        }

        CHECK(dm.hasTime(TimeKey("time")));
        CHECK(dm.hasTime(TimeKey("aux_clk_0")));
        REQUIRE(dm.getAllContainerIds().size() == initial_summary.size());
        std::unordered_map<DM_DataType, std::size_t> restored_elements_by_type;
        for (auto const & [orig_key, summary]: initial_summary) {
            INFO("Verifying restored container key: " << orig_key);
            EntityId const cid = dm.resolveDataKey(orig_key);
            REQUIRE(cid.isValid());
            CHECK(dm.getType(cid) == summary.type);
            CHECK(dm.getTimeKey(cid).str() == summary.time_key);
            restored_elements_by_type[summary.type] += collect_live_elements(cid).size();
        }
        // Under Law A1 (non-resurrection), Delete -> Undo(Delete) mints fresh EntityIds rather than
        // resurrecting tombstoned ones, so an older MoveByEntityIds sitting below a delete+undo cycle
        // leaves the re-minted element in place while conserving total elements per DM_DataType.
        CHECK(restored_elements_by_type == initial_elements_by_type);
    }
}

TEST_CASE("EntityGroupManager - DataManager cross-session logical group round-trip preserves entity invariants",
          "[entity][oracle_v2][group_roundtrip]") {
    commands::CommandGuard const guard;

    DataManager dm1;
    REQUIRE(dm1.setTime(TimeKey("cam_clk"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30})));

    auto pts1_b = PointData::builder();
    pts1_b.append(TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f});
    pts1_b.append(TimeFrameIndex{1}, Point2D<float>{3.0f, 4.0f});
    pts1_b.append(TimeFrameIndex{3}, Point2D<float>{5.0f, 6.0f});
    auto pts1 = std::move(pts1_b).build();
    dm1.setData("whisker_pts", pts1, TimeKey("cam_clk"));

    auto u1 = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{1}});
    auto u2 = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{2}});
    dm1.setData("unit_1", u1, TimeKey("cam_clk"));
    dm1.setData("unit_2", u2, TimeKey("cam_clk"));

    auto * gm1 = dm1.getEntityGroupManager();
    auto * reg1 = dm1.getEntityRegistry();
    REQUIRE(gm1 != nullptr);
    REQUIRE(reg1 != nullptr);

    ConditionFactorId const fid1 = gm1->createConditionFactor("Choice");
    GroupId const left1 = gm1->createFactorLevelGroup(fid1, "Lick_Left");
    GroupId const right1 = gm1->createFactorLevelGroup(fid1, "Lick_Right");
    EntityId const t_e1 = Neuralyzer::Entity::ensureTimeEntityId(dm1, TimeKey("cam_clk"), TimeFrameIndex{1});
    EntityId const t_e2 = Neuralyzer::Entity::ensureTimeEntityId(dm1, TimeKey("cam_clk"), TimeFrameIndex{2});
    REQUIRE(gm1->addEntityToGroup(left1, t_e1));
    REQUIRE(gm1->addEntityToGroup(right1, t_e2));
    // Reassigning t_e1 to Lick_Right bumps both group edit_versions in IdentitySnapshot
    REQUIRE(gm1->addEntityToGroup(right1, t_e1));

    GroupId const cohort1 = gm1->createContainerCohort("Probe_Units", DM_DataType::DigitalEvent);
    (void) gm1->addEntitiesToGroup(
            cohort1,
            std::vector<EntityId>{dm1.resolveDataKey("unit_1"), dm1.resolveDataKey("unit_2")});

    GroupId const pts_group1 = gm1->createGroup("Tagged_Points");
    std::vector<EntityId> s1_pt_ids;
    for (auto const e: dm1.getData<PointData>("whisker_pts")->elementsView()) {
        s1_pt_ids.push_back(e.id());
    }
    REQUIRE(s1_pt_ids.size() == 3U);
    (void) gm1->addEntitiesToGroup(pts_group1, std::vector<EntityId>{s1_pt_ids[1], s1_pt_ids[2]});

    IdentitySnapshot const snap1 = captureIdentitySnapshot(dm1);
    CHECK(snap1.groups_by_id.at(left1).edit_version == gm1->groupEditVersion(left1));
    CHECK(snap1.groups_by_id.at(right1).edit_version == gm1->groupEditVersion(right1));
    CHECK(snap1.groups_by_id.at(left1).edit_version > 1U);

    std::string const saved_groups_json = gm1->exportGroupsToJson(dm1);

    // Session 2: register containers in different order (and with only 2 of the 3 points on disk)
    DataManager dm2;
    REQUIRE(dm2.setTime(TimeKey("cam_clk"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30})));
    auto u2_s2 = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{2}});
    auto u1_s2 = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{1}});
    dm2.setData("unit_2", u2_s2, TimeKey("cam_clk"));
    dm2.setData("unit_1", u1_s2, TimeKey("cam_clk"));

    auto pts2_b = PointData::builder();
    pts2_b.append(TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f});
    pts2_b.append(TimeFrameIndex{1}, Point2D<float>{3.0f, 4.0f});
    auto pts2 = std::move(pts2_b).build();
    // Note: TimeFrameIndex{3} point intentionally absent on disk in Session 2!
    dm2.setData("whisker_pts", pts2, TimeKey("cam_clk"));

    GroupImportResult const imp = dm2.getEntityGroupManager()->importGroupsFromJson(
            dm2, saved_groups_json, /*clear_existing=*/true);
    INFO(imp.error_message);
    REQUIRE(imp.success);
    CHECK(imp.members_resolved == 5U);
    CHECK(imp.members_unresolved == 1U);

    // Critically: missing element at TimeFrameIndex{3} must NEVER create an orphan slot in EntityRegistry!
    auto const inv = Neuralyzer::Entity::validateEntityInvariants(dm2);
    if (!inv.ok()) {
        UNSCOPED_INFO(inv.violations.front());
    }
    REQUIRE(inv.ok());
}

TEST_CASE("TensorData - RowType::EntityId foreign keys are never tombstoned or rebound on mutate, overwrite, or DeleteData",
          "[entity][oracle_v2][tensor_entity_id]") {
    auto dm = std::make_shared<DataManager>();
    REQUIRE(dm->setTime(TimeKey("cam_clk"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30})));

    // 1. Seed real discrete elements (two whiskers at the same frame!) and two spike-unit ContainerEntities
    auto lines_b = LineData::builder();
    lines_b.append(
            TimeFrameIndex{1},
            Line2D{std::vector<float>{1.0f, 2.0f}, std::vector<float>{3.0f, 4.0f}});
    lines_b.append(
            TimeFrameIndex{1},
            Line2D{std::vector<float>{5.0f, 6.0f}, std::vector<float>{7.0f, 8.0f}});
    auto lines = std::move(lines_b).build();
    dm->setData("whisker_lines", lines, TimeKey("cam_clk"));

    auto unit_a = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{1}});
    dm->setData("unit_a", unit_a, TimeKey("cam_clk"));

    std::vector<EntityId> fk_ids;
    for (auto const elem: dm->getData<LineData>("whisker_lines")->elementsView()) {
        fk_ids.push_back(elem.id());
    }
    EntityId const lines_cid = dm->resolveDataKey("whisker_lines");
    EntityId const unit_a_cid = dm->resolveDataKey("unit_a");
    fk_ids.push_back(unit_a_cid);
    REQUIRE(fk_ids.size() == 3U);

    // 2. Register a TensorData whose RowDescriptor references those live discrete & ContainerEntity foreign keys
    auto feat_tensor = std::make_shared<TensorData>(TensorData::createFromEntityIds(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f},
            3U,
            2U,
            fk_ids,
            dm->getTime(TimeKey("cam_clk")),
            {"curvature", "rate"}));
    dm->setData("fk_features", feat_tensor, TimeKey("cam_clk"));
    EntityId const tensor_cid = dm->resolveDataKey("fk_features");
    REQUIRE(tensor_cid.isValid());

    EntityRegistry const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);

    auto verify_foreign_keys_untouched = [&]() {
        CHECK(reg->isAlive(fk_ids[0]));
        CHECK(reg->isAlive(fk_ids[1]));
        CHECK(reg->isAlive(unit_a_cid));
        CHECK(reg->ownerContainer(fk_ids[0]) == lines_cid);
        CHECK(reg->ownerContainer(fk_ids[1]) == lines_cid);
        auto const inv = Neuralyzer::Entity::validateEntityInvariants(*dm);
        if (!inv.ok()) {
            UNSCOPED_INFO(inv.violations.front());
        }
        REQUIRE(inv.ok());
    };
    verify_foreign_keys_untouched();

    // 3. Mutate rows via appendRow / insertRow, then overwrite via setData (resetting tensor to Ordinal)
    std::array<float, 2> const extra_row{9.0f, 10.0f};
    feat_tensor->appendRow(extra_row, lines_cid);
    feat_tensor->insertRow(0U, extra_row, fk_ids[0]);
    verify_foreign_keys_untouched();

    // Re-overwrite "fk_features" with a brand-new RowType::EntityId tensor via dm->setData (WholesaleReplacement)
    auto replacement_tensor = std::make_shared<TensorData>(TensorData::createFromEntityIds(
            {10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f},
            3U,
            2U,
            fk_ids,
            dm->getTime(TimeKey("cam_clk")),
            {"pc1", "pc2"}));
    dm->setData("fk_features", replacement_tensor, TimeKey("cam_clk"));
    verify_foreign_keys_untouched();

    // 4. RenameData and DeleteData (+ Undo) on the RowType::EntityId tensor via Commands
    commands::CommandContext ctx;
    ctx.data_manager = dm;

    commands::RenameData rename_cmd(commands::RenameDataParams{
            .old_key = "fk_features",
            .new_key = "fk_features_renamed"});
    REQUIRE(rename_cmd.execute(ctx).success);
    verify_foreign_keys_untouched();

    commands::DeleteData del_cmd(commands::DeleteDataParams{.data_key = "fk_features_renamed"});
    REQUIRE(del_cmd.execute(ctx).success);
    CHECK_FALSE(dm->resolveDataKey("fk_features_renamed").isValid());
    verify_foreign_keys_untouched();

    REQUIRE(del_cmd.undo(ctx).success);
    auto restored = dm->getData<TensorData>("fk_features_renamed");
    REQUIRE(restored != nullptr);
    CHECK(restored->rowType() == RowType::EntityId);
    CHECK(restored->rows().entityIds()[0] == fk_ids[0]);
    CHECK(restored->rows().entityIds()[2] == unit_a_cid);
    verify_foreign_keys_untouched();
}

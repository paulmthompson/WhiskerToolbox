/**
 * @file test_entity_registry.cpp
 * @brief Unit tests for EntityRegistry v2 flat EntitySlot arena, ContainerMeta catalog,
 *        tombstoning, ownership rebinding, edit_version tracking, and memory footprint.
 */

#include <catch2/catch_test_macros.hpp>

#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

TEST_CASE("EntityRegistry - Basic ID generation", "[entityregistry][basic]") {
    EntityRegistry registry;

    TimeFrameIndex const time_index(100);
    EntityId id1 = registry.ensureId("data1", EntityKind::PointEntity, time_index, 0);
    EntityId id2 = registry.ensureId("data2", EntityKind::LineEntity, time_index, 1);

    REQUIRE(id1 != id2);
    REQUIRE(id1 == EntityId(1));// First ID should be 1 (0 is reserved as sentinel value)
    REQUIRE(id2 == EntityId(2));// Second ID should be 2
}

TEST_CASE("EntityRegistry - Deterministic ID generation", "[entityregistry][deterministic]") {
    EntityRegistry registry;

    TimeFrameIndex const time_index(500);

    // Request same entity multiple times
    EntityId id1 = registry.ensureId("test_data", EntityKind::PointEntity, time_index, 5);
    EntityId id2 = registry.ensureId("test_data", EntityKind::PointEntity, time_index, 5);
    EntityId id3 = registry.ensureId("test_data", EntityKind::PointEntity, time_index, 5);

    REQUIRE(id1 == id2);
    REQUIRE(id2 == id3);
    REQUIRE(id1 == id3);
}

TEST_CASE("EntityRegistry - Different parameters generate different IDs", "[entityregistry][unique]") {
    EntityRegistry registry;

    TimeFrameIndex const time_index(200);

    EntityId id1 = registry.ensureId("data1", EntityKind::PointEntity, time_index, 0);
    EntityId id2 = registry.ensureId("data2", EntityKind::PointEntity, time_index, 0);         // Different data_key
    EntityId id3 = registry.ensureId("data1", EntityKind::LineEntity, time_index, 0);          // Different kind
    EntityId id4 = registry.ensureId("data1", EntityKind::PointEntity, TimeFrameIndex(201), 0);// Different time
    EntityId id5 = registry.ensureId("data1", EntityKind::PointEntity, time_index, 1);         // Different local_index

    REQUIRE(id1 != id2);
    REQUIRE(id1 != id3);
    REQUIRE(id1 != id4);
    REQUIRE(id1 != id5);
    REQUIRE(id2 != id3);
    REQUIRE(id2 != id4);
    REQUIRE(id2 != id5);
    REQUIRE(id3 != id4);
    REQUIRE(id3 != id5);
    REQUIRE(id4 != id5);
}

TEST_CASE("EntityRegistry - Entity lookup", "[entityregistry][lookup]") {
    EntityRegistry registry;

    TimeFrameIndex const time_index(750);
    EntityId const id = registry.ensureId("lookup_data", EntityKind::EventEntity, time_index, 3);

    auto const loc_opt = registry.findLiveStorageLocation(id);
    REQUIRE(loc_opt.has_value());
    REQUIRE(loc_opt->owner_key_id == registry.findInternedKeyId("lookup_data"));
    REQUIRE(registry.keyName(loc_opt->owner_key_id) == "lookup_data");
    REQUIRE(loc_opt->kind == EntityKind::EventEntity);
    REQUIRE(loc_opt->storage_frame_index == TimeFrameIndex{750});
    REQUIRE(loc_opt->local_index == 3);
}

TEST_CASE("EntityRegistry - rebindKey updates tuple lookup", "[entityregistry][rebind]") {
    EntityRegistry registry;

    TimeFrameIndex const start{100};
    EntityId const id = registry.ensureId("interval_data", EntityKind::IntervalEntity, start, 200);

    registry.rebindKey(id, TimeFrameIndex{100}, 250);

    auto const loc = registry.findLiveStorageLocation(id);
    REQUIRE(loc.has_value());
    REQUIRE(loc->storage_frame_index == TimeFrameIndex{100});
    REQUIRE(loc->local_index == 250);

    EntityId const same_id = registry.ensureId("interval_data", EntityKind::IntervalEntity, start, 250);
    REQUIRE(same_id == id);
}

TEST_CASE("EntityRegistry - Lookup non-existent entity", "[entityregistry][lookup][invalid]") {
    EntityRegistry const registry;

    // Try to lookup an ID that was never created
    REQUIRE_FALSE(registry.findLiveStorageLocation(EntityId(9999)).has_value());
    REQUIRE_FALSE(registry.getHistorical(EntityId(9999)).has_value());
}

TEST_CASE("EntityRegistry - Clear functionality", "[entityregistry][clear]") {
    EntityRegistry registry;

    TimeFrameIndex const time_index(300);
    EntityId const id1 = registry.ensureId("clear_test", EntityKind::IntervalEntity, time_index, 0);
    EntityId const id2 = registry.ensureId("clear_test2", EntityKind::PointEntity, time_index, 1);

    // Verify entities exist
    REQUIRE(registry.findLiveStorageLocation(id1).has_value());
    REQUIRE(registry.findLiveStorageLocation(id2).has_value());

    // Clear the registry
    registry.clear();

    // Verify entities no longer exist
    REQUIRE_FALSE(registry.findLiveStorageLocation(id1).has_value());
    REQUIRE_FALSE(registry.getHistorical(id1).has_value());
    REQUIRE_FALSE(registry.findLiveStorageLocation(id2).has_value());
    REQUIRE_FALSE(registry.getHistorical(id2).has_value());

    // Verify new IDs start from 1 again (0 is reserved as sentinel value)
    EntityId new_id = registry.ensureId("new_data", EntityKind::PointEntity, time_index, 0);
    REQUIRE(new_id == EntityId(1));
}

TEST_CASE("EntityRegistry - Multiple entities with different time indices", "[entityregistry][multiple]") {
    EntityRegistry registry;

    std::vector<EntityId> ids;
    std::vector<TimeFrameIndex> times;

    // Create entities at different times
    for (int i = 0; i < 10; ++i) {
        TimeFrameIndex const time(static_cast<int64_t>(i * 100));
        times.push_back(time);
        EntityId const id = registry.ensureId("multi_data", EntityKind::PointEntity, time, i);
        ids.push_back(id);
    }

    // Verify all IDs are unique
    for (size_t i = 0; i < ids.size(); ++i) {
        for (size_t j = i + 1; j < ids.size(); ++j) {
            REQUIRE(ids[i] != ids[j]);
        }
    }

    // Verify all entities can be looked up correctly with zero allocations
    auto const multi_key_id = registry.findInternedKeyId("multi_data");
    REQUIRE(multi_key_id.has_value());
    for (size_t i = 0; i < ids.size(); ++i) {
        auto const loc_opt = registry.findLiveStorageLocation(ids[i]);
        REQUIRE(loc_opt.has_value());
        REQUIRE(loc_opt->owner_key_id == *multi_key_id);
        REQUIRE(loc_opt->kind == EntityKind::PointEntity);
        REQUIRE(loc_opt->storage_frame_index == times[i]);
        REQUIRE(std::cmp_equal(loc_opt->local_index, i));
    }
}

TEST_CASE("EntityRegistry - Large scale operations", "[entityregistry][scale]") {
    EntityRegistry registry;

    std::size_t const num_entities = 1000;
    std::vector<EntityId> ids;
    ids.reserve(num_entities);

    // Create many entities
    TimeFrameIndex const time_index(1000);
    for (std::size_t i = 0; i < num_entities; ++i) {
        std::string const data_key = "scale_data_" + std::to_string(i);
        EntityId const id = registry.ensureId(data_key, EntityKind::PointEntity, time_index, 0);
        ids.push_back(id);
    }

    // Verify all IDs are unique
    for (std::size_t i = 0; i < ids.size(); ++i) {
        for (std::size_t j = i + 1; j < ids.size(); ++j) {
            REQUIRE(ids[i] != ids[j]);
        }
    }

    // Verify all can be looked up
    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto const loc_opt = registry.findLiveStorageLocation(ids[i]);
        REQUIRE(loc_opt.has_value());
        REQUIRE(registry.keyName(loc_opt->owner_key_id) == "scale_data_" + std::to_string(i));
    }
}

TEST_CASE("EntityRegistry v2 - Tombstone non-resurrection, sentinel handling, and tombstone scrubbing",
          "[entityregistry][v2][tombstone]") {
    EntityRegistry registry;

    REQUIRE_FALSE(registry.findLiveStorageLocation(EntityId{0}).has_value());
    REQUIRE_FALSE(registry.getHistorical(EntityId{0}).has_value());
    REQUIRE_FALSE(registry.isAlive(EntityId{0}));
    REQUIRE(registry.editVersion(EntityId{0}) == 0U);
    REQUIRE_FALSE(registry.versionedId(EntityId{0}).isValid());
    REQUIRE(registry.slotCount() == 0U);

    EntityId const first = registry.ensureId("pts", EntityKind::PointEntity, TimeFrameIndex{42}, 0);
    REQUIRE(first == EntityId{1});
    REQUIRE(registry.isAlive(first));
    REQUIRE(registry.slotCount() == 1U);

    registry.markDeleted(first);
    REQUIRE_FALSE(registry.isAlive(first));
    REQUIRE_FALSE(registry.findLiveStorageLocation(first).has_value());

    // Zero-allocation historical record remains inspectable after tombstoning
    auto const hist_opt = registry.getHistorical(first);
    REQUIRE(hist_opt.has_value());
    HistoricalEntityRecord const & hist = hist_opt.value();
    CHECK_FALSE(hist.is_alive);
    CHECK(hist.current_owner_key_id == registry.findInternedKeyId("pts"));
    CHECK(hist.kind == EntityKind::PointEntity);
    CHECK(hist.storage_frame_index == TimeFrameIndex{42});
    CHECK(hist.local_index == 0);

    // Re-creating at the identical tuple mints a fresh ID and never resurrects `first`
    EntityId const recreated = registry.ensureId("pts", EntityKind::PointEntity, TimeFrameIndex{42}, 0);
    CHECK(recreated == EntityId{2});
    CHECK(registry.isAlive(recreated));
    CHECK_FALSE(registry.isAlive(first));

    // Churn 512 delete/re-create cycles on the same tuple to exercise open-addressed tombstone scrubbing
    EntityId prev = recreated;
    EntityId const bystander = registry.ensureId("pts", EntityKind::PointEntity, TimeFrameIndex{99}, 3);
    for (int cycle = 0; cycle < 512; ++cycle) {
        registry.markDeleted(prev);
        REQUIRE_FALSE(registry.isAlive(prev));
        EntityId const next = registry.ensureId("pts", EntityKind::PointEntity, TimeFrameIndex{42}, 0);
        REQUIRE(next.id > prev.id);
        REQUIRE(registry.isAlive(next));
        prev = next;
    }
    CHECK(registry.ensureId("pts", EntityKind::PointEntity, TimeFrameIndex{99}, 3) == bystander);
    CHECK(registry.isAlive(bystander));
}

TEST_CASE("EntityRegistry v2 - ContainerMeta catalog, clock namespace isolation, promotion, and O(1) rename",
          "[entityregistry][v2][containermeta]") {
    EntityRegistry registry;

    // Same string key "camera" in DataObject vs TimeFrame namespaces must not collide
    EntityId const cam_clock = registry.registerTimeFrame("camera");
    EntityId const cam_masks = registry.registerContainer("camera", DM_DataType::Mask, cam_clock);
    REQUIRE(cam_clock.isValid());
    REQUIRE(cam_masks.isValid());
    REQUIRE(cam_clock != cam_masks);
    CHECK(registry.findTimeFrameByKey("camera") == cam_clock);
    CHECK(registry.findContainerByKey("camera") == cam_masks);
    CHECK(registry.getSlotIfAlive(cam_clock).value().kind == EntityKind::TimeFrameEntity);
    CHECK(registry.getSlotIfAlive(cam_masks).value().kind == EntityKind::ContainerEntity);
    CHECK_FALSE(registry.findLiveStorageLocation(cam_clock).has_value());
    CHECK_FALSE(registry.findLiveStorageLocation(cam_masks).has_value());

    auto const masks_meta_opt = registry.containerMeta(cam_masks);
    REQUIRE(masks_meta_opt.has_value());
    ContainerMeta const & masks_meta = masks_meta_opt.value();
    CHECK(masks_meta.data_type == DM_DataType::Mask);
    CHECK(masks_meta.clock_entity_id == cam_clock);

    // Elements and TimeEntities route to their respective owning container/clock
    EntityId const m0 = registry.ensureId("camera", EntityKind::MaskEntity, TimeFrameIndex{10}, 0);
    EntityId const m1 = registry.ensureId("camera", EntityKind::MaskEntity, TimeFrameIndex{10}, 1);
    EntityId const t10 = registry.ensureId("camera", EntityKind::TimeEntity, TimeFrameIndex{10}, 0);
    CHECK(registry.ownerContainer(m0) == cam_masks);
    CHECK(registry.ownerContainer(m1) == cam_masks);
    CHECK(registry.ownerContainer(t10) == cam_clock);

    // Implicit key-only container promotes seamlessly when registerContainer is called later
    EntityId const p0 = registry.ensureId("implicit_pts", EntityKind::PointEntity, TimeFrameIndex{5}, 0);
    CHECK(registry.ownerContainer(p0) == EntityId{0});
    EntityId const pts_container = registry.registerContainer("implicit_pts", DM_DataType::Points, cam_clock);
    CHECK(registry.ownerContainer(p0) == pts_container);

    // Detached preview containers (empty key) get independent ContainerEntity IDs and promote in O(1)
    EntityId const detached_a = registry.registerContainer("", DM_DataType::Tensor);
    EntityId const detached_b = registry.registerContainer("", DM_DataType::Tensor);
    CHECK(detached_a != detached_b);
    CHECK(registry.findLiveOwnerKeyId(detached_a) == DataKeyId{0});
    CHECK(registry.containerName(detached_a).empty());

    registry.rebindContainerKey(detached_a, "psth_1");
    CHECK(registry.findContainerByKey("psth_1") == detached_a);
    CHECK(registry.containerName(detached_a) == "psth_1");
    CHECK(registry.editVersion(detached_a) == 1U);// Promote/rename does NOT advance edit_version

    // O(1) rename of a container updates all owned element owner_key_id without touching element slots
    registry.rebindContainerKey(cam_masks, "whisker_masks_renamed");
    CHECK(registry.findContainerByKey("camera") == EntityId{0});
    CHECK(registry.findContainerByKey("whisker_masks_renamed") == cam_masks);
    CHECK(registry.findTimeFrameByKey("camera") == cam_clock);// Clock named "camera" untouched!
    CHECK(registry.containerName(m0) == "whisker_masks_renamed");
    CHECK(registry.containerName(m1) == "whisker_masks_renamed");
    CHECK(registry.containerName(t10) == "camera");
    CHECK(registry.editVersion(cam_masks) == 1U);
    CHECK(registry.editVersion(m0) == 1U);

    // Idempotent ensureId under the new name resolves directly to m0 and m1
    CHECK(registry.ensureId("whisker_masks_renamed", EntityKind::MaskEntity, TimeFrameIndex{10}, 0) == m0);
    CHECK(registry.ensureId("whisker_masks_renamed", EntityKind::MaskEntity, TimeFrameIndex{10}, 1) == m1);

    // Old name "camera" is now free for a brand-new DataObject container
    EntityId const fresh_cam_lines = registry.registerContainer("camera", DM_DataType::Line, cam_clock);
    CHECK(fresh_cam_lines != cam_masks);
    EntityId const l0 = registry.ensureId("camera", EntityKind::MaskEntity, TimeFrameIndex{10}, 0);
    CHECK(l0 != m0);
}

TEST_CASE("EntityRegistry v2 - rebindOwnerAndIndex and edit_version tracking",
          "[entityregistry][v2][rebind][version]") {
    EntityRegistry registry;

    EntityId const src_c = registry.registerContainer("src", DM_DataType::Points);
    EntityId const dst_c = registry.registerContainer("dst", DM_DataType::Points);

    EntityId const dst_existing = registry.ensureId("dst", EntityKind::PointEntity, TimeFrameIndex{50}, 0);
    EntityId const src_moving = registry.ensureId("src", EntityKind::PointEntity, TimeFrameIndex{50}, 0);

    // Move src_moving onto occupied frame 50 in "dst" at local_index = 1 (string overload)
    registry.rebindOwnerAndIndex(src_moving, "dst", TimeFrameIndex{50}, 1);
    CHECK(registry.ownerContainer(src_moving) == dst_c);
    CHECK(registry.containerName(src_moving) == "dst");
    CHECK(registry.findLiveStorageLocation(src_moving).value().local_index == 1);
    CHECK(registry.ensureId("dst", EntityKind::PointEntity, TimeFrameIndex{50}, 0) == dst_existing);
    CHECK(registry.ensureId("dst", EntityKind::PointEntity, TimeFrameIndex{50}, 1) == src_moving);

    // Move back to src_c via ContainerEntity overload
    registry.rebindOwnerAndIndex(src_moving, src_c, TimeFrameIndex{50}, 0);
    CHECK(registry.ownerContainer(src_moving) == src_c);
    CHECK(registry.containerName(src_moving) == "src");
    CHECK(registry.findLiveStorageLocation(src_moving).value().local_index == 0);

    // editVersion / bumpVersion / bumpVersions
    CHECK(registry.editVersion(dst_existing) == 1U);
    CHECK(registry.versionedId(dst_existing) == VersionedEntityId{.id = dst_existing, .version = 1U});

    registry.bumpVersion(dst_existing);
    CHECK(registry.editVersion(dst_existing) == 2U);

    registry.markDeleted(src_moving);
    std::array<EntityId, 4> const batch{EntityId{0}, dst_existing, src_moving, EntityId{99999}};
    registry.bumpVersions(batch);
    CHECK(registry.editVersion(dst_existing) == 3U);
    CHECK(registry.editVersion(src_moving) == 1U);// Tombstoned slot preserves historical edit_version
}

TEST_CASE("EntityRegistry v2 - 200k-entity memory footprint stays within ~8 MB arena budget",
          "[entityregistry][v2][scale][memory]") {
    EntityRegistry registry;
    EntityId const mask_container =
            registry.registerContainer("whisker_masks_left_camera", DM_DataType::Mask);
    REQUIRE(mask_container == EntityId{1});

    constexpr int kNumEntities = 200'000;
    for (int i = 0; i < kNumEntities; ++i) {
        EntityId const id = registry.ensureId(
                "whisker_masks_left_camera",
                EntityKind::MaskEntity,
                TimeFrameIndex{i},
                0);
        REQUIRE(id == EntityId{static_cast<std::uint64_t>(i + 2)});
    }

    CHECK(registry.slotCount() == static_cast<std::size_t>(kNumEntities + 1));

    // Verify O(1) zero-allocation storage location and idempotent tuple lookup at boundaries
    EntityId const last_id{static_cast<std::uint64_t>(kNumEntities + 1)};
    auto const last_loc_opt = registry.findLiveStorageLocation(last_id);
    REQUIRE(last_loc_opt.has_value());
    ClockScopedStorageLocation const & last_loc = last_loc_opt.value();
    CHECK(last_loc.owner_container_id == mask_container);
    CHECK(last_loc.owner_key_id == registry.findInternedKeyId("whisker_masks_left_camera"));
    CHECK(last_loc.storage_frame_index == TimeFrameIndex{kNumEntities - 1});
    CHECK(last_loc.local_index == 0);
    CHECK(registry.ownerContainer(last_id) == mask_container);
    CHECK(registry.ensureId(
                  "whisker_masks_left_camera",
                  EntityKind::MaskEntity,
                  TimeFrameIndex{kNumEntities - 1},
                  0) == last_id);

    // Step 1.2 Exit Gate: 200k entities drop from >30 MB (400k hash nodes + 400k strings) to ~8 MB
    std::size_t const used_bytes = registry.memoryUsageBytes();
    INFO("EntityRegistry 200k memoryUsageBytes = " << used_bytes);
    CHECK(used_bytes <= 10ULL * 1024ULL * 1024ULL);
}

TEST_CASE("EntityRegistry v2 [Step 1.4] - 200k-mask batch registration acquires m_mutex once and allocates contiguous range",
          "[entityregistry][v2][batch][step1_4]") {
    EntityRegistry registry;
    EntityId const mask_container =
            registry.registerContainer("whisker_masks_left_camera", DM_DataType::Mask);
    REQUIRE(mask_container == EntityId{1});

    // Build 200,000 grouped timestamps (2 masks per frame across 100,000 frames)
    constexpr std::size_t kNumMasks = 200'000U;
    std::vector<TimeFrameIndex> grouped_times;
    grouped_times.reserve(kNumMasks);
    for (std::size_t frame = 0; frame < kNumMasks / 2U; ++frame) {
        TimeFrameIndex const tf{static_cast<std::int64_t>(frame * 10U)};
        grouped_times.push_back(tf);
        grouped_times.push_back(tf);
    }

    std::vector<EntityId> out_ids(kNumMasks, EntityId{0});
    std::uint64_t const locks_before = registry.mutexLockCount();
    registry.ensureIdsGroupedByTime(
            mask_container, EntityKind::MaskEntity, grouped_times, out_ids);
    std::uint64_t const locks_delta = registry.mutexLockCount() - locks_before;

    // Step 1.4 Exit Gate: 200,000-mask registration acquires m_mutex 1 time instead of 200,000 times
    REQUIRE(locks_delta == 1U);

    // Fresh container allocates exact contiguous [base_id, base_id + N) range
    for (std::size_t i = 0; i < kNumMasks; ++i) {
        if (out_ids[i] != EntityId{2U + i}) {
            FAIL_CHECK("Non-contiguous EntityId at index " << i);
            break;
        }
    }

    // Zero-string getSlot() returns exact 24-byte slot metadata
    auto const slot_second_at_frame0 = registry.getSlot(out_ids[1]);
    REQUIRE(slot_second_at_frame0.has_value());
    CHECK(slot_second_at_frame0.value().time_value == 0);
    CHECK(slot_second_at_frame0.value().local_index == 1);
    CHECK(slot_second_at_frame0.value().isAlive());
    CHECK(registry.containerMeta(mask_container).value().live_element_count == kNumMasks);

    // Repeating ensureIdsGroupedByTime on the already-populated container is 100% idempotent in 1 lock
    std::vector<EntityId> second_ids(kNumMasks, EntityId{0});
    std::uint64_t const locks_before_second = registry.mutexLockCount();
    registry.ensureIdsGroupedByTime(
            "whisker_masks_left_camera", EntityKind::MaskEntity, grouped_times, second_ids);
    REQUIRE(registry.mutexLockCount() - locks_before_second == 1U);
    CHECK(second_ids == out_ids);
    CHECK(registry.containerMeta(mask_container).value().live_element_count == kNumMasks);
}

TEST_CASE("EntityRegistry v2 [Step 1.4] - Batch ensureIds variants match single-element ensureId across fresh, tombstoned, non-monotonic, and duplicate inputs",
          "[entityregistry][v2][batch][equivalence]") {
    EntityRegistry reg_single;
    EntityRegistry reg_batch;

    EntityId const c_single = reg_single.registerContainer("pts", DM_DataType::Points);
    EntityId const c_batch = reg_batch.registerContainer("pts", DM_DataType::Points);
    REQUIRE(c_single == c_batch);

    // Empty batch acquires 0 mutex locks
    std::uint64_t const locks_empty_before = reg_batch.mutexLockCount();
    reg_batch.ensureIds("pts", EntityKind::PointEntity, {}, {}, {});
    reg_batch.ensureIdsGroupedByTime("pts", EntityKind::PointEntity, {}, {});
    reg_batch.ensureIdsAtTime("pts", EntityKind::PointEntity, TimeFrameIndex{0}, 0, {});
    reg_batch.ensureSequentialIds("clock", EntityKind::TimeEntity, TimeFrameIndex{0}, {});
    CHECK(reg_batch.mutexLockCount() == locks_empty_before);

    // 1. Fresh ensureIds (explicit times + local_indices)
    std::vector<TimeFrameIndex> const times_1{
            TimeFrameIndex{10}, TimeFrameIndex{10}, TimeFrameIndex{25}, TimeFrameIndex{40}};
    std::vector<int> const locals_1{0, 1, 0, 0};
    std::vector<EntityId> single_1(times_1.size());
    for (std::size_t i = 0; i < times_1.size(); ++i) {
        single_1[i] = reg_single.ensureId(c_single, EntityKind::PointEntity, times_1[i], locals_1[i]);
    }
    std::vector<EntityId> batch_1(times_1.size());
    reg_batch.ensureIds(c_batch, EntityKind::PointEntity, times_1, locals_1, batch_1);
    REQUIRE(batch_1 == single_1);

    // 2. Tombstone element 1, then run mixed non-monotonic + duplicate batch
    reg_single.markDeleted(single_1[1]);
    reg_batch.markDeleted(batch_1[1]);
    CHECK(reg_batch.containerMeta(c_batch).value().live_element_count == 3U);

    std::vector<TimeFrameIndex> const times_2{
            TimeFrameIndex{40},
            TimeFrameIndex{10},
            TimeFrameIndex{10},
            TimeFrameIndex{5},
            TimeFrameIndex{5}};
    std::vector<int> const locals_2{0, 1, 0, 0, 0};// non-monotonic + tombstoned (10,1) + duplicate (5,0)
    std::vector<EntityId> single_2(times_2.size());
    for (std::size_t i = 0; i < times_2.size(); ++i) {
        single_2[i] = reg_single.ensureId("pts", EntityKind::PointEntity, times_2[i], locals_2[i]);
    }
    std::vector<EntityId> batch_2(times_2.size());
    reg_batch.ensureIds("pts", EntityKind::PointEntity, times_2, locals_2, batch_2);
    REQUIRE(batch_2 == single_2);
    CHECK(batch_2[1] != batch_1[1]);// Tombstoned (10,1) was never resurrected
    CHECK(batch_2[3] == batch_2[4]);// Duplicate tuple within batch deduplicated identically

    // 3. ensureIdsAtTime equivalence on existing and fresh frames
    std::vector<EntityId> single_3(5);
    for (int i = 0; i < 5; ++i) {
        single_3[static_cast<std::size_t>(i)] =
                reg_single.ensureId(c_single, EntityKind::PointEntity, TimeFrameIndex{10}, i);
    }
    std::vector<EntityId> batch_3(5);
    reg_batch.ensureIdsAtTime(c_batch, EntityKind::PointEntity, TimeFrameIndex{10}, 0, batch_3);
    REQUIRE(batch_3 == single_3);

    // 4. Tombstoning all remaining live elements drops live_element_count to 0 and re-enables fresh fast path
    for (std::uint64_t raw = 1U; raw <= reg_batch.slotCount(); ++raw) {
        EntityId const id{raw};
        if (id != c_batch && reg_batch.isAlive(id)) {
            reg_single.markDeleted(id);
            reg_batch.markDeleted(id);
        }
    }
    REQUIRE(reg_batch.containerMeta(c_batch).value().live_element_count == 0U);

    std::vector<EntityId> single_4(8);
    for (int i = 0; i < 8; ++i) {
        single_4[static_cast<std::size_t>(i)] =
                reg_single.ensureId("pts", EntityKind::PointEntity, TimeFrameIndex{100 + i}, 0);
    }
    std::vector<EntityId> batch_4(8);
    reg_batch.ensureSequentialIds("pts", EntityKind::PointEntity, TimeFrameIndex{100}, batch_4);
    REQUIRE(batch_4 == single_4);
    for (std::size_t i = 1; i < batch_4.size(); ++i) {
        CHECK(batch_4[i].id == batch_4[i - 1U].id + 1U);
    }
}

TEST_CASE("EntityRegistry v2 - Authoritative renameContainer, collision guard, key history, and re-entrant catalogObservers",
          "[entityregistry][v2][naming][catalog]") {
    EntityRegistry registry;

    int catalog_fires = 0;
    std::string latest_observed_name;
    std::size_t latest_live_container_count = 0;

    // Observer callback re-enters EntityRegistry methods on the same thread (verifies m_mutex is released first)
    int const cb_id = registry.catalogObservers().addObserver([&]() {
        ++catalog_fires;
        auto const live = registry.liveContainers();
        latest_live_container_count = live.size();
        if (!live.empty()) {
            latest_observed_name = registry.containerName(live.back());
        }
    },
                                                              "CatalogReentrancyProbe");

    // 1. Register clocks and containers (each new catalog registration fires catalogObservers once)
    EntityId const cam_clock = registry.registerTimeFrame("camera");
    CHECK(catalog_fires == 1);
    EntityId const ephys_clock = registry.registerTimeFrame("ephys");
    CHECK(catalog_fires == 2);

    EntityId const masks_a = registry.registerContainer("masks", DM_DataType::Mask, cam_clock);
    CHECK(catalog_fires == 3);
    CHECK(latest_live_container_count == 1U);
    CHECK(latest_observed_name == "masks");

    EntityId const lines_b = registry.registerContainer("lines", DM_DataType::Line, cam_clock);
    CHECK(catalog_fires == 4);

    // Re-registering identical metadata on an already-live key is an idempotent no-op (0 fires)
    CHECK(registry.registerContainer("masks", DM_DataType::Mask, cam_clock) == masks_a);
    CHECK(catalog_fires == 4);

    // 2. Populate element entities; element operations NEVER fire catalogObservers or pollute liveContainers()
    EntityId const m_elem = registry.ensureId(masks_a, EntityKind::MaskEntity, TimeFrameIndex{7}, 0);
    std::vector<EntityId> bulk_elems(512);
    registry.ensureSequentialIds("masks", EntityKind::MaskEntity, TimeFrameIndex{100}, bulk_elems);
    registry.markDeleted(bulk_elems[0]);
    CHECK(catalog_fires == 4);
    CHECK(registry.containerName(masks_a) == "masks");
    CHECK(registry.containerName(m_elem) == "masks");
    CHECK(registry.containerName(cam_clock) == "camera");

    // Narrow catalog listing filters by DM_DataType without scanning element slots
    CHECK(registry.liveTimeFrames() == std::vector<EntityId>{cam_clock, ephys_clock});
    CHECK(registry.liveContainers() == std::vector<EntityId>{masks_a, lines_b});
    CHECK(registry.liveContainers(DM_DataType::Mask) == std::vector<EntityId>{masks_a});
    CHECK(registry.liveContainers(DM_DataType::Line) == std::vector<EntityId>{lines_b});
    CHECK(registry.liveContainers(DM_DataType::Tensor).empty());

    // 3. Collision rejection & invalid-target guards
    // Same-name rename is an idempotent success (0 observer fires)
    CHECK(registry.renameContainer(masks_a, "masks"));
    CHECK(catalog_fires == 4);

    // Colliding against another live ContainerEntity is rejected cleanly (0 observer fires)
    CHECK_FALSE(registry.renameContainer(masks_a, "lines"));
    CHECK(catalog_fires == 4);
    CHECK(registry.findContainerByKey("masks") == masks_a);
    CHECK(registry.findContainerByKey("lines") == lines_b);
    CHECK(registry.containerName(masks_a) == "masks");
    CHECK(registry.containerName(lines_b) == "lines");

    // Colliding against another live TimeFrameEntity in clock namespace is rejected
    CHECK_FALSE(registry.renameContainer(cam_clock, "ephys"));
    CHECK(catalog_fires == 4);

    // Cross-namespace isolation: ContainerEntity CAN take the name "camera" while TimeFrameEntity "camera" is live
    CHECK(registry.renameContainer(masks_a, "camera"));
    CHECK(catalog_fires == 5);
    CHECK(registry.findContainerByKey("camera") == masks_a);
    CHECK(registry.findTimeFrameByKey("camera") == cam_clock);
    CHECK(registry.containerName(m_elem) == "camera");

    // Colliding against an implicit key-only container with live elements is rejected;
    // once all implicit elements are tombstoned, the vacated key can be claimed
    EntityId const imp_elem = registry.ensureId("implicit_pts", EntityKind::PointEntity, TimeFrameIndex{1}, 0);
    CHECK_FALSE(registry.renameContainer(masks_a, "implicit_pts"));
    registry.markDeleted(imp_elem);
    CHECK(registry.renameContainer(masks_a, "implicit_pts"));
    CHECK(catalog_fires == 6);
    CHECK(registry.findContainerByKey("implicit_pts") == masks_a);

    // Reject non-container element IDs, unknown IDs, and sentinel 0
    CHECK_FALSE(registry.renameContainer(EntityId{0}, "bad"));
    CHECK_FALSE(registry.renameContainer(EntityId{999999}, "bad"));
    CHECK_FALSE(registry.renameContainer(m_elem, "bad"));

    // 4. Key history & lifecycle resolution (never existed vs renamed vs superseded vs deleted)
    CHECK(registry.historicalContainersForKey("never_existed").empty());
    CHECK(registry.historicalContainersForKey("masks") == std::vector<EntityId>{masks_a});
    CHECK(registry.historicalContainersForKey("camera") == std::vector<EntityId>{masks_a});
    CHECK(registry.historicalTimeFramesForKey("camera") == std::vector<EntityId>{cam_clock});

    // New container takes the vacated name "masks" -> history records [masks_a, masks_v2] chronologically
    EntityId const masks_v2 = registry.registerContainer("masks", DM_DataType::Mask, cam_clock);
    CHECK(catalog_fires == 7);
    CHECK(registry.findContainerByKey("masks") == masks_v2);
    CHECK(registry.historicalContainersForKey("masks") == std::vector<EntityId>{masks_a, masks_v2});

    // Tombstoning masks_v2 unbinds active alias, fires catalogObservers, preserves historical name & history,
    // and rejects subsequent rename attempts on the tombstoned container
    registry.markDeleted(masks_v2);
    CHECK(catalog_fires == 8);
    CHECK(registry.findContainerByKey("masks") == EntityId{0});
    CHECK_FALSE(registry.isAlive(masks_v2));
    CHECK(registry.containerName(masks_v2) == "masks");
    CHECK(registry.historicalContainersForKey("masks") == std::vector<EntityId>{masks_a, masks_v2});
    CHECK(registry.liveContainers() == std::vector<EntityId>{masks_a, lines_b});
    CHECK_FALSE(registry.renameContainer(masks_v2, "resurrect_attempt"));

    // Detaching to empty key "" allows multiple anonymous containers without collision
    EntityId const anon_1 = registry.registerContainer("", DM_DataType::Tensor);
    CHECK(registry.renameContainer(lines_b, ""));
    CHECK(registry.containerName(anon_1).empty());
    CHECK(registry.containerName(lines_b).empty());
    CHECK(registry.findContainerByKey("lines") == EntityId{0});
    CHECK(registry.historicalContainersForKey("lines") == std::vector<EntityId>{lines_b});

    registry.catalogObservers().removeObserver(cb_id);
}

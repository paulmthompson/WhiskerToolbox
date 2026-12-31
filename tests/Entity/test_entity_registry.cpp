/**
 * @file test_entity_registry.cpp
 * @brief Unit tests for EntityRegistry v2 12-byte coordinate-free EntitySlot arena, ContainerMeta
 *        catalog, zero-hash-insert discrete element minting, sparse TimeEntity index, tombstoning,
 *        pure ownership rebinding, edit_version tracking, and memory footprint.
 */

#include <catch2/catch_test_macros.hpp>

#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

static_assert(sizeof(EntitySlot) == 12, "EntitySlot must remain exactly 12 bytes");
static_assert(sizeof(EntitySlot) <= 16, "EntitySlot must not exceed 16 bytes");

TEST_CASE("EntityRegistry - Basic coordinate-free element ID minting", "[entityregistry][basic]") {
    EntityRegistry registry;

    EntityId const id1 = registry.mintElementId("data1", EntityKind::PointEntity);
    EntityId const id2 = registry.mintElementId("data2", EntityKind::LineEntity);

    REQUIRE(id1 != id2);
    REQUIRE(id1 == EntityId(1));// First ID should be 1 (0 is reserved as sentinel value)
    REQUIRE(id2 == EntityId(2));// Second ID should be 2
    CHECK(registry.timeEntityTableBucketCount() == 0U);
}

TEST_CASE("EntityRegistry - Discrete mintElementId always mints fresh IDs while TimeEntity deduplicates",
          "[entityregistry][deterministic]") {
    EntityRegistry registry;

    // Discrete container elements own coordinates inside their containers; each mint gets a fresh slot
    EntityId const elem1 = registry.mintElementId("test_data", EntityKind::PointEntity);
    EntityId const elem2 = registry.mintElementId("test_data", EntityKind::PointEntity);
    REQUIRE(elem1 != elem2);
    CHECK(registry.timeEntityTableBucketCount() == 0U);

    // TimeEntity frames deduplicate idempotently by (clock, TimeFrameIndex)
    TimeFrameIndex const frame(500);
    EntityId const t1 = registry.ensureTimeEntityId("cam_clock", frame);
    EntityId const t2 = registry.ensureTimeEntityId("cam_clock", frame);
    EntityId const t3 = registry.ensureTimeEntityId("cam_clock", frame);
    REQUIRE(t1 == t2);
    REQUIRE(t2 == t3);
    CHECK(registry.findTimeEntityId("cam_clock", frame) == t1);
}

TEST_CASE("EntityRegistry - Live ownership lookup & non-existent entity guards",
          "[entityregistry][lookup]") {
    EntityRegistry registry;

    EntityId const id = registry.mintElementId("lookup_data", EntityKind::EventEntity);

    auto const own_opt = registry.findLiveOwnership(id);
    REQUIRE(own_opt.has_value());
    REQUIRE(own_opt->owner_key_id == registry.findInternedKeyId("lookup_data"));
    REQUIRE(registry.keyName(own_opt->owner_key_id) == "lookup_data");
    REQUIRE(own_opt->kind == EntityKind::EventEntity);
    REQUIRE_FALSE(registry.findLiveTimeEntity(id).has_value());

    REQUIRE_FALSE(registry.findLiveOwnership(EntityId(9999)).has_value());
    REQUIRE_FALSE(registry.findLiveTimeEntity(EntityId(9999)).has_value());
    REQUIRE_FALSE(registry.getHistorical(EntityId(9999)).has_value());
}

TEST_CASE("EntityRegistry - Clear functionality", "[entityregistry][clear]") {
    EntityRegistry registry;

    EntityId const id1 = registry.mintElementId("clear_test", EntityKind::IntervalEntity);
    EntityId const id2 = registry.ensureTimeEntityId("clear_clk", TimeFrameIndex{300});

    REQUIRE(registry.findLiveOwnership(id1).has_value());
    REQUIRE(registry.findLiveTimeEntity(id2).has_value());

    registry.clear();

    REQUIRE_FALSE(registry.findLiveOwnership(id1).has_value());
    REQUIRE_FALSE(registry.getHistorical(id1).has_value());
    REQUIRE_FALSE(registry.findLiveTimeEntity(id2).has_value());
    REQUIRE_FALSE(registry.getHistorical(id2).has_value());
    CHECK(registry.timeEntityTableBucketCount() == 0U);

    EntityId const new_id = registry.mintElementId("new_data", EntityKind::PointEntity);
    REQUIRE(new_id == EntityId(1));
}

TEST_CASE("EntityRegistry - Large scale discrete element operations", "[entityregistry][scale]") {
    EntityRegistry registry;

    std::size_t const num_entities = 1000;
    std::vector<EntityId> ids;
    ids.reserve(num_entities);

    for (std::size_t i = 0; i < num_entities; ++i) {
        std::string const data_key = "scale_data_" + std::to_string(i);
        ids.push_back(registry.mintElementId(data_key, EntityKind::PointEntity));
    }

    for (std::size_t i = 0; i < ids.size(); ++i) {
        for (std::size_t j = i + 1; j < ids.size(); ++j) {
            REQUIRE(ids[i] != ids[j]);
        }
    }

    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto const own_opt = registry.findLiveOwnership(ids[i]);
        REQUIRE(own_opt.has_value());
        REQUIRE(registry.keyName(own_opt->owner_key_id) == "scale_data_" + std::to_string(i));
    }
    CHECK(registry.timeEntityTableBucketCount() == 0U);
}

TEST_CASE("EntityRegistry v2 - Tombstone non-resurrection, sentinel handling, and TimeEntity tombstone scrubbing",
          "[entityregistry][v2][tombstone]") {
    EntityRegistry registry;

    REQUIRE_FALSE(registry.findLiveOwnership(EntityId{0}).has_value());
    REQUIRE_FALSE(registry.findLiveTimeEntity(EntityId{0}).has_value());
    REQUIRE_FALSE(registry.getHistorical(EntityId{0}).has_value());
    REQUIRE_FALSE(registry.isAlive(EntityId{0}));
    REQUIRE(registry.editVersion(EntityId{0}) == 0U);
    REQUIRE_FALSE(registry.versionedId(EntityId{0}).isValid());
    REQUIRE(registry.slotCount() == 0U);

    // 1. Discrete element tombstoning preserves owner metadata with nullopt time_entity_frame
    EntityId const first_elem = registry.mintElementId("pts", EntityKind::PointEntity);
    REQUIRE(first_elem == EntityId{1});
    REQUIRE(registry.isAlive(first_elem));

    registry.markDeleted(first_elem);
    REQUIRE_FALSE(registry.isAlive(first_elem));
    REQUIRE_FALSE(registry.findLiveOwnership(first_elem).has_value());

    auto const elem_hist_opt = registry.getHistorical(first_elem);
    REQUIRE(elem_hist_opt.has_value());
    CHECK_FALSE(elem_hist_opt->is_alive);
    CHECK(elem_hist_opt->current_owner_key_id == registry.findInternedKeyId("pts"));
    CHECK(elem_hist_opt->kind == EntityKind::PointEntity);
    CHECK_FALSE(elem_hist_opt->time_entity_frame.has_value());

    // 2. TimeEntity tombstoning preserves historical frame and scrubs forward hash tombstones on churn
    EntityId const first_time = registry.ensureTimeEntityId("cam", TimeFrameIndex{42});
    REQUIRE(registry.isAlive(first_time));
    registry.markDeleted(first_time);
    REQUIRE_FALSE(registry.isAlive(first_time));
    REQUIRE_FALSE(registry.findLiveTimeEntity(first_time).has_value());
    CHECK(registry.findTimeEntityId("cam", TimeFrameIndex{42}) == EntityId{0});

    auto const time_hist_opt = registry.getHistorical(first_time);
    REQUIRE(time_hist_opt.has_value());
    CHECK_FALSE(time_hist_opt->is_alive);
    CHECK(time_hist_opt->kind == EntityKind::TimeEntity);
    CHECK(time_hist_opt->time_entity_frame == TimeFrameIndex{42});

    EntityId prev = registry.ensureTimeEntityId("cam", TimeFrameIndex{42});
    CHECK(prev != first_time);
    EntityId const bystander = registry.ensureTimeEntityId("cam", TimeFrameIndex{99});
    for (int cycle = 0; cycle < 512; ++cycle) {
        registry.markDeleted(prev);
        REQUIRE_FALSE(registry.isAlive(prev));
        EntityId const next = registry.ensureTimeEntityId("cam", TimeFrameIndex{42});
        REQUIRE(next.id > prev.id);
        REQUIRE(registry.isAlive(next));
        prev = next;
    }
    CHECK(registry.ensureTimeEntityId("cam", TimeFrameIndex{99}) == bystander);
    CHECK(registry.isAlive(bystander));
}

TEST_CASE("EntityRegistry v2 - ContainerMeta catalog, clock namespace isolation, promotion, and O(1) rename",
          "[entityregistry][v2][containermeta]") {
    EntityRegistry registry;

    EntityId const cam_clock = registry.registerTimeFrame("camera");
    EntityId const cam_masks = registry.registerContainer("camera", DM_DataType::Mask, cam_clock);
    REQUIRE(cam_clock.isValid());
    REQUIRE(cam_masks.isValid());
    REQUIRE(cam_clock != cam_masks);
    CHECK(registry.findTimeFrameByKey("camera") == cam_clock);
    CHECK(registry.findContainerByKey("camera") == cam_masks);
    CHECK(registry.getSlotIfAlive(cam_clock).value().kind == EntityKind::TimeFrameEntity);
    CHECK(registry.getSlotIfAlive(cam_masks).value().kind == EntityKind::ContainerEntity);
    CHECK_FALSE(registry.findLiveTimeEntity(cam_clock).has_value());
    CHECK_FALSE(registry.findLiveTimeEntity(cam_masks).has_value());

    auto const masks_meta_opt = registry.containerMeta(cam_masks);
    REQUIRE(masks_meta_opt.has_value());
    CHECK(masks_meta_opt->data_type == DM_DataType::Mask);
    CHECK(masks_meta_opt->clock_entity_id == cam_clock);

    // Elements and TimeEntities route to their respective owning container/clock
    EntityId const m0 = registry.mintElementId(cam_masks, EntityKind::MaskEntity);
    EntityId const m1 = registry.mintElementId(cam_masks, EntityKind::MaskEntity);
    EntityId const t10 = registry.ensureTimeEntityId(cam_clock, TimeFrameIndex{10});
    CHECK(registry.ownerContainer(m0) == cam_masks);
    CHECK(registry.ownerContainer(m1) == cam_masks);
    CHECK(registry.ownerContainer(t10) == cam_clock);

    // Implicit key-only container promotes seamlessly when registerContainer is called later
    EntityId const p0 = registry.mintElementId("implicit_pts", EntityKind::PointEntity);
    CHECK(registry.ownerContainer(p0) == EntityId{0});
    EntityId const pts_container = registry.registerContainer("implicit_pts", DM_DataType::Points, cam_clock);
    CHECK(registry.ownerContainer(p0) == pts_container);

    // Detached preview containers (empty key) get independent ContainerEntity IDs and promote in O(1)
    EntityId const detached_a = registry.registerContainer("", DM_DataType::Tensor);
    EntityId const detached_b = registry.registerContainer("", DM_DataType::Tensor);
    CHECK(detached_a != detached_b);
    CHECK(registry.findLiveOwnerKeyId(detached_a) == DataKeyId{0});
    CHECK(registry.containerName(detached_a).empty());

    REQUIRE(registry.renameContainer(detached_a, "psth_1"));
    CHECK(registry.findContainerByKey("psth_1") == detached_a);
    CHECK(registry.containerName(detached_a) == "psth_1");
    CHECK(registry.editVersion(detached_a) == 1U);

    // O(1) rename of a container updates all owned element owner_key_id without touching element slots
    REQUIRE(registry.renameContainer(cam_masks, "whisker_masks_renamed"));
    CHECK(registry.findContainerByKey("camera") == EntityId{0});
    CHECK(registry.findContainerByKey("whisker_masks_renamed") == cam_masks);
    CHECK(registry.findTimeFrameByKey("camera") == cam_clock);
    CHECK(registry.containerName(m0) == "whisker_masks_renamed");
    CHECK(registry.containerName(m1) == "whisker_masks_renamed");
    CHECK(registry.containerName(t10) == "camera");
    CHECK(registry.editVersion(cam_masks) == 1U);
    CHECK(registry.editVersion(m0) == 1U);

    // Old name "camera" is now free for a brand-new DataObject container
    EntityId const fresh_cam_lines = registry.registerContainer("camera", DM_DataType::Line, cam_clock);
    CHECK(fresh_cam_lines != cam_masks);
    EntityId const l0 = registry.mintElementId(fresh_cam_lines, EntityKind::LineEntity);
    CHECK(l0 != m0);
}

TEST_CASE("EntityRegistry - Pure rebindOwner/rebindOwners and edit_version tracking",
          "[entityregistry][rebind][version]") {
    EntityRegistry registry;

    EntityId const src_c = registry.registerContainer("src", DM_DataType::Points);
    EntityId const dst_c = registry.registerContainer("dst", DM_DataType::Points);

    EntityId const dst_existing = registry.mintElementId(dst_c, EntityKind::PointEntity);
    EntityId const src_moving = registry.mintElementId(src_c, EntityKind::PointEntity);
    CHECK(registry.containerMeta(src_c).value().live_element_count == 1U);
    CHECK(registry.containerMeta(dst_c).value().live_element_count == 1U);

    // Move src_moving to dst_c via pure ownership transfer (0 hash-table ops)
    registry.rebindOwner(src_moving, dst_c);
    CHECK(registry.ownerContainer(src_moving) == dst_c);
    CHECK(registry.containerName(src_moving) == "dst");
    CHECK(registry.containerMeta(src_c).value().live_element_count == 0U);
    CHECK(registry.containerMeta(dst_c).value().live_element_count == 2U);

    // Batch transfer back to src_c, then detach to EntityId{0}
    std::array<EntityId, 1> const moving_span{src_moving};
    registry.rebindOwners(moving_span, src_c);
    CHECK(registry.ownerContainer(src_moving) == src_c);
    CHECK(registry.containerName(src_moving) == "src");
    CHECK(registry.containerMeta(src_c).value().live_element_count == 1U);
    CHECK(registry.containerMeta(dst_c).value().live_element_count == 1U);

    registry.rebindOwners(moving_span, EntityId{0});
    CHECK(registry.ownerContainer(src_moving) == EntityId{0});
    CHECK(registry.containerName(src_moving).empty());
    CHECK(registry.containerMeta(src_c).value().live_element_count == 0U);

    // editVersion / bumpVersion / bumpVersions
    CHECK(registry.editVersion(dst_existing) == 1U);
    CHECK(registry.versionedId(dst_existing) == VersionedEntityId{.id = dst_existing, .version = 1U});

    registry.bumpVersion(dst_existing);
    CHECK(registry.editVersion(dst_existing) == 2U);

    registry.markDeleted(src_moving);
    std::array<EntityId, 4> const batch{EntityId{0}, dst_existing, src_moving, EntityId{99999}};
    registry.bumpVersions(batch);
    CHECK(registry.editVersion(dst_existing) == 3U);
    CHECK(registry.editVersion(src_moving) == 1U);
    CHECK(registry.timeEntityTableBucketCount() == 0U);
}

TEST_CASE("EntityRegistry - resolveBatchEditVersions single-lock liveness, version, and owner filtering",
          "[entityregistry][version][batch]") {
    EntityRegistry registry;

    EntityId const lines_a = registry.registerContainer("lines_a", DM_DataType::Line);
    EntityId const lines_b = registry.registerContainer("lines_b", DM_DataType::Line);

    EntityId const e0 = registry.mintElementId(lines_a, EntityKind::LineEntity);
    EntityId const e1 = registry.mintElementId(lines_a, EntityKind::LineEntity);
    EntityId const e2 = registry.mintElementId(lines_a, EntityKind::LineEntity);
    EntityId const foreign = registry.mintElementId(lines_b, EntityKind::LineEntity);

    registry.bumpVersion(e1);
    registry.bumpVersion(e1);
    registry.markDeleted(e2);

    // Empty query acquires 0 mutex locks
    std::uint64_t const locks_before_empty = registry.mutexLockCount();
    registry.resolveBatchEditVersions({}, {});
    CHECK(registry.mutexLockCount() - locks_before_empty == 0U);

    // Unscoped query: live slots return current edit_version; sentinel, unknown, and tombstoned return 0 in 1 lock
    std::array<EntityId, 6> const query_ids{EntityId{0}, e0, e1, e2, foreign, EntityId{99999}};
    std::array<std::uint32_t, 6> versions{99U, 99U, 99U, 99U, 99U, 99U};

    std::uint64_t const locks_before_batch = registry.mutexLockCount();
    registry.resolveBatchEditVersions(query_ids, versions);
    CHECK(registry.mutexLockCount() - locks_before_batch == 1U);
    CHECK(versions == std::array<std::uint32_t, 6>{0U, 1U, 3U, 0U, 1U, 0U});

    // Owner-scoped query (expected_owner_container_id = lines_a): foreign (owned by lines_b) returns 0
    std::array<std::uint32_t, 6> scoped_versions{};
    std::uint64_t const locks_before_scoped = registry.mutexLockCount();
    registry.resolveBatchEditVersions(query_ids, scoped_versions, lines_a);
    CHECK(registry.mutexLockCount() - locks_before_scoped == 1U);
    CHECK(scoped_versions == std::array<std::uint32_t, 6>{0U, 1U, 3U, 0U, 0U, 0U});

    // Transferring e0 to lines_b drops e0 to 0 in lines_a-scoped queries while keeping it live in lines_b
    registry.rebindOwner(e0, lines_b);
    registry.resolveBatchEditVersions(query_ids, scoped_versions, lines_a);
    CHECK(scoped_versions == std::array<std::uint32_t, 6>{0U, 0U, 3U, 0U, 0U, 0U});
    registry.resolveBatchEditVersions(query_ids, scoped_versions, lines_b);
    CHECK(scoped_versions == std::array<std::uint32_t, 6>{0U, 1U, 0U, 0U, 1U, 0U});

    // Deleting the expected owner container fills 0 across the entire output span in 1 lock
    registry.markDeleted(lines_b);
    registry.resolveBatchEditVersions(query_ids, scoped_versions, lines_b);
    CHECK(scoped_versions == std::array<std::uint32_t, 6>{0U, 0U, 0U, 0U, 0U, 0U});
}

TEST_CASE("EntityRegistry - 200k-mask batch minting uses 12-byte slots, 1 lock, 0 hash inserts, and <= 4 MB arena",
          "[entityregistry][scale][memory][batch]") {
    EntityRegistry registry;
    EntityId const mask_container =
            registry.registerContainer("whisker_masks_left_camera", DM_DataType::Mask);
    REQUIRE(mask_container == EntityId{1});

    constexpr std::size_t kNumMasks = 200'000U;
    std::vector<EntityId> out_ids(kNumMasks, EntityId{0});

    std::uint64_t const locks_before = registry.mutexLockCount();
    registry.mintElementIds(mask_container, EntityKind::MaskEntity, out_ids);
    std::uint64_t const locks_delta = registry.mutexLockCount() - locks_before;

    // Performance & memory invariants:
    // 1. 1 mutex lock for 200k discrete elements
    REQUIRE(locks_delta == 1U);
    // 2. 0 hash-table buckets/inserts when minting 200k discrete elements
    REQUIRE(registry.timeEntityTableBucketCount() == 0U);
    // 3. Exact contiguous [base_id, base_id + N) range
    for (std::size_t i = 0; i < kNumMasks; ++i) {
        if (out_ids[i] != EntityId{2U + i}) {
            FAIL_CHECK("Non-contiguous EntityId at index " << i);
            break;
        }
    }

    CHECK(registry.slotCount() == kNumMasks + 1U);
    CHECK(registry.containerMeta(mask_container).value().live_element_count == kNumMasks);

    EntityId const last_id{kNumMasks + 1U};
    auto const last_own = registry.findLiveOwnership(last_id);
    REQUIRE(last_own.has_value());
    CHECK(last_own->owner_container_id == mask_container);
    CHECK(last_own->owner_key_id == registry.findInternedKeyId("whisker_masks_left_camera"));
    CHECK(registry.ownerContainer(last_id) == mask_container);

    // ensureContainerElementIds over already-owned live IDs is 100% idempotent & leak-free in 1 lock
    std::vector<EntityId> idempotent_ids = out_ids;
    std::uint64_t const locks_before_ensure = registry.mutexLockCount();
    registry.ensureContainerElementIds(mask_container, EntityKind::MaskEntity, idempotent_ids);
    REQUIRE(registry.mutexLockCount() - locks_before_ensure == 1U);
    CHECK(idempotent_ids == out_ids);
    CHECK(registry.containerMeta(mask_container).value().live_element_count == kNumMasks);
    CHECK(registry.slotCount() == kNumMasks + 1U);

    // 200k 12-byte slots + 0 hash buckets fit comfortably under 4 MB
    std::size_t const used_bytes = registry.memoryUsageBytes();
    INFO("EntityRegistry 200k memoryUsageBytes = " << used_bytes);
    CHECK(used_bytes <= 4ULL * 1024ULL * 1024ULL);
}

TEST_CASE("EntityRegistry v2 - Authoritative renameContainer, collision guard, key history, and re-entrant catalogObservers",
          "[entityregistry][v2][naming][catalog]") {
    EntityRegistry registry;

    int catalog_fires = 0;
    std::string latest_observed_name;
    std::size_t latest_live_container_count = 0;

    int const cb_id = registry.catalogObservers().addObserver([&]() {
        ++catalog_fires;
        auto const live = registry.liveContainers();
        latest_live_container_count = live.size();
        if (!live.empty()) {
            latest_observed_name = registry.containerName(live.back());
        }
    },
                                                              "CatalogReentrancyProbe");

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

    CHECK(registry.registerContainer("masks", DM_DataType::Mask, cam_clock) == masks_a);
    CHECK(catalog_fires == 4);

    EntityId const m_elem = registry.mintElementId(masks_a, EntityKind::MaskEntity);
    std::vector<EntityId> bulk_elems(512);
    registry.mintElementIds(masks_a, EntityKind::MaskEntity, bulk_elems);
    registry.markDeleted(bulk_elems[0]);
    CHECK(catalog_fires == 4);
    CHECK(registry.containerName(masks_a) == "masks");
    CHECK(registry.containerName(m_elem) == "masks");
    CHECK(registry.containerName(cam_clock) == "camera");

    CHECK(registry.liveTimeFrames() == std::vector<EntityId>{cam_clock, ephys_clock});
    CHECK(registry.liveContainers() == std::vector<EntityId>{masks_a, lines_b});
    CHECK(registry.liveContainers(DM_DataType::Mask) == std::vector<EntityId>{masks_a});
    CHECK(registry.liveContainers(DM_DataType::Line) == std::vector<EntityId>{lines_b});
    CHECK(registry.liveContainers(DM_DataType::Tensor).empty());

    CHECK(registry.renameContainer(masks_a, "masks"));
    CHECK(catalog_fires == 4);

    CHECK_FALSE(registry.renameContainer(masks_a, "lines"));
    CHECK(catalog_fires == 4);
    CHECK(registry.findContainerByKey("masks") == masks_a);
    CHECK(registry.findContainerByKey("lines") == lines_b);

    CHECK_FALSE(registry.renameContainer(cam_clock, "ephys"));
    CHECK(catalog_fires == 4);

    CHECK(registry.renameContainer(masks_a, "camera"));
    CHECK(catalog_fires == 5);
    CHECK(registry.findContainerByKey("camera") == masks_a);
    CHECK(registry.findTimeFrameByKey("camera") == cam_clock);
    CHECK(registry.containerName(m_elem) == "camera");

    EntityId const imp_elem = registry.mintElementId("implicit_pts", EntityKind::PointEntity);
    CHECK_FALSE(registry.renameContainer(masks_a, "implicit_pts"));
    registry.markDeleted(imp_elem);
    CHECK(registry.renameContainer(masks_a, "implicit_pts"));
    CHECK(catalog_fires == 6);
    CHECK(registry.findContainerByKey("implicit_pts") == masks_a);

    CHECK_FALSE(registry.renameContainer(EntityId{0}, "bad"));
    CHECK_FALSE(registry.renameContainer(EntityId{999999}, "bad"));
    CHECK_FALSE(registry.renameContainer(m_elem, "bad"));

    CHECK(registry.historicalContainersForKey("never_existed").empty());
    CHECK(registry.historicalContainersForKey("masks") == std::vector<EntityId>{masks_a});
    CHECK(registry.historicalContainersForKey("camera") == std::vector<EntityId>{masks_a});
    CHECK(registry.historicalTimeFramesForKey("camera") == std::vector<EntityId>{cam_clock});

    EntityId const masks_v2 = registry.registerContainer("masks", DM_DataType::Mask, cam_clock);
    CHECK(catalog_fires == 7);
    CHECK(registry.findContainerByKey("masks") == masks_v2);
    CHECK(registry.historicalContainersForKey("masks") == std::vector<EntityId>{masks_a, masks_v2});

    registry.markDeleted(masks_v2);
    CHECK(catalog_fires == 8);
    CHECK(registry.findContainerByKey("masks") == EntityId{0});
    CHECK_FALSE(registry.isAlive(masks_v2));
    CHECK(registry.containerName(masks_v2) == "masks");
    CHECK(registry.historicalContainersForKey("masks") == std::vector<EntityId>{masks_a, masks_v2});
    CHECK(registry.liveContainers() == std::vector<EntityId>{masks_a, lines_b});
    CHECK_FALSE(registry.renameContainer(masks_v2, "resurrect_attempt"));

    EntityId const anon_1 = registry.registerContainer("", DM_DataType::Tensor);
    CHECK(registry.renameContainer(lines_b, ""));
    CHECK(registry.containerName(anon_1).empty());
    CHECK(registry.containerName(lines_b).empty());
    CHECK(registry.findContainerByKey("lines") == EntityId{0});
    CHECK(registry.historicalContainersForKey("lines") == std::vector<EntityId>{lines_b});

    registry.catalogObservers().removeObserver(cb_id);
}

TEST_CASE("EntityRegistry - findConsumerOps discovers live forward consumers and filters stale revisions",
          "[entityregistry][provenance]") {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry registry;

    EntityId const src_a = registry.registerContainer("src_a", DM_DataType::Analog);
    EntityId const src_b = registry.registerContainer("src_b", DM_DataType::Points);
    EntityId const out_1 = registry.registerContainer("out_1", DM_DataType::Tensor);
    EntityId const out_2a = registry.registerContainer("out_2a", DM_DataType::Tensor);
    EntityId const out_2b = registry.registerContainer("out_2b", DM_DataType::Tensor);

    CHECK(registry.findConsumerOps(VersionedEntityId{}).empty());
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U}).empty());

    // Duplicate input slots referencing src_a on the same OpNode must deduplicate to 1 match
    OpNodeId const op_1 = registry.commitOpNode(OpNode{
            .inputs = {
                    OpInputEdge{.source = VersionedEntityId{.id = src_a, .version = 0U}, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U},
                    OpInputEdge{.source = VersionedEntityId{.id = src_a, .version = 0U}, .kind = OpInputKind::DataContainer, .input_slot_idx = 1U},
            },
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = out_1, .version = 0U}}},
            .steps = {StepRecipe{.operation_name = "TransformAlpha", .params_json = "{}"}}});
    REQUIRE(op_1 != 0U);

    // Multi-output consumer consuming (src_a@v1, src_b@v1) -> (out_2a@v1, out_2b@v1)
    OpNodeId const op_2 = registry.commitOpNode(OpNode{
            .inputs = {
                    OpInputEdge{.source = VersionedEntityId{.id = src_a, .version = 0U}, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U},
                    OpInputEdge{.source = VersionedEntityId{.id = src_b, .version = 0U}, .kind = OpInputKind::DataContainer, .input_slot_idx = 1U},
            },
            .outputs = {
                    OpOutputEdge{.target = VersionedEntityId{.id = out_2a, .version = 0U}},
                    OpOutputEdge{.target = VersionedEntityId{.id = out_2b, .version = 0U}},
            },
            .steps = {StepRecipe{.operation_name = "TransformBeta", .params_json = R"({"label":"b1"})"}}});
    REQUIRE(op_2 != 0U);

    auto const all_a = registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U});
    REQUIRE(all_a.size() == 2U);
    CHECK(all_a[0].op_id == op_1);
    CHECK(all_a[1].op_id == op_2);

    auto const beta_a = registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U}, "TransformBeta");
    REQUIRE(beta_a.size() == 1U);
    CHECK(beta_a[0].op_id == op_2);
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U}, "NonexistentOp").empty());

    // Deleting one output of a 2-output OpNode retains discovery while the sibling output stays live at v1
    registry.markDeleted(out_2b);
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_b, .version = 0U}, "TransformBeta").size() == 1U);

    // Mutating out_1 (v1 -> v2) invalidates op_1 because out_1 is no longer at its produced revision
    registry.bumpVersion(out_1);
    auto const after_out1_bump = registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U});
    REQUIRE(after_out1_bump.size() == 1U);
    CHECK(after_out1_bump[0].op_id == op_2);

    // Advancing src_a (v1 -> v2) excludes v1 consumers on live queries (`version == 0`) while explicit v1 queries still resolve
    registry.bumpVersion(src_a);
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U}).empty());
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 1U}).size() == 1U);

    // Tombstoning the remaining live output out_2a retires op_2 from all consumer queries
    registry.markDeleted(out_2a);
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 1U}).empty());
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_b, .version = 0U}).empty());

    // Unnamed detached preview OpNode reuse updates consumer index edges in place
    EntityId const preview_out = registry.registerContainer("", DM_DataType::Tensor);
    OpNodeId const preview_op_first = registry.commitOpNode(OpNode{
            .inputs = {OpInputEdge{.source = VersionedEntityId{.id = src_a, .version = 0U}, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = preview_out, .version = 0U}}},
            .steps = {StepRecipe{.operation_name = "PreviewStep", .params_json = "{}"}}});
    REQUIRE(preview_op_first != 0U);
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U}, "PreviewStep").size() == 1U);

    registry.bumpVersion(preview_out);
    OpNodeId const preview_op_second = registry.commitOpNode(OpNode{
            .inputs = {OpInputEdge{.source = VersionedEntityId{.id = src_b, .version = 0U}, .kind = OpInputKind::DataContainer, .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = preview_out, .version = 0U}}},
            .steps = {StepRecipe{.operation_name = "PreviewStep", .params_json = "{}"}}});
    CHECK(preview_op_second == preview_op_first);
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_a, .version = 0U}, "PreviewStep").empty());
    CHECK(registry.findConsumerOps(VersionedEntityId{.id = src_b, .version = 0U}, "PreviewStep").size() == 1U);
}

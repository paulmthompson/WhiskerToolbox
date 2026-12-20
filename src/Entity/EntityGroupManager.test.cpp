#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <unordered_set>

TEST_CASE("EntityGroupManager - Group Management", "[entity][group][manager][crud]") {
    EntityGroupManager manager;

    SECTION("Create and retrieve groups") {
        GroupId const group1 = manager.createGroup("Test Group 1", "First test group");
        GroupId const group2 = manager.createGroup("Test Group 2", "Second test group");

        REQUIRE(group1 != group2);
        REQUIRE(group1.isValid());
        REQUIRE(group2.isValid());

        REQUIRE(manager.hasGroup(group1));
        REQUIRE(manager.hasGroup(group2));
        REQUIRE_FALSE(manager.hasGroup(GroupId{999}));

        auto desc1 = manager.getGroupDescriptor(group1);
        REQUIRE(desc1.has_value());
        REQUIRE(desc1->id == group1);
        REQUIRE(desc1->name == "Test Group 1");
        REQUIRE(desc1->description == "First test group");
        REQUIRE(desc1->entity_count == 0);

        auto desc2 = manager.getGroupDescriptor(group2);
        REQUIRE(desc2.has_value());
        REQUIRE(desc2->name == "Test Group 2");
        REQUIRE(desc2->description == "Second test group");

        auto invalid_desc = manager.getGroupDescriptor(GroupId{999});
        REQUIRE_FALSE(invalid_desc.has_value());
    }

    SECTION("Update group metadata") {
        GroupId const group = manager.createGroup("Original Name", "Original Description");

        bool const updated = manager.updateGroup(group, "Updated Name", "Updated Description");
        REQUIRE(updated);

        auto desc = manager.getGroupDescriptor(group);
        REQUIRE(desc.has_value());
        REQUIRE(desc->name == "Updated Name");
        REQUIRE(desc->description == "Updated Description");

        // Try updating non-existent group
        bool const failed_update = manager.updateGroup(GroupId{999}, "Should Fail");
        REQUIRE_FALSE(failed_update);
    }

    SECTION("Delete groups") {
        GroupId const group = manager.createGroup("Test Group");
        REQUIRE(manager.hasGroup(group));

        bool const deleted = manager.deleteGroup(group);
        REQUIRE(deleted);
        REQUIRE_FALSE(manager.hasGroup(group));

        // Try deleting non-existent group
        bool const failed_delete = manager.deleteGroup(GroupId{999});
        REQUIRE_FALSE(failed_delete);
    }

    SECTION("Get all groups") {
        REQUIRE(manager.getAllGroupIds().empty());
        REQUIRE(manager.getAllGroupDescriptors().empty());

        GroupId const group1 = manager.createGroup("Group 1", "Description 1");
        GroupId const group2 = manager.createGroup("Group 2", "Description 2");
        GroupId const group3 = manager.createGroup("Group 3", "Description 3");

        auto all_ids = manager.getAllGroupIds();
        REQUIRE(all_ids.size() == 3);
        REQUIRE(std::ranges::find(all_ids, group1) != all_ids.end());
        REQUIRE(std::ranges::find(all_ids, group2) != all_ids.end());
        REQUIRE(std::ranges::find(all_ids, group3) != all_ids.end());

        auto all_descriptors = manager.getAllGroupDescriptors();
        REQUIRE(all_descriptors.size() == 3);

        // Verify descriptors contain expected data
        std::unordered_set<std::string> names;
        for (auto const & desc: all_descriptors) {
            names.insert(desc.name);
        }
        REQUIRE(names.count("Group 1") == 1);
        REQUIRE(names.count("Group 2") == 1);
        REQUIRE(names.count("Group 3") == 1);
    }
}

TEST_CASE("EntityGroupManager - Entity Management", "[entity][group][manager][entities]") {
    EntityGroupManager manager;

    GroupId const group1 = manager.createGroup("Group 1");
    GroupId const group2 = manager.createGroup("Group 2");

    auto const entity1 = EntityId(100);
    auto const entity2 = EntityId(200);
    auto const entity3 = EntityId(300);

    SECTION("Add single entities to groups") {
        REQUIRE(manager.addEntityToGroup(group1, entity1));
        REQUIRE(manager.addEntityToGroup(group1, entity2));
        REQUIRE(manager.addEntityToGroup(group2, entity3));

        // Try adding duplicate
        REQUIRE_FALSE(manager.addEntityToGroup(group1, entity1));

        // Try adding to non-existent group
        REQUIRE_FALSE(manager.addEntityToGroup(GroupId{999}, entity1));

        REQUIRE(manager.isEntityInGroup(group1, entity1));
        REQUIRE(manager.isEntityInGroup(group1, entity2));
        REQUIRE_FALSE(manager.isEntityInGroup(group1, entity3));
        REQUIRE(manager.isEntityInGroup(group2, entity3));

        REQUIRE(manager.getGroupSize(group1) == 2);
        REQUIRE(manager.getGroupSize(group2) == 1);
        REQUIRE(manager.getGroupSize(GroupId{999}) == 0);
    }

    SECTION("Add multiple entities to groups") {
        std::vector<EntityId> const entities = {entity1, entity2, entity3};

        size_t const added = manager.addEntitiesToGroup(group1, entities);
        REQUIRE(added == 3);

        // Try adding same entities again (should add 0)
        size_t const added_again = manager.addEntitiesToGroup(group1, entities);
        REQUIRE(added_again == 0);

        // Try adding to non-existent group
        size_t const failed_add = manager.addEntitiesToGroup(GroupId{999}, entities);
        REQUIRE(failed_add == 0);

        REQUIRE(manager.getGroupSize(group1) == 3);
    }

    SECTION("Remove entities from groups") {
        // Setup
        manager.addEntityToGroup(group1, entity1);
        manager.addEntityToGroup(group1, entity2);
        manager.addEntityToGroup(group1, entity3);

        REQUIRE(manager.removeEntityFromGroup(group1, entity2));
        REQUIRE_FALSE(manager.isEntityInGroup(group1, entity2));
        REQUIRE(manager.getGroupSize(group1) == 2);

        // Try removing non-existent entity
        REQUIRE_FALSE(manager.removeEntityFromGroup(group1, entity2));
        REQUIRE_FALSE(manager.removeEntityFromGroup(group1, EntityId(999)));

        // Try removing from non-existent group
        REQUIRE_FALSE(manager.removeEntityFromGroup(GroupId{999}, entity1));
    }

    SECTION("Remove multiple entities from groups") {
        // Setup
        std::vector<EntityId> const entities = {entity1, entity2, entity3};
        manager.addEntitiesToGroup(group1, entities);

        std::vector<EntityId> const to_remove = {entity1, entity3, EntityId(999)};// Include non-existent entity
        size_t const removed = manager.removeEntitiesFromGroup(group1, to_remove);
        REQUIRE(removed == 2);// Only entity1 and entity3 should be removed

        REQUIRE_FALSE(manager.isEntityInGroup(group1, entity1));
        REQUIRE(manager.isEntityInGroup(group1, entity2));
        REQUIRE_FALSE(manager.isEntityInGroup(group1, entity3));
        REQUIRE(manager.getGroupSize(group1) == 1);

        // Try removing from non-existent group
        size_t const failed_remove = manager.removeEntitiesFromGroup(GroupId{999}, to_remove);
        REQUIRE(failed_remove == 0);
    }

    SECTION("Get entities in group") {
        std::vector<EntityId> entities = {entity1, entity2, entity3};
        manager.addEntitiesToGroup(group1, entities);

        auto retrieved = manager.getEntitiesInGroup(group1);
        REQUIRE(retrieved.size() == 3);

        std::ranges::sort(retrieved);
        std::ranges::sort(entities);
        REQUIRE(retrieved == entities);

        // Empty group
        auto empty = manager.getEntitiesInGroup(group2);
        REQUIRE(empty.empty());

        // Non-existent group
        auto invalid = manager.getEntitiesInGroup(GroupId{999});
        REQUIRE(invalid.empty());
    }

    SECTION("Clear group") {
        std::vector<EntityId> const entities = {entity1, entity2, entity3};
        manager.addEntitiesToGroup(group1, entities);

        REQUIRE(manager.clearGroup(group1));
        REQUIRE(manager.getGroupSize(group1) == 0);
        REQUIRE(manager.hasGroup(group1));// Group should still exist, just empty

        // Try clearing non-existent group
        REQUIRE_FALSE(manager.clearGroup(GroupId{999}));
    }
}

TEST_CASE("EntityGroupManager - Cross-references", "[entity][group][manager][reverse-lookup]") {
    EntityGroupManager manager;

    GroupId const group1 = manager.createGroup("Group 1");
    GroupId const group2 = manager.createGroup("Group 2");
    (void) manager.createGroup("Group 3");

    auto const entity1 = EntityId(100);
    auto const entity2 = EntityId(200);
    auto const entity3 = EntityId(300);

    SECTION("Entity to groups mapping") {
        // Add entity1 to multiple groups
        manager.addEntityToGroup(group1, entity1);
        manager.addEntityToGroup(group2, entity1);

        // Add entity2 to one group
        manager.addEntityToGroup(group1, entity2);

        // entity3 not in any group

        auto groups_for_entity1 = manager.getGroupsContainingEntity(entity1);
        REQUIRE(groups_for_entity1.size() == 2);
        REQUIRE(std::ranges::find(groups_for_entity1, group1) != groups_for_entity1.end());
        REQUIRE(std::ranges::find(groups_for_entity1, group2) != groups_for_entity1.end());

        auto groups_for_entity2 = manager.getGroupsContainingEntity(entity2);
        REQUIRE(groups_for_entity2.size() == 1);
        REQUIRE(groups_for_entity2[0] == group1);

        auto groups_for_entity3 = manager.getGroupsContainingEntity(entity3);
        REQUIRE(groups_for_entity3.empty());
    }

    SECTION("Cross-reference consistency after deletions") {
        // Setup
        manager.addEntityToGroup(group1, entity1);
        manager.addEntityToGroup(group2, entity1);
        manager.addEntityToGroup(group1, entity2);

        // Remove entity from one group
        REQUIRE(manager.removeEntityFromGroup(group1, entity1));

        auto groups_for_entity1 = manager.getGroupsContainingEntity(entity1);
        REQUIRE(groups_for_entity1.size() == 1);
        REQUIRE(groups_for_entity1[0] == group2);

        // Delete entire group
        REQUIRE(manager.deleteGroup(group2));

        groups_for_entity1 = manager.getGroupsContainingEntity(entity1);
        REQUIRE(groups_for_entity1.empty());

        // entity2 should still be in group1
        auto groups_for_entity2 = manager.getGroupsContainingEntity(entity2);
        REQUIRE(groups_for_entity2.size() == 1);
        REQUIRE(groups_for_entity2[0] == group1);
    }
}

TEST_CASE("EntityGroupManager - Statistics and Utilities", "[entity][group][manager][stats]") {
    EntityGroupManager manager;

    SECTION("Initial state") {
        REQUIRE(manager.getGroupCount() == 0);
        REQUIRE(manager.getTotalEntityCount() == 0);
    }

    SECTION("Count after operations") {
        GroupId const group1 = manager.createGroup("Group 1");
        GroupId const group2 = manager.createGroup("Group 2");

        auto const entity1 = EntityId(100);
        auto const entity2 = EntityId(200);
        auto const entity3 = EntityId(300);

        REQUIRE(manager.getGroupCount() == 2);
        REQUIRE(manager.getTotalEntityCount() == 0);

        manager.addEntityToGroup(group1, entity1);
        manager.addEntityToGroup(group1, entity2);
        manager.addEntityToGroup(group2, entity3);

        REQUIRE(manager.getGroupCount() == 2);
        REQUIRE(manager.getTotalEntityCount() == 3);

        // Add entity to multiple groups (shouldn't increase total entity count)
        manager.addEntityToGroup(group2, entity1);
        REQUIRE(manager.getTotalEntityCount() == 3);

        // Remove entity from one group (shouldn't decrease total if still in another)
        REQUIRE(manager.removeEntityFromGroup(group2, entity1));
        REQUIRE(manager.getTotalEntityCount() == 3);

        // Remove entity from all groups (should decrease total)
        REQUIRE(manager.removeEntityFromGroup(group1, entity1));
        REQUIRE(manager.getTotalEntityCount() == 2);

        // Delete group
        REQUIRE(manager.deleteGroup(group1));
        REQUIRE(manager.getGroupCount() == 1);
        REQUIRE(manager.getTotalEntityCount() == 1);// Only entity3 in group2
    }

    SECTION("Clear all") {
        // Setup some data
        GroupId const group1 = manager.createGroup("Group 1");
        GroupId const group2 = manager.createGroup("Group 2");
        manager.addEntityToGroup(group1, EntityId(100));
        manager.addEntityToGroup(group2, EntityId(200));

        REQUIRE(manager.getGroupCount() == 2);
        REQUIRE(manager.getTotalEntityCount() == 2);

        manager.clear();

        REQUIRE(manager.getGroupCount() == 0);
        REQUIRE(manager.getTotalEntityCount() == 0);
        REQUIRE_FALSE(manager.hasGroup(group1));
        REQUIRE_FALSE(manager.hasGroup(group2));

        // Should be able to create new groups after clear
        GroupId const new_group = manager.createGroup("New Group");
        REQUIRE(manager.hasGroup(new_group));
    }
}

TEST_CASE("EntityGroupManager - Performance Scenarios", "[entity][group][manager][performance]") {
    EntityGroupManager manager;

    SECTION("Large batch operations") {
        GroupId const group = manager.createGroup("Large Group");

        // Create large vector of entity IDs
        std::vector<EntityId> entities;
        entities.reserve(10000);
        for (uint64_t i = 1; i <= 10000; ++i) {
            entities.emplace_back(i);
        }

        // Batch add
        size_t const added = manager.addEntitiesToGroup(group, entities);
        REQUIRE(added == 10000);
        REQUIRE(manager.getGroupSize(group) == 10000);

        // Batch remove half
        std::vector<EntityId> const to_remove(entities.begin(), entities.begin() + 5000);
        size_t const removed = manager.removeEntitiesFromGroup(group, to_remove);
        REQUIRE(removed == 5000);
        REQUIRE(manager.getGroupSize(group) == 5000);

        // Verify remaining entities
        auto remaining = manager.getEntitiesInGroup(group);
        REQUIRE(remaining.size() == 5000);

        // All remaining should be >= 5001
        for (EntityId entity: remaining) {
            REQUIRE(entity >= EntityId(5001));
        }
    }

    SECTION("Multiple groups with overlapping entities") {
        size_t const num_groups = 100;
        size_t const num_entities = 1000;

        std::vector<GroupId> groups;
        groups.reserve(num_groups);
        for (size_t i = 0; i < num_groups; ++i) {
            groups.push_back(manager.createGroup("Group " + std::to_string(i)));
        }

        // Add entities to multiple groups (each entity in ~10 groups on average)
        for (size_t entity = 1; entity <= num_entities; ++entity) {
            for (size_t group_idx = 0; group_idx < num_groups; group_idx += 10) {
                if (group_idx + (entity % 10) < num_groups) {
                    manager.addEntityToGroup(groups[group_idx + (entity % 10)], EntityId(entity));
                }
            }
        }

        REQUIRE(manager.getGroupCount() == num_groups);
        REQUIRE(manager.getTotalEntityCount() == num_entities);

        // Verify cross-references work efficiently
        auto const test_entity = EntityId(500);
        auto groups_for_entity = manager.getGroupsContainingEntity(test_entity);
        REQUIRE_FALSE(groups_for_entity.empty());
        REQUIRE(groups_for_entity.size() <= 10);// Should be in ~10 groups
    }
}

TEST_CASE("EntityGroupManager v2 [Step 2.4a] - Per-group edit_version monotonicity and no-op invariance",
          "[entity][group][manager][step2_4a][version]") {
    EntityGroupManager manager;
    GroupId const gid = manager.createGroup("Trials", "Initial");
    REQUIRE(manager.groupEditVersion(gid) == 1U);
    REQUIRE(manager.groupEditVersion(GroupId{999}) == 0U);

    // Clearing an already-empty group or updating with identical strings does not bump edit_version
    REQUIRE(manager.clearGroup(gid));
    CHECK(manager.groupEditVersion(gid) == 1U);
    REQUIRE(manager.updateGroup(gid, "Trials", "Initial"));
    CHECK(manager.groupEditVersion(gid) == 1U);

    // Real metadata update bumps once
    REQUIRE(manager.updateGroup(gid, "Trials_v2", "Updated"));
    CHECK(manager.groupEditVersion(gid) == 2U);

    // Single insert bumps once; duplicate insert is a no-op
    REQUIRE(manager.addEntityToGroup(gid, EntityId{10}));
    CHECK(manager.groupEditVersion(gid) == 3U);
    REQUIRE_FALSE(manager.addEntityToGroup(gid, EntityId{10}));
    CHECK(manager.groupEditVersion(gid) == 3U);

    // Batch insert bumps at most once (even when adding multiple new entities)
    std::vector<EntityId> const batch{EntityId{10}, EntityId{20}, EntityId{30}};
    REQUIRE(manager.addEntitiesToGroup(gid, batch) == 2U);
    CHECK(manager.groupEditVersion(gid) == 4U);
    REQUIRE(manager.addEntitiesToGroup(gid, batch) == 0U);
    CHECK(manager.groupEditVersion(gid) == 4U);

    // Missing removal is a no-op; real removal bumps once; batch removal bumps once
    REQUIRE_FALSE(manager.removeEntityFromGroup(gid, EntityId{999}));
    CHECK(manager.groupEditVersion(gid) == 4U);
    REQUIRE(manager.removeEntityFromGroup(gid, EntityId{10}));
    CHECK(manager.groupEditVersion(gid) == 5U);
    REQUIRE(manager.removeEntitiesFromGroup(gid, {EntityId{20}, EntityId{30}}) == 2U);
    CHECK(manager.groupEditVersion(gid) == 6U);

    // Group is now empty -> clearGroup is a no-op; add one then clearGroup bumps once
    REQUIRE(manager.clearGroup(gid));
    CHECK(manager.groupEditVersion(gid) == 6U);
    REQUIRE(manager.addEntityToGroup(gid, EntityId{42}));
    CHECK(manager.groupEditVersion(gid) == 7U);
    REQUIRE(manager.clearGroup(gid));
    CHECK(manager.groupEditVersion(gid) == 8U);
}

TEST_CASE("EntityGroupManager v2 [Step 2.4a] - Mutually exclusive Condition Factors",
          "[entity][group][manager][step2_4a][condition_factor]") {
    EntityGroupManager manager;

    ConditionFactorId const choice_fid =
            manager.createConditionFactor("Choice", "Trial lick direction");
    REQUIRE(choice_fid.isValid());
    REQUIRE(manager.hasConditionFactor(choice_fid));
    CHECK(manager.factorEditVersion(choice_fid) == 1U);

    GroupId const lick_left = manager.createFactorLevelGroup(choice_fid, "Lick_Left");
    GroupId const lick_right = manager.createFactorLevelGroup(choice_fid, "Lick_Right");
    GroupId const scratch = manager.createGroup("Flagged_Trials");
    REQUIRE(lick_left.isValid());
    REQUIRE(lick_right.isValid());
    CHECK(manager.getFactorForGroup(lick_left) == choice_fid);
    CHECK(manager.getFactorForGroup(lick_right) == choice_fid);
    CHECK(manager.getFactorForGroup(scratch) == ConditionFactorId{0});

    EntityId const trial_1{101};
    EntityId const trial_2{102};
    EntityId const trial_3{103};

    REQUIRE(manager.addEntitiesToGroup(lick_left, std::vector<EntityId>{trial_1, trial_2}) == 2U);
    REQUIRE(manager.addEntityToGroup(lick_right, trial_3));
    REQUIRE(manager.addEntityToGroup(scratch, trial_2));

    CHECK(manager.getEntityFactorLevel(choice_fid, trial_1) == lick_left);
    CHECK(manager.getEntityFactorLevel(choice_fid, trial_2) == lick_left);
    CHECK(manager.getEntityFactorLevel(choice_fid, trial_3) == lick_right);

    std::uint32_t const left_v_before = manager.groupEditVersion(lick_left);
    std::uint32_t const right_v_before = manager.groupEditVersion(lick_right);
    std::uint32_t const scratch_v_before = manager.groupEditVersion(scratch);
    std::uint32_t const fac_v_before = manager.factorEditVersion(choice_fid);

    // Moving trial_2 to Lick_Right automatically evicts it from Lick_Left, leaves unrelated Scratchpad intact,
    // and bumps edit_version on Lick_Left, Lick_Right, and Choice factor!
    REQUIRE(manager.addEntityToGroup(lick_right, trial_2));
    CHECK_FALSE(manager.isEntityInGroup(lick_left, trial_2));
    CHECK(manager.isEntityInGroup(lick_right, trial_2));
    CHECK(manager.isEntityInGroup(scratch, trial_2));
    CHECK(manager.getEntityFactorLevel(choice_fid, trial_2) == lick_right);
    CHECK(manager.groupEditVersion(lick_left) == left_v_before + 1U);
    CHECK(manager.groupEditVersion(lick_right) == right_v_before + 1U);
    CHECK(manager.groupEditVersion(scratch) == scratch_v_before);
    CHECK(manager.factorEditVersion(choice_fid) == fac_v_before + 1U);

    // Attaching an existing Scratchpad group containing trial_1 as a third level ("No_Go") evicts trial_1 from Lick_Left
    GroupId const no_go = manager.createGroup("No_Go");
    REQUIRE(manager.addEntityToGroup(no_go, trial_1));
    REQUIRE(manager.attachGroupToFactor(choice_fid, no_go));
    CHECK_FALSE(manager.isEntityInGroup(lick_left, trial_1));
    CHECK(manager.getEntityFactorLevel(choice_fid, trial_1) == no_go);

    // Detaching No_Go restores it to Scratchpad while keeping its members
    REQUIRE(manager.detachGroupFromFactor(no_go));
    auto const no_go_desc = manager.getGroupDescriptor(no_go);
    REQUIRE(no_go_desc.has_value());
    CHECK(no_go_desc->role == GroupRole::Scratchpad);    // NOLINT(bugprone-unchecked-optional-access)
    CHECK(no_go_desc->factor_id == ConditionFactorId{0});// NOLINT(bugprone-unchecked-optional-access)
    CHECK(manager.isEntityInGroup(no_go, trial_1));

    // Deleting factor with delete_level_groups=false detaches remaining levels to Scratchpad
    REQUIRE(manager.deleteConditionFactor(choice_fid, /*delete_level_groups=*/false));
    CHECK_FALSE(manager.hasConditionFactor(choice_fid));
    CHECK(manager.hasGroup(lick_left));
    CHECK(manager.hasGroup(lick_right));
    CHECK(manager.getFactorForGroup(lick_right) == ConditionFactorId{0});
}

TEST_CASE("EntityGroupManager v2 [Step 2.4a] - ContainerEntity cohorts and liveness filtering",
          "[entity][group][manager][step2_4a][cohort]") {
    EntityRegistry reg;
    EntityGroupManager manager;

    EntityId const clk_id = reg.registerTimeFrame("ephys_30khz");
    EntityId const unit_1 =
            reg.registerContainer("unit_001", DM_DataType::DigitalEvent, clk_id);
    EntityId const unit_2 =
            reg.registerContainer("unit_002", DM_DataType::DigitalEvent, clk_id);
    EntityId const unit_3 =
            reg.registerContainer("unit_003", DM_DataType::DigitalEvent, clk_id);
    EntityId const pts_cid =
            reg.registerContainer("dlc_nose", DM_DataType::Points, clk_id);
    EntityId const spike_elem =
            reg.mintElementId(unit_1, EntityKind::EventEntity);

    GroupId const cohort = manager.createContainerCohort(
            "Probe_A_Units", DM_DataType::DigitalEvent, "Simultaneously recorded Kilosort units");
    auto const desc = manager.getGroupDescriptor(cohort);
    REQUIRE(desc.has_value());
    CHECK(desc->role == GroupRole::ContainerCohort);           // NOLINT(bugprone-unchecked-optional-access)
    CHECK(desc->cohort_data_type == DM_DataType::DigitalEvent);// NOLINT(bugprone-unchecked-optional-access)

    // ContainerCohorts cannot be attached to a ConditionFactor
    ConditionFactorId const fid = manager.createConditionFactor("Factor");
    CHECK_FALSE(manager.attachGroupToFactor(fid, cohort));

    // Add 3 DigitalEvent containers + 1 wrong-type Points container + 1 non-container EventEntity
    (void) manager.addEntitiesToGroup(
            cohort, std::vector<EntityId>{unit_3, unit_1, pts_cid, spike_elem, unit_2});

    // resolveLiveCohortContainers filters to live ContainerEntity members of DM_DataType::DigitalEvent
    CHECK(manager.resolveLiveCohortContainers(cohort, reg) ==
          std::vector<EntityId>{unit_1, unit_2, unit_3});
    CHECK(manager.resolveLiveCohortKeys(cohort, reg) ==
          std::vector<std::string>{"unit_001", "unit_002", "unit_003"});

    // O(1) rename updates resolveLiveCohortKeys immediately; markDeleted drops tombstoned container
    REQUIRE(reg.renameContainer(unit_2, "unit_002_curated"));
    reg.markDeleted(unit_1);
    CHECK(manager.resolveLiveCohortContainers(cohort, reg) ==
          std::vector<EntityId>{unit_2, unit_3});
    CHECK(manager.resolveLiveCohortKeys(cohort, reg) ==
          std::vector<std::string>{"unit_002_curated", "unit_003"});

    // General getLiveEntitiesInGroup drops tombstoned unit_1 while keeping remaining live handles
    CHECK(manager.getLiveEntitiesInGroup(cohort, reg) ==
          std::vector<EntityId>{unit_2, unit_3, pts_cid, spike_elem});
}

TEST_CASE("EntityGroupManager v2 [Step 2.4a & Step 3.3] - Container-authoritative logical JSON export/import",
          "[entity][group][manager][step2_4a][step3_3][json]") {
    struct MockContainerCoordResolver final : IElementCoordinateResolver {
        explicit MockContainerCoordResolver(EntityRegistry & reg) noexcept
            : m_reg(&reg) {}

        struct Entry {
            EntityId container_id{0};
            EntityKind kind{EntityKind::PointEntity};
            TimeFrameIndex frame{0};
            std::int32_t local_index{0};
            EntityId element_id{0};
        };
        EntityRegistry * m_reg{nullptr};
        std::vector<Entry> m_entries;

        void bind(EntityId cid, EntityKind kind, std::int64_t frame, std::int32_t ord, EntityId eid) {
            m_entries.push_back(Entry{
                    .container_id = cid,
                    .kind = kind,
                    .frame = TimeFrameIndex{frame},
                    .local_index = ord,
                    .element_id = eid});
        }

        [[nodiscard]] EntityRegistry const * entityRegistry() const noexcept override { return m_reg; }
        [[nodiscard]] EntityRegistry * mutableEntityRegistry() const noexcept override { return m_reg; }

        [[nodiscard]] std::optional<DiscreteElementLogicalCoord>
        describeLiveElement(EntityId owner_container_id, EntityId element_id) const override {
            for (Entry const & e: m_entries) {
                if (e.container_id == owner_container_id && e.element_id == element_id) {
                    return DiscreteElementLogicalCoord{
                            .storage_frame_index = e.frame,
                            .local_index = e.local_index};
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] EntityId findLiveElementByCoord(
                EntityId owner_container_id,
                EntityKind expected_kind,
                TimeFrameIndex storage_frame_index,
                std::int32_t local_index) const override {
            for (Entry const & e: m_entries) {
                if (e.container_id == owner_container_id &&
                    e.kind == expected_kind &&
                    e.frame == storage_frame_index &&
                    e.local_index == local_index) {
                    return e.element_id;
                }
            }
            return EntityId{0};
        }
    };

    EntityRegistry reg1;
    MockContainerCoordResolver provider1(reg1);
    EntityGroupManager gm1;

    EntityId const clk1 = reg1.registerTimeFrame("cam_clk");
    EntityId const pts1 = reg1.registerContainer("whisker_pts", DM_DataType::Points, clk1);
    EntityId const u1 = reg1.registerContainer("unit_a", DM_DataType::DigitalEvent, clk1);
    EntityId const u2 = reg1.registerContainer("unit_b", DM_DataType::DigitalEvent, clk1);
    EntityId const u_deleted = reg1.registerContainer("unit_dead", DM_DataType::DigitalEvent, clk1);

    EntityId const p_t5_0 = reg1.mintElementId(pts1, EntityKind::PointEntity);
    EntityId const p_t5_1 = reg1.mintElementId(pts1, EntityKind::PointEntity);
    EntityId const p_t9_0 = reg1.mintElementId(pts1, EntityKind::PointEntity);
    provider1.bind(pts1, EntityKind::PointEntity, 5, 0, p_t5_0);
    provider1.bind(pts1, EntityKind::PointEntity, 5, 1, p_t5_1);
    provider1.bind(pts1, EntityKind::PointEntity, 9, 0, p_t9_0);
    EntityId const t_frame_12 = reg1.ensureTimeEntityId(clk1, TimeFrameIndex{12});
    EntityId const t_frame_20 = reg1.ensureTimeEntityId(clk1, TimeFrameIndex{20});

    // Tombstone u_deleted before export so we verify dead handles are pruned
    reg1.markDeleted(u_deleted);

    GroupId const scratch_g = gm1.createGroup("Curated_Points", "Manual triage");
    (void) gm1.addEntitiesToGroup(scratch_g, std::vector<EntityId>{p_t5_0, p_t5_1, p_t9_0});

    ConditionFactorId const choice_f = gm1.createConditionFactor("Choice", "Behavioral outcome");
    GroupId const left_g = gm1.createFactorLevelGroup(choice_f, "Lick_Left");
    GroupId const right_g = gm1.createFactorLevelGroup(choice_f, "Lick_Right");
    REQUIRE(gm1.addEntityToGroup(left_g, t_frame_12));
    REQUIRE(gm1.addEntityToGroup(right_g, t_frame_20));

    GroupId const cohort_g =
            gm1.createContainerCohort("Units", DM_DataType::DigitalEvent, "Population");
    (void) gm1.addEntitiesToGroup(cohort_g, std::vector<EntityId>{u1, u2, u_deleted});

    std::string const exported_json = gm1.exportGroupsToJson(provider1);
    REQUIRE_FALSE(exported_json.empty());
    CHECK(exported_json.find("\"DigitalEvent\"") != std::string::npos);
    CHECK(exported_json.find("\"ContainerCohort\"") != std::string::npos);

    // Build a fresh session (reg2, provider2, gm2) with a large ID offset so every numeric EntityId differs,
    // and intentionally omit p_t9_0 to simulate a point deleted from disk between sessions!
    EntityRegistry reg2;
    MockContainerCoordResolver provider2(reg2);
    for (int i = 0; i < 50; ++i) {
        (void) reg2.mintElementId("padding_noise", EntityKind::MaskEntity);
    }
    EntityId const clk2 = reg2.registerTimeFrame("cam_clk");
    EntityId const pts2 = reg2.registerContainer("whisker_pts", DM_DataType::Points, clk2);
    EntityId const u1_s2 = reg2.registerContainer("unit_a", DM_DataType::DigitalEvent, clk2);
    EntityId const u2_s2 = reg2.registerContainer("unit_b", DM_DataType::DigitalEvent, clk2);
    REQUIRE(pts2 != pts1);
    REQUIRE(u1_s2 != u1);

    EntityId const p2_t5_0 = reg2.mintElementId(pts2, EntityKind::PointEntity);
    EntityId const p2_t5_1 = reg2.mintElementId(pts2, EntityKind::PointEntity);
    provider2.bind(pts2, EntityKind::PointEntity, 5, 0, p2_t5_0);
    provider2.bind(pts2, EntityKind::PointEntity, 5, 1, p2_t5_1);
    // Note: p_t9_0 is intentionally NOT present in provider2, and TimeEntities 12 & 20 are NOT pre-registered!
    std::size_t const slots_before_import = reg2.slotCount();

    EntityGroupManager gm2;
    // Invalid JSON leaves gm2 untouched and fails cleanly
    CHECK_FALSE(gm2.importGroupsFromJson(provider2, "{not valid json", /*clear_existing=*/true).success);

    GroupImportResult const imp =
            gm2.importGroupsFromJson(provider2, exported_json, /*clear_existing=*/true);
    INFO(imp.error_message);
    REQUIRE(imp.success);
    CHECK(imp.factors_imported == 1U);
    CHECK(imp.groups_imported == 4U);
    // Resolved: p2_t5_0, p2_t5_1 (2 points) + t_frame_12, t_frame_20 (2 TimeEntities) + u1_s2, u2_s2 (2 containers) = 6
    // Unresolved: p_t9_0 (missing on disk) = 1 (u_deleted was pruned on export!)
    CHECK(imp.members_resolved == 6U);
    CHECK(imp.members_unresolved == 1U);
    // Only the 2 lazy TimeEntities on live clock "cam_clk" were minted; missing p_t9_0 minted ZERO orphan slots!
    CHECK(reg2.slotCount() == slots_before_import + 2U);

    // Verify ConditionFactor + levels + ContainerCohort + Scratchpad resolved to session-2 EntityIds
    auto const factors2 = gm2.getAllConditionFactors();
    REQUIRE(factors2.size() == 1U);
    CHECK(factors2[0].name == "Choice");
    REQUIRE(factors2[0].level_group_ids.size() == 2U);

    EntityId const t2_frame_12 = reg2.findTimeEntityId(clk2, TimeFrameIndex{12});
    EntityId const t2_frame_20 = reg2.findTimeEntityId(clk2, TimeFrameIndex{20});
    REQUIRE(t2_frame_12.isValid());
    REQUIRE(t2_frame_20.isValid());
    CHECK(gm2.getEntityFactorLevel(factors2[0].id, t2_frame_12) ==
          factors2[0].level_group_ids[0]);
    CHECK(gm2.getEntityFactorLevel(factors2[0].id, t2_frame_20) ==
          factors2[0].level_group_ids[1]);

    for (GroupDescriptor const & d: gm2.getAllGroupDescriptors()) {
        if (d.name == "Curated_Points") {
            CHECK(d.role == GroupRole::Scratchpad);
            CHECK(gm2.getLiveEntitiesInGroup(d.id, reg2) ==
                  std::vector<EntityId>{p2_t5_0, p2_t5_1});
        } else if (d.name == "Units") {
            CHECK(d.role == GroupRole::ContainerCohort);
            CHECK(d.cohort_data_type == DM_DataType::DigitalEvent);
            CHECK(gm2.resolveLiveCohortContainers(d.id, reg2) ==
                  std::vector<EntityId>{u1_s2, u2_s2});
        }
    }
}

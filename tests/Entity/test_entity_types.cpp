/**
 * @file test_entity_types.cpp
 * @brief Unit tests for EntityId, GroupId, ConditionFactorId, VersionedEntityId, and EntityKind.
 */

#include <catch2/catch_test_macros.hpp>

#include "Entity/EntityTypes.hpp"

#include <limits>
#include <set>
#include <sstream>
#include <type_traits>
#include <unordered_set>

static_assert(sizeof(EntityId) == sizeof(std::uint64_t));
static_assert(sizeof(GroupId) == sizeof(std::uint64_t));
static_assert(sizeof(ConditionFactorId) == sizeof(std::uint64_t));
static_assert(std::is_trivially_copyable_v<EntityId>);
static_assert(std::is_trivially_copyable_v<GroupId>);
static_assert(std::is_trivially_copyable_v<ConditionFactorId>);
static_assert(std::is_trivially_copyable_v<VersionedEntityId>);
static_assert(!EntityId{}.isValid());
static_assert(EntityId{1}.isValid());
static_assert(!GroupId{}.isValid());
static_assert(GroupId{1}.isValid());
static_assert(!ConditionFactorId{}.isValid());
static_assert(ConditionFactorId{1}.isValid());
static_assert(!std::is_convertible_v<std::uint64_t, EntityId>);
static_assert(!std::is_convertible_v<std::uint64_t, GroupId>);
static_assert(!std::is_convertible_v<std::uint64_t, ConditionFactorId>);
static_assert(!std::is_convertible_v<EntityId, GroupId>);
static_assert(!std::is_convertible_v<GroupId, EntityId>);
static_assert(!std::is_convertible_v<GroupId, ConditionFactorId>);
static_assert(!std::is_convertible_v<ConditionFactorId, GroupId>);
static_assert(!std::is_convertible_v<EntityId, ConditionFactorId>);
static_assert(!VersionedEntityId{}.isValid());
static_assert(VersionedEntityId{.id = EntityId{1}, .version = 1U}.isValid());
static_assert(VersionedEntityId{.id = EntityId{1}, .version = 2U} < VersionedEntityId{.id = EntityId{1}, .version = 3U});
static_assert(VersionedEntityId{.id = EntityId{1}, .version = 99U} < VersionedEntityId{.id = EntityId{2}, .version = 1U});

static_assert(isDiscreteElementEntityKind(EntityKind::PointEntity));
static_assert(isDiscreteElementEntityKind(EntityKind::LineEntity));
static_assert(isDiscreteElementEntityKind(EntityKind::EventEntity));
static_assert(isDiscreteElementEntityKind(EntityKind::IntervalEntity));
static_assert(isDiscreteElementEntityKind(EntityKind::MaskEntity));
static_assert(!isDiscreteElementEntityKind(EntityKind::TimeEntity));
static_assert(!isDiscreteElementEntityKind(EntityKind::ContainerEntity));
static_assert(!isDiscreteElementEntityKind(EntityKind::TimeFrameEntity));

static_assert(!isContainerLevelEntityKind(EntityKind::PointEntity));
static_assert(!isContainerLevelEntityKind(EntityKind::LineEntity));
static_assert(!isContainerLevelEntityKind(EntityKind::EventEntity));
static_assert(!isContainerLevelEntityKind(EntityKind::IntervalEntity));
static_assert(!isContainerLevelEntityKind(EntityKind::MaskEntity));
static_assert(!isContainerLevelEntityKind(EntityKind::TimeEntity));
static_assert(isContainerLevelEntityKind(EntityKind::ContainerEntity));
static_assert(isContainerLevelEntityKind(EntityKind::TimeFrameEntity));

consteval bool verifyEntityKindStringRoundTrip() {
    for (EntityKind const kind: kAllEntityKinds) {
        auto const parsed = entityKindFromString(entityKindToString(kind));
        if (!parsed.has_value() || *parsed != kind) {
            return false;
        }
    }
    return !entityKindFromString("").has_value() &&
           !entityKindFromString("UnknownEntityKind").has_value();
}
static_assert(verifyEntityKindStringRoundTrip());

consteval bool verifyContainerOriginStringRoundTrip() {
    for (ContainerOrigin const origin: kAllContainerOrigins) {
        auto const parsed = containerOriginFromString(containerOriginToString(origin));
        if (!parsed.has_value() || *parsed != origin) {
            return false;
        }
    }
    return !containerOriginFromString("").has_value() &&
           !containerOriginFromString("UnknownContainerOrigin").has_value();
}
static_assert(verifyContainerOriginStringRoundTrip());

TEST_CASE("EntityTypes - EntityKind enum values and helpers", "[entitytypes][enum]") {
    REQUIRE(static_cast<std::uint8_t>(EntityKind::PointEntity) == 0);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::LineEntity) == 1);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::EventEntity) == 2);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::IntervalEntity) == 3);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::MaskEntity) == 4);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::TimeEntity) == 5);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::ContainerEntity) == 6);
    REQUIRE(static_cast<std::uint8_t>(EntityKind::TimeFrameEntity) == 7);

    REQUIRE(entityKindToString(EntityKind::PointEntity) == "PointEntity");
    REQUIRE(entityKindToString(EntityKind::LineEntity) == "LineEntity");
    REQUIRE(entityKindToString(EntityKind::EventEntity) == "EventEntity");
    REQUIRE(entityKindToString(EntityKind::IntervalEntity) == "IntervalEntity");
    REQUIRE(entityKindToString(EntityKind::MaskEntity) == "MaskEntity");
    REQUIRE(entityKindToString(EntityKind::TimeEntity) == "TimeEntity");
    REQUIRE(entityKindToString(EntityKind::ContainerEntity) == "ContainerEntity");
    REQUIRE(entityKindToString(EntityKind::TimeFrameEntity) == "TimeFrameEntity");

    for (EntityKind const kind: kAllEntityKinds) {
        REQUIRE(entityKindFromString(entityKindToString(kind)) == kind);
    }
    REQUIRE_FALSE(entityKindFromString("UnknownEntityKind").has_value());

    REQUIRE(containerOriginToString(ContainerOrigin::ManualInMemory) == "ManualInMemory");
    REQUIRE(containerOriginToString(ContainerOrigin::LoadedFromFile) == "LoadedFromFile");
    REQUIRE(containerOriginToString(ContainerOrigin::Synthesized) == "Synthesized");
    REQUIRE(containerOriginToString(ContainerOrigin::Derived) == "Derived");
    for (ContainerOrigin const origin: kAllContainerOrigins) {
        REQUIRE(containerOriginFromString(containerOriginToString(origin)) == origin);
    }
    REQUIRE_FALSE(containerOriginFromString("UnknownContainerOrigin").has_value());
}

TEST_CASE("EntityTypes - EntityId strong type, ordering, and hashing", "[entitytypes][entityid]") {
    auto id = EntityId(0);
    REQUIRE_FALSE(id.isValid());

    id = EntityId(12345);
    REQUIRE(id.isValid());
    REQUIRE(id == EntityId(12345));
    REQUIRE(id != EntityId(12346));
    REQUIRE(id < EntityId(12346));
    REQUIRE(EntityId(12346) > id);

    id = EntityId(std::numeric_limits<std::uint64_t>::max());
    REQUIRE(id == EntityId(std::numeric_limits<std::uint64_t>::max()));

    std::unordered_set<EntityId> id_set;
    id_set.insert(EntityId{1});
    id_set.insert(EntityId{2});
    id_set.insert(EntityId{1});
    REQUIRE(id_set.size() == 2);
}

TEST_CASE("EntityTypes - GroupId and ConditionFactorId strong types, ordering, hashing, and streaming",
          "[entitytypes][groupid][conditionfactorid]") {
    GroupId const g_zero{};
    REQUIRE_FALSE(g_zero.isValid());
    REQUIRE(g_zero.id == 0U);

    GroupId const g1{7};
    GroupId const g2{8};
    REQUIRE(g1.isValid());
    REQUIRE(g1 == GroupId{7});
    REQUIRE(g1 != g2);
    REQUIRE(g1 < g2);

    std::unordered_set<GroupId> group_set{g1, g2, GroupId{7}};
    REQUIRE(group_set.size() == 2U);
    REQUIRE(group_set.contains(g1));

    ConditionFactorId const f_zero{};
    REQUIRE_FALSE(f_zero.isValid());
    REQUIRE(f_zero.id == 0U);

    ConditionFactorId const f1{3};
    ConditionFactorId const f2{5};
    REQUIRE(f1.isValid());
    REQUIRE(f1 == ConditionFactorId{3});
    REQUIRE(f1 != f2);
    REQUIRE(f1 < f2);

    std::unordered_set<ConditionFactorId> factor_set{f1, f2, ConditionFactorId{3}};
    REQUIRE(factor_set.size() == 2U);
    REQUIRE(factor_set.contains(f1));

    std::ostringstream oss;
    oss << g1 << ":" << f1;
    REQUIRE(oss.str() == "7:3");
}

TEST_CASE("EntityTypes - VersionedEntityId construction, ordering, and hashing",
          "[entitytypes][versioned_entity_id]") {
    VersionedEntityId const empty{};
    REQUIRE_FALSE(empty.isValid());
    REQUIRE(empty.id == EntityId{0});
    REQUIRE(empty.version == 0U);

    VersionedEntityId const v1{.id = EntityId{42}, .version = 1U};
    VersionedEntityId const v2{.id = EntityId{42}, .version = 2U};
    VersionedEntityId const other_entity{.id = EntityId{43}, .version = 1U};

    REQUIRE(v1.isValid());
    REQUIRE(v1 == VersionedEntityId{EntityId{42}, 1U});
    REQUIRE(v1 != v2);
    REQUIRE(v1 < v2);
    REQUIRE(v2 < other_entity);

    std::set<VersionedEntityId> const ordered{other_entity, v2, v1};
    REQUIRE(ordered.size() == 3);
    REQUIRE(*ordered.begin() == v1);

    std::unordered_set<VersionedEntityId> unordered;
    unordered.insert(v1);
    unordered.insert(v2);
    unordered.insert(other_entity);
    unordered.insert(VersionedEntityId{.id = EntityId{42}, .version = 1U});
    REQUIRE(unordered.size() == 3);
    REQUIRE(unordered.contains(v1));
    REQUIRE(unordered.contains(v2));
    REQUIRE(unordered.contains(other_entity));
}

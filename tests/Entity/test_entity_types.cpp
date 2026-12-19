/**
 * @file test_entity_types.cpp
 * @brief Unit tests for EntityId, VersionedEntityId, and EntityKind types.
 */

#include <catch2/catch_test_macros.hpp>

#include "Entity/EntityTypes.hpp"

#include <limits>
#include <set>
#include <type_traits>
#include <unordered_set>

static_assert(sizeof(EntityId) == sizeof(std::uint64_t));
static_assert(std::is_trivially_copyable_v<EntityId>);
static_assert(std::is_trivially_copyable_v<VersionedEntityId>);
static_assert(!EntityId{}.isValid());
static_assert(EntityId{1}.isValid());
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

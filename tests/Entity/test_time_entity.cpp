/**
 * @file test_time_entity.cpp
 * @brief Unit tests for dedicated sparse TimeEntity interning and lookup in EntityRegistry.
 */
#include <catch2/catch_test_macros.hpp>

#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <unordered_set>
#include <vector>

TEST_CASE("TimeEntity - ensureTimeEntityId returns same ID for same (TimeKey, index)", "[entity][time]") {
    EntityRegistry registry;

    TimeFrameIndex const idx(500);
    EntityId const id1 = registry.ensureTimeEntityId("camera", idx);
    EntityId const id2 = registry.ensureTimeEntityId("camera", idx);

    REQUIRE(id1 == id2);
}

TEST_CASE("TimeEntity - different TimeKeys produce different IDs for same index", "[entity][time]") {
    EntityRegistry registry;

    TimeFrameIndex const idx(100);
    EntityId const id_camera = registry.ensureTimeEntityId("camera", idx);
    EntityId const id_ephys = registry.ensureTimeEntityId("ephys", idx);

    REQUIRE(id_camera != id_ephys);
}

TEST_CASE("TimeEntity - different indices produce different IDs for same TimeKey", "[entity][time]") {
    EntityRegistry registry;

    EntityId const id1 = registry.ensureTimeEntityId("camera", TimeFrameIndex(0));
    EntityId const id2 = registry.ensureTimeEntityId("camera", TimeFrameIndex(1));
    EntityId const id3 = registry.ensureTimeEntityId("camera", TimeFrameIndex(999));

    REQUIRE(id1 != id2);
    REQUIRE(id2 != id3);
    REQUIRE(id1 != id3);
}

TEST_CASE("TimeEntity - findLiveTimeEntity fields are correct", "[entity][time]") {
    EntityRegistry registry;

    TimeFrameIndex const idx(750);
    EntityId const id = registry.ensureTimeEntityId("camera", idx);

    auto const loc = registry.findLiveTimeEntity(id);
    REQUIRE(loc.has_value());
    REQUIRE(loc->clock_key_id == registry.findInternedKeyId("camera"));
    REQUIRE(loc->frame_index == TimeFrameIndex{750});
}

TEST_CASE("TimeEntity - does not collide with discrete EntityKinds at same key", "[entity][time]") {
    EntityRegistry registry;

    TimeFrameIndex const idx(200);
    EntityId const time_id = registry.ensureTimeEntityId("data1", idx);
    EntityId const point_id = registry.mintElementId("data1", EntityKind::PointEntity);
    EntityId const line_id = registry.mintElementId("data1", EntityKind::LineEntity);

    REQUIRE(time_id != point_id);
    REQUIRE(time_id != line_id);
    REQUIRE(point_id != line_id);
}

TEST_CASE("TimeEntity - clear removes time entities", "[entity][time]") {
    EntityRegistry registry;

    EntityId const id = registry.ensureTimeEntityId("camera", TimeFrameIndex(42));
    REQUIRE(registry.findLiveTimeEntity(id).has_value());

    registry.clear();

    REQUIRE_FALSE(registry.findLiveTimeEntity(id).has_value());
    REQUIRE_FALSE(registry.getHistorical(id).has_value());

    EntityId const new_id = registry.ensureTimeEntityId("camera", TimeFrameIndex(42));
    REQUIRE(new_id == EntityId(1));
}

TEST_CASE("TimeEntity - bulk registration produces unique sequential IDs", "[entity][time]") {
    EntityRegistry registry;

    constexpr int count = 100;
    std::vector<EntityId> ids(static_cast<std::size_t>(count), EntityId{0});
    registry.ensureSequentialTimeEntityIds("camera", TimeFrameIndex(0), ids);

    std::unordered_set<EntityId> const unique_ids(ids.begin(), ids.end());
    REQUIRE(unique_ids.size() == count);

    for (int i = 0; i < count; ++i) {
        EntityId const id = registry.ensureTimeEntityId("camera", TimeFrameIndex(i));
        REQUIRE(id == ids[static_cast<std::size_t>(i)]);
        REQUIRE(registry.findTimeEntityId("camera", TimeFrameIndex(i)) == id);
    }
}

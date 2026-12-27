/**
 * @file LineDrawOperations.test.cpp
 * @brief Unit tests for Media Viewer line draw commit helpers
 */

#include "Core/LineDrawOperations.hpp"

#include "CoreGeometry/lines.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

namespace {

LineData makeLineData(int num_frames, EntityRegistry & registry) {
    LineData line_data;
    line_data.setTimeFrame(createLinearTimeFrame(static_cast<std::size_t>(num_frames)));
    line_data.setIdentityContext("test_lines", &registry);
    return line_data;
}

}// namespace

TEST_CASE("commitNewLineAtTime creates entity on empty frame", "[LineDrawOperations]") {
    EntityRegistry registry;
    LineData line_data = makeLineData(100, registry);

    Line2D const line({Point2D<float>{10.0f, 20.0f}});
    auto const entity_id =
            commitNewLineAtTime(line_data, ClockTicks{5}, line, NotifyObservers::No);
    REQUIRE(entity_id.has_value());
    REQUIRE(line_data.getTotalEntryCount() == 1);
    REQUIRE(entityExistsAtTime(line_data, entity_id.value(), ClockTicks{5}));
}

TEST_CASE("commitNewLineAtTime supports multiple lines on same frame", "[LineDrawOperations]") {
    EntityRegistry registry;
    LineData line_data = makeLineData(100, registry);

    auto const first_id =
            commitNewLineAtTime(line_data,
                                ClockTicks{7},
                                Line2D({Point2D<float>{1.0f, 2.0f}}),
                                NotifyObservers::No);
    auto const second_id =
            commitNewLineAtTime(line_data,
                                ClockTicks{7},
                                Line2D({Point2D<float>{3.0f, 4.0f}}),
                                NotifyObservers::No);

    REQUIRE(first_id.has_value());
    REQUIRE(second_id.has_value());
    REQUIRE(first_id.value() != second_id.value());
    REQUIRE(line_data.getTotalEntryCount() == 2);
}

TEST_CASE("entityExistsAtTime matches entity frame", "[LineDrawOperations]") {
    EntityRegistry registry;
    LineData line_data = makeLineData(100, registry);

    auto const entity_id =
            commitNewLineAtTime(line_data,
                                ClockTicks{3},
                                Line2D({Point2D<float>{0.0f, 0.0f}}),
                                NotifyObservers::No);
    REQUIRE(entity_id.has_value());
    REQUIRE(entityExistsAtTime(line_data, entity_id.value(), ClockTicks{3}));
    REQUIRE_FALSE(entityExistsAtTime(line_data, entity_id.value(), ClockTicks{4}));
}

TEST_CASE("commitNewLineAtTime and entityExistsAtTime resolve non-unit ClockTicks stride", "[LineDrawOperations]") {
    EntityRegistry registry;
    LineData line_data;
    line_data.setTimeFrame(std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30}));
    line_data.setIdentityContext("test_lines", &registry);

    auto const entity_id =
            commitNewLineAtTime(line_data,
                                ClockTicks{20},
                                Line2D({Point2D<float>{5.0f, 6.0f}}),
                                NotifyObservers::No);
    REQUIRE(entity_id.has_value());
    REQUIRE(entityExistsAtTime(line_data, entity_id.value(), ClockTicks{20}));
    // Nearest-clock resolution matches nearby timestamp between frames
    REQUIRE(entityExistsAtTime(line_data, entity_id.value(), ClockTicks{22}));
    REQUIRE_FALSE(entityExistsAtTime(line_data, entity_id.value(), ClockTicks{10}));
}

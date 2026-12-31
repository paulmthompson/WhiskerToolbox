/**
 * @file test_phase1_3_4_reductions_transforms.test.cpp
 * @brief Unit and gather-integration tests for `IntervalRangeReductions`, `EventPresence`, and `LineLength`.
 */

#include "TransformsV2/algorithms/LineLength/LineLength.hpp"
#include "TransformsV2/algorithms/RangeReductions/EventRangeReductions.hpp"
#include "TransformsV2/algorithms/RangeReductions/IntervalRangeReductions.hpp"

#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"

#include "../fixtures/GatherAlignmentFixtures.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "DigitalTimeSeries/EventWithId.hpp"

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <any>
#include <cmath>
#include <memory>
#include <span>
#include <utility>
#include <vector>

using namespace Neuralyzer::Transforms::V2::RangeReductions;
using namespace Neuralyzer::Transforms::V2::Examples;
using Catch::Matchers::WithinAbs;
using Neuralyzer::Gather::gatherAndExecutePipeline;

namespace {

using Neuralyzer::Test::GatherFixtures::createIdentityTimeFrameForMax;

void setDefaultIdentityTimeFrame(DataManager & dm, int64_t const max_time) {
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(max_time), true));
}

std::shared_ptr<DigitalIntervalSeries> createIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> vec;
    vec.reserve(intervals.size());
    int64_t max_time = 0;
    for (auto const & [s, e]: intervals) {
        vec.emplace_back(TimeFrameIndex(s), TimeFrameIndex(e));
        max_time = std::max({max_time, s, e});
    }
    auto series = std::make_shared<DigitalIntervalSeries>(vec);
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

std::shared_ptr<DigitalEventSeries> createEventSeries(std::vector<int64_t> const & times) {
    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(times.size());
    int64_t max_time = 0;
    for (auto const t: times) {
        event_times.emplace_back(t);
        max_time = std::max(max_time, t);
    }
    auto series = std::make_shared<DigitalEventSeries>(std::move(event_times));
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

}// namespace

// =============================================================================
// Section A: IntervalRangeReductions — standalone function tests
// =============================================================================

TEST_CASE("IntervalCount — counts intervals in span", "[IntervalReductions]") {
    std::vector<IntervalWithId> const data{
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}, EntityId{0}},
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(50)}, EntityId{1}},
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(60), TimeFrameIndex(90)}, EntityId{2}}};
    std::span<IntervalWithId const> const span{data};

    CHECK(intervalCount(span) == 3);
}

TEST_CASE("IntervalCount — empty span returns zero", "[IntervalReductions]") {
    std::span<IntervalWithId const> const empty;
    CHECK(intervalCount(empty) == 0);
}

TEST_CASE("IntervalStartExtract — returns start of first interval", "[IntervalReductions]") {
    std::vector<IntervalWithId> const data{
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(200)}, EntityId{0}},
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(300), TimeFrameIndex(400)}, EntityId{1}}};
    std::span<IntervalWithId const> const span{data};

    CHECK_THAT(intervalStartExtract(span), WithinAbs(100.0f, 1e-5));
}

TEST_CASE("IntervalStartExtract — empty span returns NaN", "[IntervalReductions]") {
    std::span<IntervalWithId const> const empty;
    CHECK(std::isnan(intervalStartExtract(empty)));
}

TEST_CASE("IntervalEndExtract — returns end of first interval", "[IntervalReductions]") {
    std::vector<IntervalWithId> const data{
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(100), TimeFrameIndex(200)}, EntityId{0}},
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(300), TimeFrameIndex(400)}, EntityId{1}}};
    std::span<IntervalWithId const> const span{data};

    CHECK_THAT(intervalEndExtract(span), WithinAbs(200.0f, 1e-5));
}

TEST_CASE("IntervalEndExtract — empty span returns NaN", "[IntervalReductions]") {
    std::span<IntervalWithId const> const empty;
    CHECK(std::isnan(intervalEndExtract(empty)));
}

TEST_CASE("IntervalSourceIndex — returns entity ID of first interval", "[IntervalReductions]") {
    std::vector<IntervalWithId> const data{
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}, EntityId{42}},
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(50)}, EntityId{99}}};
    std::span<IntervalWithId const> const span{data};

    CHECK(intervalSourceIndex(span) == 42);
}

TEST_CASE("IntervalSourceIndex — empty span returns -1", "[IntervalReductions]") {
    std::span<IntervalWithId const> const empty;
    CHECK(intervalSourceIndex(empty) == -1);
}

TEST_CASE("IntervalCount — single interval", "[IntervalReductions]") {
    std::vector<IntervalWithId> const data{
            IntervalWithId{TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(100)}, EntityId{5}}};
    std::span<IntervalWithId const> const span{data};

    CHECK(intervalCount(span) == 1);
    CHECK_THAT(intervalStartExtract(span), WithinAbs(0.0f, 1e-5));
    CHECK_THAT(intervalEndExtract(span), WithinAbs(100.0f, 1e-5));
    CHECK(intervalSourceIndex(span) == 5);
}

// =============================================================================
// Section B: EventPresence reduction
// =============================================================================

TEST_CASE("EventPresence — returns 1 when events exist", "[EventPresence]") {
    std::vector<ClockTicksWithId> const data{
            ClockTicksWithId{ClockTicks{10}, EntityId{0}},
            ClockTicksWithId{ClockTicks{20}, EntityId{0}}};
    std::span<ClockTicksWithId const> const span{data};

    CHECK(eventPresence(span) == 1);
}

TEST_CASE("EventPresence — returns 0 when no events", "[EventPresence]") {
    std::span<ClockTicksWithId const> const empty;
    CHECK(eventPresence(empty) == 0);
}

TEST_CASE("EventPresence — single event returns 1", "[EventPresence]") {
    std::vector<ClockTicksWithId> const data{ClockTicksWithId{ClockTicks{5}, EntityId{0}}};
    std::span<ClockTicksWithId const> const span{data};

    CHECK(eventPresence(span) == 1);
}

// =============================================================================
// Section C: LineLength element transform
// =============================================================================

TEST_CASE("LineLength — horizontal line", "[LineLength]") {
    Line2D const line({Point2D<float>{0.0f, 0.0f}, Point2D<float>{10.0f, 0.0f}});
    CHECK_THAT(calculateLineLength(line, LineLengthParams{}), WithinAbs(10.0f, 1e-5));
}

TEST_CASE("LineLength — vertical line", "[LineLength]") {
    Line2D const line({Point2D<float>{0.0f, 0.0f}, Point2D<float>{0.0f, 5.0f}});
    CHECK_THAT(calculateLineLength(line, LineLengthParams{}), WithinAbs(5.0f, 1e-5));
}

TEST_CASE("LineLength — multi-segment line", "[LineLength]") {
    Line2D const line({Point2D<float>{0.0f, 0.0f},
                       Point2D<float>{3.0f, 0.0f},
                       Point2D<float>{3.0f, 4.0f}});
    CHECK_THAT(calculateLineLength(line, LineLengthParams{}), WithinAbs(7.0f, 1e-5));
}

TEST_CASE("LineLength — diagonal 3-4-5 triangle", "[LineLength]") {
    Line2D const line({Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}});
    CHECK_THAT(calculateLineLength(line, LineLengthParams{}), WithinAbs(5.0f, 1e-5));
}

TEST_CASE("LineLength — single point returns 0", "[LineLength]") {
    Line2D const line({Point2D<float>{1.0f, 2.0f}});
    CHECK_THAT(calculateLineLength(line, LineLengthParams{}), WithinAbs(0.0f, 1e-5));
}

TEST_CASE("LineLength — empty line returns 0", "[LineLength]") {
    Line2D const line;
    CHECK_THAT(calculateLineLength(line, LineLengthParams{}), WithinAbs(0.0f, 1e-5));
}

// =============================================================================
// Section D: GatherPipelineExecutor integration with interval/event reductions
// =============================================================================

TEST_CASE("Gather scenario — IntervalCount through gatherAndExecutePipeline",
          "[IntervalReductions][GatherPipelineExecutor]") {
    auto const source_intervals = createIntervalSeries({{10, 20}, {30, 40}, {70, 80}});
    auto const row_intervals = createIntervalSeries({{0, 50}, {60, 100}});

    Neuralyzer::Transforms::V2::TransformPipeline pipeline;
    pipeline.setRangeReductionErased("IntervalCount", std::any{});

    auto const values =
            gatherAndExecutePipeline(DataTypeVariant{source_intervals}, row_intervals, pipeline);
    REQUIRE(values.has_value());
    REQUIRE(values->size() == 2U);
    CHECK_THAT((*values)[0], WithinAbs(2.0f, 1e-5));
    CHECK_THAT((*values)[1], WithinAbs(1.0f, 1e-5));
}

TEST_CASE("Gather scenario — IntervalStartExtract and IntervalEndExtract through gatherAndExecutePipeline",
          "[IntervalReductions][GatherPipelineExecutor]") {
    auto const source_intervals = createIntervalSeries({{100, 200}, {300, 400}});
    auto const row_intervals = createIntervalSeries({{50, 250}});

    Neuralyzer::Transforms::V2::TransformPipeline start_pipe;
    start_pipe.setRangeReductionErased("IntervalStartExtract", std::any{});
    auto const starts =
            gatherAndExecutePipeline(DataTypeVariant{source_intervals}, row_intervals, start_pipe);
    REQUIRE(starts.has_value());
    REQUIRE(starts->size() == 1U);
    CHECK_THAT((*starts)[0], WithinAbs(100.0f, 1e-5));

    Neuralyzer::Transforms::V2::TransformPipeline end_pipe;
    end_pipe.setRangeReductionErased("IntervalEndExtract", std::any{});
    auto const ends =
            gatherAndExecutePipeline(DataTypeVariant{source_intervals}, row_intervals, end_pipe);
    REQUIRE(ends.has_value());
    REQUIRE(ends->size() == 1U);
    CHECK_THAT((*ends)[0], WithinAbs(200.0f, 1e-5));
}

TEST_CASE("Gather scenario — EventPresence through gatherAndExecutePipeline",
          "[EventPresence][GatherPipelineExecutor]") {
    auto const events = createEventSeries({15, 25, 75});
    auto const row_intervals = DigitalIntervalSeries::createOverlapping(
            {TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(50)},
             TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)},
             TimeFrameInterval{TimeFrameIndex(60), TimeFrameIndex(100)}},
            createIdentityTimeFrameForMax(100));

    Neuralyzer::Transforms::V2::TransformPipeline pipeline;
    pipeline.setRangeReductionErased("EventPresence", std::any{});

    auto const values = gatherAndExecutePipeline(DataTypeVariant{events}, row_intervals, pipeline);
    REQUIRE(values.has_value());
    REQUIRE(values->size() == 3U);
    CHECK_THAT((*values)[0], WithinAbs(1.0f, 1e-5));
    CHECK_THAT((*values)[1], WithinAbs(0.0f, 1e-5));
    CHECK_THAT((*values)[2], WithinAbs(1.0f, 1e-5));
}

TEST_CASE("Gather scenario — IntervalSourceIndex returns bound EntityId and empty overlap returns defaults",
          "[IntervalReductions][GatherPipelineExecutor]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 1000);
    auto source_intervals = createIntervalSeries({{100, 200}, {300, 400}});
    dm.setData<DigitalIntervalSeries>("source_ivals", source_intervals, TimeKey("time"));

    auto const row_intervals = createIntervalSeries({{0, 40}, {60, 250}});
    Neuralyzer::Transforms::V2::TransformPipeline idx_pipe;
    idx_pipe.setRangeReductionErased("IntervalSourceIndex", std::any{});

    auto const idx_vals =
            gatherAndExecutePipeline(DataTypeVariant{source_intervals}, row_intervals, idx_pipe);
    REQUIRE(idx_vals.has_value());
    REQUIRE(idx_vals->size() == 2U);
    float const expected_first_id = static_cast<float>(source_intervals->getStoredEntityId(0).id);
    CHECK(expected_first_id > 0.0f);
    CHECK_THAT((*idx_vals)[0], WithinAbs(-1.0f, 1e-5));
    CHECK_THAT((*idx_vals)[1], WithinAbs(expected_first_id, 1e-5));

    auto const miss_intervals = createIntervalSeries({{0, 50}});
    Neuralyzer::Transforms::V2::TransformPipeline count_pipe;
    count_pipe.setRangeReductionErased("IntervalCount", std::any{});
    auto const count_vals =
            gatherAndExecutePipeline(DataTypeVariant{source_intervals}, miss_intervals, count_pipe);
    REQUIRE(count_vals.has_value());
    CHECK_THAT((*count_vals)[0], WithinAbs(0.0f, 1e-5));

    Neuralyzer::Transforms::V2::TransformPipeline start_pipe;
    start_pipe.setRangeReductionErased("IntervalStartExtract", std::any{});
    auto const start_vals =
            gatherAndExecutePipeline(DataTypeVariant{source_intervals}, miss_intervals, start_pipe);
    REQUIRE(start_vals.has_value());
    CHECK(std::isnan((*start_vals)[0]));
}

// =============================================================================
// Section E: Registry integration — verify reductions and transforms are registered
// =============================================================================

TEST_CASE("RangeReductionRegistry — IntervalCount is registered", "[Registry]") {
    auto & registry = Neuralyzer::Transforms::V2::RangeReductionRegistry::instance();
    CHECK(registry.hasReduction("IntervalCount"));
}

TEST_CASE("RangeReductionRegistry — IntervalStartExtract is registered", "[Registry]") {
    auto & registry = Neuralyzer::Transforms::V2::RangeReductionRegistry::instance();
    CHECK(registry.hasReduction("IntervalStartExtract"));
}

TEST_CASE("RangeReductionRegistry — IntervalEndExtract is registered", "[Registry]") {
    auto & registry = Neuralyzer::Transforms::V2::RangeReductionRegistry::instance();
    CHECK(registry.hasReduction("IntervalEndExtract"));
}

TEST_CASE("RangeReductionRegistry — IntervalSourceIndex is registered", "[Registry]") {
    auto & registry = Neuralyzer::Transforms::V2::RangeReductionRegistry::instance();
    CHECK(registry.hasReduction("IntervalSourceIndex"));
}

TEST_CASE("RangeReductionRegistry — EventPresence is registered", "[Registry]") {
    auto & registry = Neuralyzer::Transforms::V2::RangeReductionRegistry::instance();
    CHECK(registry.hasReduction("EventPresence"));
}

TEST_CASE("ElementRegistry — CalculateLineLength is registered", "[Registry]") {
    auto & registry = Neuralyzer::Transforms::V2::ElementRegistry::instance();
    CHECK(registry.hasTransform("CalculateLineLength"));
}

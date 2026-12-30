/**
 * @file GatherResult_ValueStore.test.cpp
 * @brief Tests for GatherResult row-context PipelineValueStore integration and container transforms
 *
 * These tests verify the Value Store integration:
 * - buildGatherRowStore() - produces correct PipelineValueStore for each trial
 * - reduceGatherRows() / sortGatherRowsBy() / transformGatherRows() - per-trial reductions and transforms
 * - NormalizeTimeParamsV2 - binding-based normalization parameters with NormalizeDigitalEventSeriesRelative
 *
 */

#include "GatherResult/GatherResult.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/algorithms/EventToInterval/EventToInterval.hpp"
#include "TransformsV2/algorithms/Temporal/NormalizeTime.hpp"
#include "TransformsV2/algorithms/Temporal/RegisteredTemporalTransforms.hpp"
#include "TransformsV2/core/ElementRegistryRegistration.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/ParameterBindingRegistration.hpp"
#include "TransformsV2/extension/gatherResult/GatherResultRowContext.hpp"

#include "fixtures/GatherAlignmentFixtures.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

using namespace Neuralyzer::Gather;
using namespace Neuralyzer::Transforms::V2;
using Catch::Matchers::WithinAbs;
using Neuralyzer::Test::GatherFixtures::createAlignmentEventsForIntervals;
using Neuralyzer::Test::GatherFixtures::createWindowsAroundEvents;
using Neuralyzer::Test::GatherFixtures::TestIntervalAlignmentPoint;
using Neuralyzer::Transforms::V2::Examples::EventToIntervalParams;

// =============================================================================
// Test Fixtures
// =============================================================================

namespace {

/**
 * @brief Create an identity TimeFrame large enough for the supplied maximum time.
 */
std::shared_ptr<TimeFrame> createIdentityTimeFrameForMax(int64_t max_time) {
    auto const size = static_cast<int>(std::max<int64_t>(max_time + 10'000, 10'000));
    std::vector<int> times(static_cast<std::size_t>(size));
    std::iota(times.begin(), times.end(), 0);
    return std::make_shared<TimeFrame>(times);
}

/**
 * @brief Ensure transforms are registered
 */
struct V2TestFixture {
    V2TestFixture() {
        Temporal::registerTemporalTransforms();
        ElementRegistry::instance().registerContainerTransform<DigitalEventSeries, DigitalIntervalSeries, EventToIntervalParams>(
                "EventToInterval",
                Examples::eventToInterval);
    }
};

/**
 * @brief Create a DigitalEventSeries with events at specified times
 */
std::shared_ptr<DigitalEventSeries> createEventSeries(std::vector<int64_t> const & times) {
    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(times.size());
    for (auto t: times) {
        event_times.emplace_back(t);
    }
    auto series = std::make_shared<DigitalEventSeries>(std::move(event_times));
    auto const max_time = times.empty() ? int64_t{0} : *std::max_element(times.begin(), times.end());
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

/**
 * @brief Create a DigitalIntervalSeries with specified intervals
 */
std::shared_ptr<DigitalIntervalSeries> createIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> interval_vec;
    interval_vec.reserve(intervals.size());
    int64_t max_time = 0;
    for (auto const & [start, end]: intervals) {
        interval_vec.push_back(TimeFrameInterval{TimeFrameIndex(start), TimeFrameIndex(end)});
        max_time = std::max(max_time, end);
    }
    auto series = std::make_shared<DigitalIntervalSeries>(interval_vec);
    series->setTimeFrame(createIdentityTimeFrameForMax(max_time));
    return series;
}

/**
 * @brief Get a required integer value from a PipelineValueStore in tests.
 *
 * @pre @p key must name an integer value in @p store.
 * @post Returns the stored integer value.
 */
int64_t requireStoreInt(PipelineValueStore const & store, std::string const & key) {
    auto value = store.getInt(key);
    if (!value) {
        throw std::runtime_error("Missing integer value in PipelineValueStore: " + key);
    }
    return *value;
}

/**
 * @brief Get a required JSON value from a PipelineValueStore in tests.
 *
 * @pre @p key must name a JSON-serializable value in @p store.
 * @post Returns the stored JSON string.
 */
std::string requireStoreJson(PipelineValueStore const & store, std::string const & key) {
    auto value = store.getJson(key);
    if (!value) {
        throw std::runtime_error("Missing JSON value in PipelineValueStore: " + key);
    }
    return *value;
}

/**
 * @brief Build a container pipeline that normalizes a DigitalEventSeries into relative ClockTicks
 *        using per-trial `alignment_time` bindings from `PipelineValueStore`.
 */
TransformPipeline makeNormalizeEventSeriesPipeline() {
    TransformPipeline pipeline;
    auto step = PipelineStep("NormalizeDigitalEventSeriesRelative", NormalizeTimeParamsV2{});
    step.param_bindings = {{"alignment_time", "alignment_time"}};
    pipeline.addStep(step);
    return pipeline;
}

}// anonymous namespace

// =============================================================================
// buildGatherRowStore Tests
// =============================================================================

TEST_CASE("GatherResult extension - buildGatherRowStore", "[GatherResult][ValueStore][Phase5_5]") {
    // Create events spread across time
    auto events = createEventSeries({5, 15, 25, 35, 45, 55, 65, 75});

    // Create 3 trials with different intervals
    auto intervals = createIntervalSeries({
            {0, 20}, // Trial 0: events 5, 15
            {30, 50},// Trial 1: events 35, 45
            {60, 80} // Trial 2: events 65, 75
    });

    auto result = gather(events, intervals);
    REQUIRE(result.size() == 3);

    SECTION("Trial 0 store values") {
        auto store = buildGatherRowStore(result, 0);
        REQUIRE(store.has_value());

        REQUIRE(store->contains("alignment_time"));
        REQUIRE(store->contains("trial_index"));
        REQUIRE(store->contains("trial_duration"));
        REQUIRE(store->contains("end_time"));

        CHECK(requireStoreInt(*store, "alignment_time") == 0);
        CHECK(requireStoreInt(*store, "trial_index") == 0);
        CHECK(requireStoreInt(*store, "trial_duration") == 20);
        CHECK(requireStoreInt(*store, "end_time") == 20);
    }

    SECTION("Trial 1 store values") {
        auto store = buildGatherRowStore(result, 1);
        REQUIRE(store.has_value());

        CHECK(requireStoreInt(*store, "alignment_time") == 30);
        CHECK(requireStoreInt(*store, "trial_index") == 1);
        CHECK(requireStoreInt(*store, "trial_duration") == 20);
        CHECK(requireStoreInt(*store, "end_time") == 50);
    }

    SECTION("Trial 2 store values") {
        auto store = buildGatherRowStore(result, 2);
        REQUIRE(store.has_value());

        CHECK(requireStoreInt(*store, "alignment_time") == 60);
        CHECK(requireStoreInt(*store, "trial_index") == 2);
        CHECK(requireStoreInt(*store, "trial_duration") == 20);
        CHECK(requireStoreInt(*store, "end_time") == 80);
    }

    SECTION("Out of range returns ShapeMismatch") {
        CHECK_FALSE(buildGatherRowStore(result, 3).has_value());
        CHECK_FALSE(buildGatherRowStore(result, 100).has_value());
    }

    SECTION("Store values are correct type for JSON binding") {
        auto store = buildGatherRowStore(result, 0);
        REQUIRE(store.has_value());

        // Verify JSON representation is correct for binding
        CHECK(requireStoreJson(*store, "alignment_time") == "0");
    }
}

// =============================================================================
// buildGatherRowStore with Reordering Tests
// =============================================================================

TEST_CASE("GatherResult extension - buildGatherRowStore with reordering",
          "[GatherResult][ValueStore][Phase5_5]") {
    // Create events
    auto events = createEventSeries({5, 15, 35, 45, 65});
    auto intervals = createIntervalSeries({
            {0, 20}, // Trial 0: events 5, 15
            {30, 50},// Trial 1: events 35, 45
            {60, 80} // Trial 2: event 65
    });

    auto result = gather(events, intervals);

    // Reorder: [2, 0, 1] (trial 2 first, then 0, then 1)
    auto reordered = result.reorder({2, 0, 1});

    SECTION("Reordered position 0 (original trial 2)") {
        auto store = buildGatherRowStore(reordered, 0);
        REQUIRE(store.has_value());

        // Should have trial 2's values
        CHECK(requireStoreInt(*store, "alignment_time") == 60);
        CHECK(requireStoreInt(*store, "trial_index") == 2);// Original index
    }

    SECTION("Reordered position 1 (original trial 0)") {
        auto store = buildGatherRowStore(reordered, 1);
        REQUIRE(store.has_value());

        // Should have trial 0's values
        CHECK(requireStoreInt(*store, "alignment_time") == 0);
        CHECK(requireStoreInt(*store, "trial_index") == 0);// Original index
    }

    SECTION("Reordered position 2 (original trial 1)") {
        auto store = buildGatherRowStore(reordered, 2);
        REQUIRE(store.has_value());

        // Should have trial 1's values
        CHECK(requireStoreInt(*store, "alignment_time") == 30);
        CHECK(requireStoreInt(*store, "trial_index") == 1);// Original index
    }
}

// =============================================================================
// NormalizeTimeParamsV2 Tests
// =============================================================================

TEST_CASE("NormalizeTimeParamsV2 - basic functionality", "[NormalizeTimeParamsV2][ValueStore]") {
    SECTION("Default initialization") {
        NormalizeTimeParamsV2 const params{};
        CHECK(params.alignment_time == ClockTicks{0});
    }

    SECTION("Designated initialization") {
        NormalizeTimeParamsV2 const params{.alignment_time = ClockTicks{100}};
        CHECK(params.alignment_time == ClockTicks{100});
    }
}

// =============================================================================
// Parameter Binding Tests
// =============================================================================

TEST_CASE("NormalizeTimeParamsV2 - parameter binding", "[NormalizeTimeParamsV2][ValueStore]") {
    V2TestFixture const fixture;

    SECTION("Apply bindings from store") {
        PipelineValueStore store;
        store.set("alignment_time", int64_t{100});

        NormalizeTimeParamsV2 const base_params{.alignment_time = ClockTicks{0}};
        std::map<std::string, std::string> const bindings = {
                {"alignment_time", "alignment_time"}};

        auto bound_params = applyBindings(base_params, bindings, store);
        REQUIRE(bound_params.has_value());
        CHECK(bound_params->alignment_time == ClockTicks{100});
    }

    SECTION("Bindings override default values") {
        PipelineValueStore store;
        store.set("trial_alignment", int64_t{500});

        NormalizeTimeParamsV2 const base_params{.alignment_time = ClockTicks{100}};
        std::map<std::string, std::string> const bindings = {
                {"alignment_time", "trial_alignment"}// Different store key
        };

        auto bound_params = applyBindings(base_params, bindings, store);
        REQUIRE(bound_params.has_value());
        CHECK(bound_params->alignment_time == ClockTicks{500});
    }

    SECTION("Missing store key returns error") {
        PipelineValueStore const store;
        // Don't set any values

        NormalizeTimeParamsV2 const base_params{};
        std::map<std::string, std::string> const bindings = {
                {"alignment_time", "nonexistent_key"}};

        CHECK_FALSE(applyBindings(base_params, bindings, store).has_value());
    }
}

TEST_CASE("GatherResult extension - reduce and sort rows",
          "[GatherResult][ValueStore][Phase5_5]") {
    auto events = createEventSeries({5, 15, 35, 45, 65});
    auto intervals = createIntervalSeries({{0, 20},
                                           {30, 50},
                                           {70, 80}});

    auto result = gather(events, intervals);

    ReducerFactoryV2<ClockTicksWithId, float> const first_latency_factory =
            [](PipelineValueStore const & store) -> ReducerFn<ClockTicksWithId, float> {
        auto const alignment = store.getInt("alignment_time").value();
        return [alignment](std::span<ClockTicksWithId const> events) -> float {
            if (events.empty()) {
                return NAN;
            }
            return static_cast<float>(events.front().time().getValue() - alignment);
        };
    };

    auto const latencies = reduceGatherRows(result, first_latency_factory);
    REQUIRE(latencies.size() == 3);
    CHECK_THAT(latencies[0], WithinAbs(5.0f, 0.001f));
    CHECK_THAT(latencies[1], WithinAbs(5.0f, 0.001f));
    CHECK(std::isnan(latencies[2]));

    auto const sort_order = sortGatherRowsBy(result, first_latency_factory);
    REQUIRE(sort_order.size() == 3);
    CHECK(sort_order[0] == 0);
    CHECK(sort_order[1] == 1);
    CHECK(sort_order[2] == 2);
}

TEST_CASE("GatherResult extension - transform rows preserves metadata",
          "[GatherResult][ValueStore][Phase5_5]") {
    V2TestFixture const fixture;

    auto spikes = createEventSeries({5, 15, 105, 115});
    auto alignment_events = createEventSeries({10, 110});
    auto windows = createWindowsAroundEvents(alignment_events, 10, 10);
    auto raster = gather(spikes, windows, alignment_events);

    TransformPipeline pipeline;
    pipeline.addStep(
            "EventToInterval",
            EventToIntervalParams{
                    .pre_expansion = TimeFrameIndex{0},
                    .post_expansion = TimeFrameIndex{0}});

    auto transformed = transformGatherRows<DigitalEventSeries, DigitalIntervalSeries>(
            raster,
            pipeline);
    REQUIRE(transformed.has_value());

    REQUIRE(transformed->size() == raster.size());
    CHECK(transformed->source() == nullptr);
    CHECK(transformed->windows() == raster.windows());
    CHECK(transformed->alignmentPoints() == raster.alignmentPoints());
    CHECK(transformed->alignmentTimeAt(0) == raster.alignmentTimeAt(0));
    CHECK(transformed->alignmentTimeAt(1) == raster.alignmentTimeAt(1));
    CHECK((*transformed)[0]->size() == raster[0]->size());
    CHECK((*transformed)[1]->size() == raster[1]->size());
}

// =============================================================================
// Prepared Window Metadata Tests
// =============================================================================

TEST_CASE("Prepared event windows - basic functionality", "[GatherResult][Phase6]") {
    // Create alignment events (e.g., stimulus times)
    auto alignment_events = createEventSeries({100, 200, 300});

    // Create source data (e.g., spikes)
    auto spikes = createEventSeries({90, 110, 120, 195, 210, 290, 310, 320});

    SECTION("Expand events to symmetric windows") {
        // Each alignment event becomes a ±50 window
        auto windows = createWindowsAroundEvents(alignment_events, 50, 50);
        auto result = gather(spikes, windows, alignment_events);

        REQUIRE(result.size() == 3);

        // Trial 0: alignment at 100, window [50, 150]
        // Spikes in this window: 90, 110, 120
        REQUIRE(result[0]->size() == 3);

        // Trial 1: alignment at 200, window [150, 250]
        // Spikes in this window: 195, 210
        REQUIRE(result[1]->size() == 2);

        // Trial 2: alignment at 300, window [250, 350]
        // Spikes in this window: 290, 310, 320
        REQUIRE(result[2]->size() == 3);
    }

    SECTION("Alignment time is event time, not interval start") {
        auto windows = createWindowsAroundEvents(alignment_events, 50, 50);
        auto result = gather(spikes, windows, alignment_events);

        // Check that buildGatherRowStore uses the event time (alignment) not interval start
        auto store0 = buildGatherRowStore(result, 0);
        auto store1 = buildGatherRowStore(result, 1);
        auto store2 = buildGatherRowStore(result, 2);
        REQUIRE(store0.has_value());
        REQUIRE(store1.has_value());
        REQUIRE(store2.has_value());

        // Alignment time should be the event time, not the window start
        CHECK(requireStoreInt(*store0, "alignment_time") == 100);// Event time, not 50
        CHECK(requireStoreInt(*store1, "alignment_time") == 200);// Event time, not 150
        CHECK(requireStoreInt(*store2, "alignment_time") == 300);// Event time, not 250
    }

    SECTION("Asymmetric windows") {
        // 25 before, 75 after
        auto windows = createWindowsAroundEvents(alignment_events, 25, 75);
        auto result = gather(spikes, windows, alignment_events);

        REQUIRE(result.size() == 3);

        // Trial 0: window [75, 175]
        // Spikes: 90, 110, 120
        REQUIRE(result[0]->size() == 3);
    }
}

TEST_CASE("Prepared interval alignment events - alignment options", "[GatherResult][Phase6]") {
    auto intervals = createIntervalSeries({
            {0, 100},  // Duration 100
            {150, 250},// Duration 100
            {300, 500} // Duration 200
    });

    auto spikes = createEventSeries({10, 50, 90, 160, 200, 240, 350, 400, 450});

    SECTION("Default alignment is start") {
        auto alignment_events = createAlignmentEventsForIntervals(
                intervals,
                TestIntervalAlignmentPoint::Start);
        auto result = gather(spikes, intervals, alignment_events);

        auto store0 = buildGatherRowStore(result, 0);
        auto store1 = buildGatherRowStore(result, 1);
        auto store2 = buildGatherRowStore(result, 2);
        REQUIRE(store0.has_value());
        REQUIRE(store1.has_value());
        REQUIRE(store2.has_value());

        CHECK(requireStoreInt(*store0, "alignment_time") == 0);
        CHECK(requireStoreInt(*store1, "alignment_time") == 150);
        CHECK(requireStoreInt(*store2, "alignment_time") == 300);
    }

    SECTION("End alignment") {
        auto alignment_events = createAlignmentEventsForIntervals(
                intervals,
                TestIntervalAlignmentPoint::End);
        auto result = gather(spikes, intervals, alignment_events);

        auto store0 = buildGatherRowStore(result, 0);
        auto store1 = buildGatherRowStore(result, 1);
        auto store2 = buildGatherRowStore(result, 2);
        REQUIRE(store0.has_value());
        REQUIRE(store1.has_value());
        REQUIRE(store2.has_value());

        CHECK(requireStoreInt(*store0, "alignment_time") == 100);
        CHECK(requireStoreInt(*store1, "alignment_time") == 250);
        CHECK(requireStoreInt(*store2, "alignment_time") == 500);
    }

    SECTION("Center alignment") {
        auto alignment_events = createAlignmentEventsForIntervals(
                intervals,
                TestIntervalAlignmentPoint::Center);
        auto result = gather(spikes, intervals, alignment_events);

        auto store0 = buildGatherRowStore(result, 0);
        auto store1 = buildGatherRowStore(result, 1);
        auto store2 = buildGatherRowStore(result, 2);
        REQUIRE(store0.has_value());
        REQUIRE(store1.has_value());
        REQUIRE(store2.has_value());

        CHECK(requireStoreInt(*store0, "alignment_time") == 50); // (0 + 100) / 2
        CHECK(requireStoreInt(*store1, "alignment_time") == 200);// (150 + 250) / 2
        CHECK(requireStoreInt(*store2, "alignment_time") == 400);// (300 + 500) / 2
    }
}

TEST_CASE("Prepared event windows with per-trial relative event normalization",
          "[GatherResult][ValueStore]") {
    V2TestFixture const fixture;

    // Create alignment events at 100, 200, 300
    auto alignment_events = createEventSeries({100, 200, 300});

    // Create spikes relative to each event
    auto spikes = createEventSeries({
            80, 100, 120, // Around event at 100
            180, 200, 220,// Around event at 200
            280, 300, 320 // Around event at 300
    });

    // Create prepared ±50 windows with companion alignment events
    auto windows = createWindowsAroundEvents(alignment_events, 50, 50);
    auto raster = gather(spikes, windows, alignment_events);

    REQUIRE(raster.size() == 3);

    auto const base_pipeline = makeNormalizeEventSeriesPipeline();

    SECTION("Each trial binds its alignment_time and normalizes into relative ClockTicks") {
        for (std::size_t trial = 0U; trial < raster.size(); ++trial) {
            auto const row_store = buildGatherRowStore(raster, trial);
            REQUIRE(row_store.has_value());
            auto const bound = base_pipeline.withBoundParameters(*row_store);
            REQUIRE(bound.has_value());

            auto const out = executePipeline(DataTypeVariant{raster[trial]}, *bound);
            REQUIRE(out.has_value());
            auto const rel_series = std::get<std::shared_ptr<DigitalEventSeries>>(*out);
            REQUIRE(rel_series != nullptr);
            REQUIRE(rel_series->storesRelativeTimes());

            std::vector<ClockTicks> trial_times;
            for (auto const & event: rel_series->view()) {
                trial_times.push_back(event.time());
            }
            CHECK(trial_times == std::vector<ClockTicks>{
                                         ClockTicks{-20}, ClockTicks{0}, ClockTicks{20}});
        }
    }
}

/**
 * @file ragged_analog_storage_test.cpp
 * @brief Unit tests for non-entity ragged float storage and `RaggedAnalogTimeSeries`.
 *
 * Tests `OwningRaggedStorage<float, false>`, `ViewRaggedStorage<float, false>`,
 * `LazyRaggedStorage<float, ..., false>`, `RaggedStorageWrapper<float, false>`,
 * and `RaggedAnalogTimeSeries` integration.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>
#include <ranges>
#include <vector>

// =============================================================================
// OwningRaggedStorage<float, false> Tests
// =============================================================================

TEST_CASE("OwningRaggedStorage<float, false> basic operations", "[RaggedAnalogStorage]") {
    OwningRaggedStorage<float, false> storage;

    SECTION("Empty storage") {
        CHECK(storage.empty());
        CHECK(storage.getTimeCount() == 0);
        CHECK(storage.getStorageType() == RaggedStorageType::Owning);
        CHECK_FALSE(storage.isView());
        CHECK_FALSE(storage.isLazy());
    }

    SECTION("Append single value") {
        storage.append(TimeFrameIndex{10}, 1.5f);

        CHECK(storage.size() == 1);
        CHECK_FALSE(storage.empty());
        CHECK(storage.getTimeCount() == 1);

        CHECK(storage.getTime(0) == TimeFrameIndex{10});
        CHECK(storage.getData(0) == 1.5f);
    }

    SECTION("Append multiple values at same time") {
        storage.append(TimeFrameIndex{10}, 1.0f);
        storage.append(TimeFrameIndex{10}, 2.0f);
        storage.append(TimeFrameIndex{10}, 3.0f);

        CHECK(storage.size() == 3);
        CHECK(storage.getTimeCount() == 1);

        auto [start, end] = storage.getTimeRange(TimeFrameIndex{10});
        CHECK(start == 0);
        CHECK(end == 3);

        CHECK(storage.getData(0) == 1.0f);
        CHECK(storage.getData(1) == 2.0f);
        CHECK(storage.getData(2) == 3.0f);
    }

    SECTION("Append values at different times") {
        storage.append(TimeFrameIndex{10}, 1.0f);
        storage.append(TimeFrameIndex{20}, 2.0f);
        storage.append(TimeFrameIndex{30}, 3.0f);

        CHECK(storage.size() == 3);
        CHECK(storage.getTimeCount() == 3);

        auto [start1, end1] = storage.getTimeRange(TimeFrameIndex{10});
        CHECK(start1 == 0);
        CHECK(end1 == 1);

        auto [start2, end2] = storage.getTimeRange(TimeFrameIndex{20});
        CHECK(start2 == 1);
        CHECK(end2 == 2);
    }

    SECTION("appendBatch") {
        std::vector<float> const values = {1.0f, 2.0f, 3.0f, 4.0f};
        storage.appendBatch(TimeFrameIndex{10}, values);

        CHECK(storage.size() == 4);
        CHECK(storage.getTimeCount() == 1);

        auto span = storage.getSpanAtTime(TimeFrameIndex{10});
        REQUIRE(span.size() == 4);
        CHECK(span[0] == 1.0f);
        CHECK(span[3] == 4.0f);
    }

    SECTION("setAtTime replaces existing data") {
        storage.appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f});
        storage.setAtTime(TimeFrameIndex{10}, std::vector<float>{5.0f, 6.0f, 7.0f});

        CHECK(storage.size() == 3);

        auto span = storage.getSpanAtTime(TimeFrameIndex{10});
        REQUIRE(span.size() == 3);
        CHECK(span[0] == 5.0f);
        CHECK(span[1] == 6.0f);
        CHECK(span[2] == 7.0f);
    }

    SECTION("removeAtTime") {
        storage.appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f});
        storage.appendBatch(TimeFrameIndex{20}, std::vector<float>{3.0f});
        storage.appendBatch(TimeFrameIndex{30}, std::vector<float>{4.0f, 5.0f});

        CHECK(storage.size() == 5);

        size_t const removed = storage.removeAtTime(TimeFrameIndex{20});
        CHECK(removed == 1);
        CHECK(storage.size() == 4);
        CHECK(storage.getTimeCount() == 2);
        CHECK_FALSE(storage.hasDataAtTime(TimeFrameIndex{20}));
    }

    SECTION("Clear") {
        storage.appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f});
        storage.appendBatch(TimeFrameIndex{20}, std::vector<float>{3.0f});

        storage.clear();
        CHECK(storage.empty());
        CHECK(storage.getTimeCount() == 0);
    }
}

TEST_CASE("OwningRaggedStorage<float, false> out-of-order append preserves getTimeRange",
          "[RaggedAnalogStorage][out_of_order][regression]") {
    OwningRaggedStorage<float, false> storage;

    SECTION("Minimal repro: future frame, intermediate frame, future frame again") {
        storage.append(TimeFrameIndex{50}, 50.0f);
        storage.append(TimeFrameIndex{10}, 10.0f);
        storage.append(TimeFrameIndex{50}, 50.1f);

        REQUIRE(storage.size() == 3);

        auto const [range_start, range_end] = storage.getTimeRange(TimeFrameIndex{50});
        REQUIRE(range_end - range_start == 2);

        auto span = storage.getSpanAtTime(TimeFrameIndex{50});
        REQUIRE(span.size() == 2);
        CHECK(span[0] == 50.0f);
        CHECK(span[1] == 50.1f);

        auto const [mid_start, mid_end] = storage.getTimeRange(TimeFrameIndex{10});
        REQUIRE(mid_end - mid_start == 1);
        CHECK(storage.getTime(mid_start) == TimeFrameIndex{10});
    }

    SECTION("NeuroSAM workflow: label frame 50 then batch-write frames 1-100") {
        storage.append(TimeFrameIndex{50}, 0.0f);

        for (int frame = 1; frame <= 100; ++frame) {
            storage.append(TimeFrameIndex{frame}, static_cast<float>(frame));
        }

        REQUIRE(storage.size() == 101);

        auto const [range_start, range_end] = storage.getTimeRange(TimeFrameIndex{50});
        REQUIRE(range_end - range_start == 2);

        auto span = storage.getSpanAtTime(TimeFrameIndex{50});
        REQUIRE(span.size() == 2);
        CHECK(span[0] == 0.0f);
        CHECK(span[1] == 50.0f);

        auto const [mid_start, mid_end] = storage.getTimeRange(TimeFrameIndex{25});
        REQUIRE(mid_end - mid_start == 1);
        CHECK(storage.getTime(mid_start) == TimeFrameIndex{25});
    }
}

TEST_CASE("OwningRaggedStorage<float, false> cache optimization", "[RaggedAnalogStorage][cache]") {
    OwningRaggedStorage<float, false> storage;

    // Add some data
    for (int t = 0; t < 10; ++t) {
        for (int i = 0; i < 5; ++i) {
            storage.append(TimeFrameIndex{static_cast<int64_t>(t * 10)}, static_cast<float>(t * 10 + i));
        }
    }

    SECTION("Cache is valid for owning storage") {
        auto cache = storage.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 50);
    }

    SECTION("Cache provides direct access") {
        auto cache = storage.tryGetCache();

        for (size_t i = 0; i < cache.cache_size; ++i) {
            CHECK(cache.getTime(i) == storage.getTime(i));
            CHECK(cache.getData(i) == storage.getData(i));
        }
    }
}

// =============================================================================
// ViewRaggedStorage<float, false> Tests
// =============================================================================

TEST_CASE("ViewRaggedStorage<float, false> basic operations", "[RaggedAnalogStorage][view]") {
    auto source = std::make_shared<OwningRaggedStorage<float, false>>();

    // Populate source
    source->appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f});
    source->appendBatch(TimeFrameIndex{20}, std::vector<float>{3.0f, 4.0f, 5.0f});
    source->appendBatch(TimeFrameIndex{30}, std::vector<float>{6.0f});

    ViewRaggedStorage<float, false> view(source);

    SECTION("Empty view") {
        CHECK(view.empty());
        CHECK(view.isView());
        CHECK(view.getStorageType() == RaggedStorageType::View);
    }

    SECTION("View all entries") {
        view.setAllIndices();

        CHECK(view.size() == 6);
        CHECK(view.getTimeCount() == 3);

        CHECK(view.getData(0) == 1.0f);
        CHECK(view.getData(5) == 6.0f);
    }

    SECTION("Filter by time range") {
        view.filterByTimeRange(TimeFrameIndex{10}, TimeFrameIndex{20});

        CHECK(view.size() == 5);// 2 at t=10, 3 at t=20
        CHECK(view.getTimeCount() == 2);
        CHECK_FALSE(view.hasDataAtTime(TimeFrameIndex{30}));
    }

    SECTION("View cache is valid when contiguous") {
        view.setAllIndices();
        auto cache = view.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 6);
    }
}

// =============================================================================
// LazyRaggedStorage<float, ..., false> Tests
// =============================================================================

TEST_CASE("LazyRaggedStorage<float, ..., false> basic operations", "[RaggedAnalogStorage][lazy]") {
    // Create source data
    std::vector<std::pair<TimeFrameIndex, float>> source_data;
    for (int t = 0; t < 5; ++t) {
        for (int i = 0; i < 3; ++i) {
            source_data.emplace_back(TimeFrameIndex{static_cast<int64_t>(t * 10)}, static_cast<float>(t * 10 + i));
        }
    }

    // Create lazy view that doubles values
    auto transform_view = source_data | std::views::transform([](auto const & pair) {
                              return std::make_pair(pair.first, pair.second * 2.0f);
                          });

    // Need to materialize to a vector for random access
    std::vector<std::pair<TimeFrameIndex, float>> materialized(
            std::ranges::begin(transform_view),
            std::ranges::end(transform_view));

    auto view = std::ranges::ref_view(materialized);

    LazyRaggedStorage<float, decltype(view), false> const lazy_storage(view, materialized.size());

    SECTION("Lazy storage basic properties") {
        CHECK(lazy_storage.size() == 15);
        CHECK(lazy_storage.getTimeCount() == 5);
        CHECK(lazy_storage.isLazy());
        CHECK(lazy_storage.getStorageType() == RaggedStorageType::Lazy);
    }

    SECTION("Lazy storage computes values on access") {
        // Original value at index 0 was 0.0f, doubled is 0.0f
        CHECK(lazy_storage.getData(0) == 0.0f);

        // Original value at index 1 was 1.0f, doubled is 2.0f
        CHECK(lazy_storage.getData(1) == 2.0f);

        // At time 40, first value was 40.0f, doubled is 80.0f
        CHECK(lazy_storage.getData(12) == 80.0f);
    }

    SECTION("Lazy cache is always invalid") {
        auto cache = lazy_storage.tryGetCache();
        CHECK_FALSE(cache.isValid());
    }

    SECTION("Time range lookup works") {
        auto [start, end] = lazy_storage.getTimeRange(TimeFrameIndex{20});
        CHECK(end - start == 3);
    }
}

// =============================================================================
// RaggedStorageWrapper<float, false> Tests
// =============================================================================

TEST_CASE("RaggedStorageWrapper<float, false> type erasure", "[RaggedAnalogStorage][wrapper]") {

    SECTION("Default constructor creates owning storage") {
        RaggedStorageWrapper<float, false> const wrapper;

        CHECK(wrapper.empty());
        CHECK(wrapper.getStorageType() == RaggedStorageType::Owning);
    }

    SECTION("Wrap owning storage") {
        OwningRaggedStorage<float, false> owning;
        owning.append(TimeFrameIndex{10}, 1.0f);
        owning.append(TimeFrameIndex{10}, 2.0f);

        RaggedStorageWrapper<float, false> const wrapper(std::move(owning));

        CHECK(wrapper.size() == 2);
        CHECK(wrapper.getStorageType() == RaggedStorageType::Owning);
        CHECK(wrapper.getData(0) == 1.0f);
        CHECK(wrapper.getData(1) == 2.0f);
    }

    SECTION("Wrap view storage") {
        auto source = std::make_shared<OwningRaggedStorage<float, false>>();
        source->appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f, 3.0f});

        ViewRaggedStorage<float, false> view(source);
        view.setAllIndices();

        RaggedStorageWrapper<float, false> const wrapper(std::move(view));

        CHECK(wrapper.size() == 3);
        CHECK(wrapper.getStorageType() == RaggedStorageType::View);
    }

    SECTION("Mutation through wrapper") {
        RaggedStorageWrapper<float, false> wrapper;

        wrapper.append(TimeFrameIndex{10}, 1.0f);
        wrapper.append(TimeFrameIndex{10}, 2.0f);
        wrapper.appendBatch(TimeFrameIndex{20}, std::vector<float>{3.0f, 4.0f});

        CHECK(wrapper.size() == 4);
        CHECK(wrapper.getTimeCount() == 2);
    }

    SECTION("Cache optimization through wrapper") {
        RaggedStorageWrapper<float, false> wrapper;
        wrapper.appendBatch(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f, 3.0f});

        auto cache = wrapper.tryGetCache();
        CHECK(cache.isValid());
        CHECK(cache.cache_size == 3);
    }
}

// =============================================================================
// RaggedAnalogTimeSeries Integration Tests
// =============================================================================

TEST_CASE("RaggedAnalogTimeSeries with unified storage", "[RaggedAnalogTimeSeries]") {
    RaggedAnalogTimeSeries series;

    SECTION("Basic operations unchanged") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
        series.setDataAtTime(TimeFrameIndex{20}, std::vector<float>{3.0f}, NotifyObservers::No);

        CHECK(series.getTimeCount() == 2);
        CHECK(series.getTotalEntryCount() == 3);
        CHECK(series.hasDataAtTime(TimeFrameIndex{10}));
        CHECK(series.hasDataAtTime(TimeFrameIndex{20}));

        auto data = series.getDataAtTime(TimeFrameIndex{10});
        REQUIRE(data.size() == 2);
        CHECK(data[0] == 1.0f);
        CHECK(data[1] == 2.0f);
    }

    SECTION("addAtTime batch append") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f}, NotifyObservers::No);
        series.addAtTime(TimeFrameIndex{10}, std::vector<float>{2.0f, 3.0f}, NotifyObservers::No);

        auto data = series.getDataAtTime(TimeFrameIndex{10});
        REQUIRE(data.size() == 3);
        CHECK(data[0] == 1.0f);
        CHECK(data[1] == 2.0f);
        CHECK(data[2] == 3.0f);
    }

    SECTION("clearAtTime") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
        series.setDataAtTime(TimeFrameIndex{20}, std::vector<float>{3.0f}, NotifyObservers::No);

        bool const cleared = series.clearAtTime(TimeFrameIndex{10}, NotifyObservers::No);
        CHECK(cleared);
        CHECK_FALSE(series.hasDataAtTime(TimeFrameIndex{10}));
        CHECK(series.hasDataAtTime(TimeFrameIndex{20}));
        CHECK(series.getTotalEntryCount() == 1);
    }

    SECTION("clearAll") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
        series.setDataAtTime(TimeFrameIndex{20}, std::vector<float>{3.0f}, NotifyObservers::No);

        series.clearAll(NotifyObservers::No);
        CHECK(series.getTotalEntryCount() == 0);
        CHECK(series.getTimeCount() == 0);
    }

    SECTION("elements() iteration") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
        series.setDataAtTime(TimeFrameIndex{20}, std::vector<float>{3.0f}, NotifyObservers::No);

        std::vector<std::pair<TimeFrameIndex, float>> collected;
        for (auto const elem: series.elements()) {
            collected.emplace_back(elem.time(), elem.value());
        }

        REQUIRE(collected.size() == 3);
        CHECK(collected[0].first == TimeFrameIndex{10});
        CHECK(collected[0].second == 1.0f);
        CHECK(collected[1].first == TimeFrameIndex{10});
        CHECK(collected[1].second == 2.0f);
        CHECK(collected[2].first == TimeFrameIndex{20});
        CHECK(collected[2].second == 3.0f);
    }

    SECTION("time_slices() iteration") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
        series.setDataAtTime(TimeFrameIndex{20}, std::vector<float>{3.0f, 4.0f, 5.0f}, NotifyObservers::No);

        std::vector<std::pair<TimeFrameIndex, size_t>> slice_info;
        for (auto [time, values_span]: series.time_slices()) {
            slice_info.emplace_back(time, values_span.size());
        }

        REQUIRE(slice_info.size() == 2);
        CHECK(slice_info[0].first == TimeFrameIndex{10});
        CHECK(slice_info[0].second == 2);
        CHECK(slice_info[1].first == TimeFrameIndex{20});
        CHECK(slice_info[1].second == 3);
    }

    SECTION("Storage cache is valid") {
        series.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);

        auto cache = series.getStorageCache();
        CHECK(cache.isValid());
    }
}

TEST_CASE("RaggedAnalogTimeSeries lazy storage", "[RaggedAnalogTimeSeries][lazy]") {
    // Create source series
    RaggedAnalogTimeSeries source;
    source.setDataAtTime(TimeFrameIndex{10}, std::vector<float>{1.0f, 2.0f}, NotifyObservers::No);
    source.setDataAtTime(TimeFrameIndex{20}, std::vector<float>{3.0f, 4.0f, 5.0f}, NotifyObservers::No);

    auto time_frame = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
    source.setTimeFrame(time_frame);

    SECTION("createFromView creates lazy storage") {
        // Materialize the elements view to a vector for random access
        std::vector<std::pair<TimeFrameIndex, float>> elements_vec;
        for (auto const elem: source.elements()) {
            elements_vec.emplace_back(elem.time(), elem.value());
        }

        // Create transform view
        auto scaled_vec = elements_vec | std::views::transform([](auto pair) {
                              return std::make_pair(pair.first, pair.second * 10.0f);
                          });

        // Need to materialize for random access
        std::vector<std::pair<TimeFrameIndex, float>> materialized(
                std::ranges::begin(scaled_vec),
                std::ranges::end(scaled_vec));

        auto view = std::ranges::ref_view(materialized);
        auto lazy_series = RaggedAnalogTimeSeries::createFromView(view, time_frame);

        CHECK(lazy_series->isLazy());
        CHECK(lazy_series->getTotalEntryCount() == 5);
    }

    SECTION("materialize converts to owning storage") {
        // Use getValuesAtTimeVec which works for all storage types
        auto materialized = source.materialize();

        CHECK_FALSE(materialized->isLazy());
        CHECK(materialized->getTotalEntryCount() == source.getTotalEntryCount());

        // Verify data is preserved
        auto source_data = source.getDataAtTime(TimeFrameIndex{10});
        auto mat_data = materialized->getDataAtTime(TimeFrameIndex{10});
        REQUIRE(source_data.size() == mat_data.size());
        CHECK(source_data[0] == mat_data[0]);
        CHECK(source_data[1] == mat_data[1]);
    }
}

TEST_CASE("RaggedAnalogTimeSeries range constructor", "[RaggedAnalogTimeSeries]") {

    SECTION("Construct from vector of pairs") {
        std::vector<std::pair<TimeFrameIndex, float>> data = {
                {TimeFrameIndex{10}, 1.0f},
                {TimeFrameIndex{10}, 2.0f},
                {TimeFrameIndex{20}, 3.0f}};

        RaggedAnalogTimeSeries const series(data);

        CHECK(series.getTotalEntryCount() == 3);
        CHECK(series.getTimeCount() == 2);
    }

    SECTION("Construct from transformed view") {
        std::vector<int> indices = {0, 1, 2, 3, 4};

        auto transformed = indices | std::views::transform([](int i) {
                               return std::make_pair(TimeFrameIndex{static_cast<int64_t>(i / 2 * 10)}, static_cast<float>(i));
                           });

        RaggedAnalogTimeSeries const series(transformed);

        CHECK(series.getTotalEntryCount() == 5);
    }
}

TEST_CASE("RaggedAnalogTimeSeries aligned ragged API", "[RaggedAnalogTimeSeries]") {
    RaggedAnalogTimeSeries series;
    CHECK(series.isStorageContiguous());
    CHECK(series.getTotalEntryCount() == 0);
    CHECK(series.getTimeCount() == 0);

    series.addAtTime(TimeFrameIndex{10}, 1.5f, NotifyObservers::No);
    series.addAtTime(TimeFrameIndex{10}, std::vector<float>{2.5f, 3.5f}, NotifyObservers::No);
    series.addAtTime(TimeFrameIndex{20}, 4.5f, NotifyObservers::No);

    CHECK(series.getTotalEntryCount() == 4);
    CHECK(series.getTimeCount() == 2);
    CHECK(series.hasDataAtTime(TimeFrameIndex{10}));
    CHECK_FALSE(series.hasDataAtTime(TimeFrameIndex{15}));
    CHECK(series.getCountAtTime(TimeFrameIndex{10}) == 3);
    CHECK(series.getCountAtTime(TimeFrameIndex{20}) == 1);

    auto const span10 = series.getSpanAtTime(TimeFrameIndex{10});
    REQUIRE(span10.size() == 3);
    CHECK(span10[0] == 1.5f);
    CHECK(span10[1] == 2.5f);
    CHECK(span10[2] == 3.5f);
    CHECK(series.getSpanAtTime(TimeFrameIndex{15}).empty());

    std::vector<TimeFrameIndex> times;
    for (TimeFrameIndex const t: series.getTimesWithData()) {
        times.push_back(t);
    }
    REQUIRE(times.size() == 2);
    CHECK(times[0] == TimeFrameIndex{10});
    CHECK(times[1] == TimeFrameIndex{20});

    std::vector<float> flat_vals;
    for (auto const elem: series.elementsView()) {
        CHECK(elem.data() == elem.value());
        flat_vals.push_back(elem.data());
    }
    REQUIRE(flat_vals == std::vector<float>{1.5f, 2.5f, 3.5f, 4.5f});
}

TEST_CASE("RaggedAnalogTimeSeries - ClockTicks queries, mutations, views, and Builder",
          "[ragged_analog][clock_ticks][builder]") {
    auto const tf = std::make_shared<TimeFrame>(std::vector<ClockTicks>{
            ClockTicks{100}, ClockTicks{200}, ClockTicks{5000}, ClockTicks{5100}});

    SECTION("Builder constructs contiguous owning storage in O(1) with batch appends") {
        auto builder = RaggedAnalogTimeSeries::builder();
        CHECK(builder.empty());
        builder.reserve(5);
        builder.append(TimeFrameIndex{0}, 1.0f);
        float const v = 2.0f;
        builder.append(TimeFrameIndex{0}, v);
        std::vector<float> const batch_copy{3.0f, 4.0f};
        builder.appendBatch(TimeFrameIndex{1}, std::span<float const>{batch_copy});
        builder.appendBatch(TimeFrameIndex{2}, std::vector<float>{5.0f});
        CHECK(builder.size() == 5);

        auto series = std::move(builder).build(tf);
        REQUIRE(series != nullptr);
        CHECK(series->isStorageContiguous());
        CHECK(series->getStorageCache().isValid());
        CHECK(series->version() == 1U);
        CHECK(series->getTimeFrame() == tf);
        CHECK(series->getTotalEntryCount() == 5);

        // Nearest vs Exact queries
        auto const exact_100 = series->getSpanAtTime(ClockTicks{100}, ClockLookupMode::Exact);
        REQUIRE(exact_100.size() == 2);
        CHECK(exact_100[0] == 1.0f);
        CHECK(exact_100[1] == 2.0f);

        CHECK(series->getCountAtTime(ClockTicks{160}, ClockLookupMode::Nearest) == 2);// snaps to 200
        CHECK(series->getCountAtTime(ClockTicks{160}, ClockLookupMode::Exact) == 0);
        CHECK(series->getSpanAtTime(ClockTicks{160}, ClockLookupMode::Exact).empty());
        CHECK(series->getAtTime(ClockTicks{160}, ClockLookupMode::Exact).empty());
        CHECK_FALSE(series->hasDataAtTime(ClockTicks{160}, ClockLookupMode::Exact));

        // Exact inclusive physical range view [150, 5050] -> frames 1 (200) & 2 (5000)
        auto const view = RaggedAnalogTimeSeries::createView(series, ClockTicks{150}, ClockTicks{5050});
        REQUIRE(view != nullptr);
        CHECK(view->isView());
        CHECK(view->getTotalEntryCount() == 3);
        CHECK_FALSE(view->hasDataAtTime(ClockTicks{100}, ClockLookupMode::Exact));
        CHECK(view->getCountAtTime(ClockTicks{200}, ClockLookupMode::Exact) == 2);
        CHECK(view->getCountAtTime(ClockTicks{5000}, ClockLookupMode::Exact) == 1);

        // Gap view strictly between frames is empty
        auto const gap_view = RaggedAnalogTimeSeries::createView(
                series, ClockTicksInterval{ClockTicks{250}, ClockTicks{4900}});
        REQUIRE(gap_view != nullptr);
        CHECK(gap_view->getTotalEntryCount() == 0);
    }

    SECTION("ClockTicks mutators, empty clock no-ops, and nullptr clock fallback") {
        RaggedAnalogTimeSeries series;
        series.setTimeFrame(tf);

        // Exact miss does not mutate
        auto const v0 = series.version();
        series.addAtTime(ClockTicks{150}, 9.0f, NotifyObservers::No, ClockLookupMode::Exact);
        CHECK(series.getTotalEntryCount() == 0);
        CHECK(series.version() == v0);

        // Exact hit and Nearest mutations
        series.addAtTime(ClockTicks{200}, 10.0f, NotifyObservers::No, ClockLookupMode::Exact);
        series.addAtTime(ClockTicks{199}, std::vector<float>{11.0f, 12.0f}, NotifyObservers::No, ClockLookupMode::Nearest);
        CHECK(series.getCountAtTime(ClockTicks{200}, ClockLookupMode::Exact) == 3);

        CHECK_FALSE(series.clearAtTime(ClockTicks{199}, NotifyObservers::No, ClockLookupMode::Exact));
        CHECK(series.clearAtTime(ClockTicks{199}, NotifyObservers::No, ClockLookupMode::Nearest));
        CHECK(series.getTotalEntryCount() == 0);

        // Empty clock no-ops cleanly
        RaggedAnalogTimeSeries empty_clock_series;
        empty_clock_series.setTimeFrame(std::make_shared<TimeFrame>());
        empty_clock_series.addAtTime(ClockTicks{100}, 1.0f, NotifyObservers::No);
        CHECK(empty_clock_series.getTotalEntryCount() == 0);
        CHECK_FALSE(empty_clock_series.hasDataAtTime(ClockTicks{100}));

        // Unbound (nullptr) falls back 1:1
        RaggedAnalogTimeSeries unbound;
        unbound.addAtTime(ClockTicks{4}, 42.0f, NotifyObservers::No, ClockLookupMode::Exact);
        auto const span4 = unbound.getSpanAtTime(ClockTicks{4}, ClockLookupMode::Exact);
        REQUIRE(span4.size() == 1);
        CHECK(span4[0] == 42.0f);
    }
}

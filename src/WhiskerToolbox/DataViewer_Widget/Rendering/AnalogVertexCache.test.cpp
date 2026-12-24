/**
 * @file AnalogVertexCache.test.cpp
 * @brief Unit tests for the AnalogVertexCache class
 */

#include "AnalogVertexCache.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <bit>

using namespace DataViewer;
using Catch::Matchers::WithinAbs;

TEST_CASE("AnalogVertexCache: Basic initialization", "[AnalogVertexCache]") {
    AnalogVertexCache cache;

    SECTION("Default state") {
        CHECK_FALSE(cache.isInitialized());
        CHECK_FALSE(cache.isValid());
        CHECK(cache.size() == 0);
        CHECK(cache.capacity() == 0);
    }

    SECTION("After initialization") {
        cache.initialize(1000);
        CHECK(cache.isInitialized());
        CHECK_FALSE(cache.isValid());// Still invalid until data is added
        CHECK(cache.capacity() == 1000);
        CHECK(cache.size() == 0);
    }
}

TEST_CASE("AnalogVertexCache: setVertices", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    // Create test vertices
    std::vector<CachedAnalogVertex> vertices;
    vertices.reserve(50);
    for (int i = 0; i < 50; ++i) {
        vertices.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }

    cache.setVertices(vertices, TimeFrameIndex{0}, TimeFrameIndex{50});

    CHECK(cache.isValid());
    CHECK(cache.size() == 50);
    CHECK(cache.cachedStart() == TimeFrameIndex{0});
    CHECK(cache.cachedEnd() == TimeFrameIndex{50});
}

TEST_CASE("AnalogVertexCache: covers", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    std::vector<CachedAnalogVertex> vertices;
    vertices.reserve(50);
    for (int i = 10; i < 60; ++i) {
        vertices.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.setVertices(vertices, TimeFrameIndex{10}, TimeFrameIndex{60});

    SECTION("Full coverage") {
        CHECK(cache.covers(TimeFrameIndex{10}, TimeFrameIndex{60}));
        CHECK(cache.covers(TimeFrameIndex{20}, TimeFrameIndex{50}));
        CHECK(cache.covers(TimeFrameIndex{10}, TimeFrameIndex{11}));
    }

    SECTION("No coverage") {
        CHECK_FALSE(cache.covers(TimeFrameIndex{0}, TimeFrameIndex{10}));
        CHECK_FALSE(cache.covers(TimeFrameIndex{60}, TimeFrameIndex{70}));
        CHECK_FALSE(cache.covers(TimeFrameIndex{0}, TimeFrameIndex{100}));
    }

    SECTION("Partial coverage") {
        CHECK_FALSE(cache.covers(TimeFrameIndex{5}, TimeFrameIndex{30}));
        CHECK_FALSE(cache.covers(TimeFrameIndex{50}, TimeFrameIndex{70}));
    }
}

TEST_CASE("AnalogVertexCache: needsUpdate", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    SECTION("Empty cache always needs update") {
        CHECK(cache.needsUpdate(TimeFrameIndex{0}, TimeFrameIndex{50}));
    }

    SECTION("Populated cache") {
        std::vector<CachedAnalogVertex> vertices;
        for (int i = 10; i < 60; ++i) {
            vertices.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
        }
        cache.setVertices(vertices, TimeFrameIndex{10}, TimeFrameIndex{60});

        // Same range - no update needed
        CHECK_FALSE(cache.needsUpdate(TimeFrameIndex{10}, TimeFrameIndex{60}));

        // Subset - no update needed
        CHECK_FALSE(cache.needsUpdate(TimeFrameIndex{20}, TimeFrameIndex{50}));

        // Extends past start - update needed
        CHECK(cache.needsUpdate(TimeFrameIndex{5}, TimeFrameIndex{55}));

        // Extends past end - update needed
        CHECK(cache.needsUpdate(TimeFrameIndex{15}, TimeFrameIndex{65}));
    }
}

TEST_CASE("AnalogVertexCache: getMissingRanges", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    std::vector<CachedAnalogVertex> vertices;
    for (int i = 20; i < 80; ++i) {
        vertices.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.setVertices(vertices, TimeFrameIndex{20}, TimeFrameIndex{80});

    SECTION("No missing ranges when fully covered") {
        auto missing = cache.getMissingRanges(TimeFrameIndex{30}, TimeFrameIndex{70});
        CHECK(missing.empty());
    }

    SECTION("Missing range at start (scrolling left)") {
        auto missing = cache.getMissingRanges(TimeFrameIndex{10}, TimeFrameIndex{70});
        REQUIRE(missing.size() == 1);
        CHECK(missing[0].start == TimeFrameIndex{10});
        CHECK(missing[0].end == TimeFrameIndex{20});
        CHECK(missing[0].prepend == true);
    }

    SECTION("Missing range at end (scrolling right)") {
        auto missing = cache.getMissingRanges(TimeFrameIndex{30}, TimeFrameIndex{90});
        REQUIRE(missing.size() == 1);
        CHECK(missing[0].start == TimeFrameIndex{80});
        CHECK(missing[0].end == TimeFrameIndex{90});
        CHECK(missing[0].prepend == false);
    }

    SECTION("Missing ranges at both ends") {
        auto missing = cache.getMissingRanges(TimeFrameIndex{10}, TimeFrameIndex{90});
        REQUIRE(missing.size() == 2);
        // Should have prepend range first
        CHECK(missing[0].prepend == true);
        CHECK(missing[1].prepend == false);
    }
}

TEST_CASE("AnalogVertexCache: appendVertices", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    // Initial vertices
    std::vector<CachedAnalogVertex> initial;
    initial.reserve(50);
    for (int i = 0; i < 50; ++i) {
        initial.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.setVertices(initial, TimeFrameIndex{0}, TimeFrameIndex{50});

    // Append more vertices
    std::vector<CachedAnalogVertex> append;
    for (int i = 50; i < 60; ++i) {
        append.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }

    cache.appendVertices(append, TimeFrameIndex{0});

    CHECK(cache.size() == 60);
    CHECK(cache.cachedEnd() == TimeFrameIndex{60});
    CHECK(cache.cachedStart() == TimeFrameIndex{0});// Start should remain
}

TEST_CASE("AnalogVertexCache: prependVertices", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    // Initial vertices
    std::vector<CachedAnalogVertex> initial;
    for (int i = 50; i < 100; ++i) {
        initial.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.setVertices(initial, TimeFrameIndex{50}, TimeFrameIndex{100});

    // Prepend more vertices
    std::vector<CachedAnalogVertex> prepend;
    for (int i = 40; i < 50; ++i) {
        prepend.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.prependVertices(prepend, TimeFrameIndex{40});

    CHECK(cache.size() == 60);
    CHECK(cache.cachedStart() == TimeFrameIndex{40});
    CHECK(cache.cachedEnd() == TimeFrameIndex{100});// End should remain
}

TEST_CASE("AnalogVertexCache: getVerticesForRange", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    std::vector<CachedAnalogVertex> vertices;
    vertices.reserve(10);
    for (int i = 0; i < 10; ++i) {
        vertices.push_back({ClockTicks(i), static_cast<float>(i * 10), TimeFrameIndex{i}});
    }
    cache.setVertices(vertices, TimeFrameIndex{0}, TimeFrameIndex{10});

    SECTION("Extract full range") {
        auto flat = cache.getVerticesForRange(TimeFrameIndex{0}, TimeFrameIndex{10}, ClockTicks(0));
        REQUIRE(flat.size() == 20);// 10 vertices * 2 floats each

        // Check first vertex (time_index = 0, y = 0.0f)
        CHECK(std::bit_cast<int32_t>(flat[0]) == 0);
        CHECK_THAT(flat[1], WithinAbs(0.0f, 0.01f));

        // Check last vertex (time_index = 9, y = 90.0f)
        CHECK(std::bit_cast<int32_t>(flat[18]) == 9);
        CHECK_THAT(flat[19], WithinAbs(90.0f, 0.01f));
    }

    SECTION("Extract partial range") {
        auto flat = cache.getVerticesForRange(TimeFrameIndex{2}, TimeFrameIndex{5}, ClockTicks(0));
        REQUIRE(flat.size() == 6);// 3 vertices * 2 floats

        // Check first vertex (time_index = 2, y = 20.0f)
        CHECK(std::bit_cast<int32_t>(flat[0]) == 2);
        CHECK_THAT(flat[1], WithinAbs(20.0f, 0.01f));

        // Check last vertex (time_index = 4, y = 40.0f)
        CHECK(std::bit_cast<int32_t>(flat[4]) == 4);
        CHECK_THAT(flat[5], WithinAbs(40.0f, 0.01f));
    }

    SECTION("Uncached range returns empty") {
        auto flat = cache.getVerticesForRange(TimeFrameIndex{100}, TimeFrameIndex{200}, ClockTicks(0));
        CHECK(flat.empty());
    }

    SECTION("X uses mapper physical coordinate, not series TimeFrameIndex") {
        // Simulates cross-TimeFrame mapping: time_idx (series index) differs from view-x.
        std::vector<CachedAnalogVertex> mapped;
        mapped.reserve(5);
        for (int i = 0; i < 5; ++i) {
            int64_t const physical_x = 1000 + static_cast<int64_t>(i) * 2;
            mapped.push_back({ClockTicks(physical_x), static_cast<float>(i + 1), TimeFrameIndex{i}});
        }
        cache.setVertices(mapped, TimeFrameIndex{0}, TimeFrameIndex{5});

        auto flat = cache.getVerticesForRange(TimeFrameIndex{0}, TimeFrameIndex{5}, ClockTicks(1000));
        REQUIRE(flat.size() == 10);
        CHECK(std::bit_cast<int32_t>(flat[0]) == 1000);
        CHECK_THAT(flat[1], WithinAbs(1.0f, 0.001f));
        CHECK(std::bit_cast<int32_t>(flat[8]) == 1008);
        CHECK_THAT(flat[9], WithinAbs(5.0f, 0.001f));
    }
}

TEST_CASE("AnalogVertexCache: invalidate", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(100);

    std::vector<CachedAnalogVertex> vertices;
    vertices.reserve(50);
    for (int i = 0; i < 50; ++i) {
        vertices.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.setVertices(vertices, TimeFrameIndex{0}, TimeFrameIndex{50});

    CHECK(cache.isValid());
    CHECK(cache.size() == 50);

    cache.invalidate();

    CHECK_FALSE(cache.isValid());
    CHECK(cache.size() == 0);
    CHECK(cache.isInitialized());// Capacity should remain
}

TEST_CASE("AnalogVertexCache: capacity overflow", "[AnalogVertexCache]") {
    AnalogVertexCache cache;
    cache.initialize(50);// Small capacity

    // Set initial vertices at capacity
    std::vector<CachedAnalogVertex> initial;
    initial.reserve(50);
    for (int i = 0; i < 50; ++i) {
        initial.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.setVertices(initial, TimeFrameIndex{0}, TimeFrameIndex{50});

    CHECK(cache.size() == 50);

    // Append more - should push out old ones
    std::vector<CachedAnalogVertex> append;
    for (int i = 50; i < 60; ++i) {
        append.push_back({ClockTicks(i), static_cast<float>(i * 2), TimeFrameIndex{i}});
    }
    cache.appendVertices(append, TimeFrameIndex{0});

    // Size should still be at capacity
    CHECK(cache.size() == 50);
    // Start should have moved forward (old data pushed out)
    CHECK(cache.cachedStart() == TimeFrameIndex{10});
    CHECK(cache.cachedEnd() == TimeFrameIndex{60});
}

TEST_CASE("AnalogVertexCache: setVertices with zero-capacity does not crash", "[AnalogVertexCache]") {
    // Regression test: when the series timeframe range collapses to zero
    // (e.g., a single data point at time 0 then a huge gap), the cache
    // capacity could be computed as 0. push_back on a zero-capacity
    // circular buffer is a no-op, so m_vertices stays empty. Accessing
    // front()/back() on the empty buffer caused a segfault.
    AnalogVertexCache cache;
    cache.initialize(0);

    std::vector<CachedAnalogVertex> vertices;
    vertices.push_back({ClockTicks(1454), 13.72f, TimeFrameIndex{0}});

    // Must not crash
    cache.setVertices(vertices, TimeFrameIndex{0}, TimeFrameIndex{0});

    // Buffer could not store the vertex, so the cache should be invalid
    CHECK_FALSE(cache.isValid());
    CHECK(cache.size() == 0);
}

TEST_CASE("AnalogVertexCache: extractSegmentedBatch splits ClockTicks gaps and preserves decimation breaks",
          "[AnalogVertexCache]") {
    SECTION("Lossless 64-bit ClockTicks gaps above 2^24 and isolated 1-point filtering") {
        std::int64_t constexpr kBase = 50'000'000;
        AnalogVertexCache cache;
        cache.initialize(64);

        // Segment 0: kBase + {0, 1, 2} (len 3)
        // Gap of 10 ticks -> isolated sample at kBase + 12 (len 1, discarded)
        // Gap of 10 ticks -> Segment 1: kBase + {22, 23, 24, 25} (len 4)
        std::vector<CachedAnalogVertex> const verts{
                {ClockTicks{kBase + 0}, 1.0f, TimeFrameIndex{0}},
                {ClockTicks{kBase + 1}, 2.0f, TimeFrameIndex{1}},
                {ClockTicks{kBase + 2}, 3.0f, TimeFrameIndex{2}},
                {ClockTicks{kBase + 12}, 99.0f, TimeFrameIndex{3}},
                {ClockTicks{kBase + 22}, 4.0f, TimeFrameIndex{4}},
                {ClockTicks{kBase + 23}, 5.0f, TimeFrameIndex{5}},
                {ClockTicks{kBase + 24}, 6.0f, TimeFrameIndex{6}},
                {ClockTicks{kBase + 25}, 7.0f, TimeFrameIndex{7}},
        };
        cache.setVertices(verts, TimeFrameIndex{0}, TimeFrameIndex{8});

        CorePlotting::RenderablePolyLineBatch batch;
        cache.extractSegmentedBatch(
                TimeFrameIndex{0}, TimeFrameIndex{8}, ClockTicks{kBase},
                ClockTicks{2}, 0, batch);

        REQUIRE(batch.line_start_indices == std::vector<int32_t>{0, 3});
        REQUIRE(batch.line_vertex_counts == std::vector<int32_t>{3, 4});
        REQUIRE(batch.vertices.size() == 14U);
        CHECK(std::bit_cast<int32_t>(batch.vertices[0]) == static_cast<int32_t>(kBase + 0));
        CHECK(std::bit_cast<int32_t>(batch.vertices[4]) == static_cast<int32_t>(kBase + 2));
        CHECK(std::bit_cast<int32_t>(batch.vertices[6]) == static_cast<int32_t>(kBase + 22));
        CHECK(std::bit_cast<int32_t>(batch.vertices[12]) == static_cast<int32_t>(kBase + 25));
    }

    SECTION("Segmented min-max decimation never bridges across ClockTicks gaps") {
        AnalogVertexCache cache;
        cache.initialize(4096);

        std::vector<CachedAnalogVertex> verts;
        verts.reserve(1000U);
        // Segment 0: ticks 0..499 (dense, peak at 250 -> y=42.0f)
        for (int i = 0; i < 500; ++i) {
            verts.push_back({ClockTicks{i}, i == 250 ? 42.0f : 0.0f, TimeFrameIndex{i}});
        }
        // Gap of 1000 ticks -> Segment 1: ticks 1500..1999 (dense, trough at 1750 -> y=-35.0f)
        for (int i = 0; i < 500; ++i) {
            verts.push_back({ClockTicks{1500 + i}, i == 250 ? -35.0f : 0.0f, TimeFrameIndex{500 + i}});
        }
        cache.setVertices(verts, TimeFrameIndex{0}, TimeFrameIndex{1000});

        CorePlotting::RenderablePolyLineBatch batch;
        cache.extractSegmentedBatch(
                TimeFrameIndex{0}, TimeFrameIndex{1000}, ClockTicks{0},
                ClockTicks{5}, 32, batch);

        REQUIRE(batch.line_start_indices.size() == 2U);
        REQUIRE(batch.line_vertex_counts.size() == 2U);
        REQUIRE(batch.line_vertex_counts[0] < 500);
        REQUIRE(batch.line_vertex_counts[1] < 500);

        auto seg_t = [&](size_t s, int k) -> int32_t {
            int const idx = batch.line_start_indices[s] + k;
            return std::bit_cast<int32_t>(batch.vertices[static_cast<size_t>(idx) * 2U]);
        };
        auto seg_y = [&](size_t s, int k) -> float {
            int const idx = batch.line_start_indices[s] + k;
            return batch.vertices[static_cast<size_t>(idx) * 2U + 1U];
        };

        CHECK(seg_t(0U, 0) == 0);
        CHECK(seg_t(0U, batch.line_vertex_counts[0] - 1) == 499);
        CHECK(seg_t(1U, 0) == 1500);
        CHECK(seg_t(1U, batch.line_vertex_counts[1] - 1) == 1999);

        bool saw_peak = false;
        for (int k = 0; k < batch.line_vertex_counts[0]; ++k) {
            CHECK(seg_t(0U, k) <= 499);
            if (seg_y(0U, k) == 42.0f) {
                saw_peak = true;
            }
        }
        CHECK(saw_peak);

        bool saw_trough = false;
        for (int k = 0; k < batch.line_vertex_counts[1]; ++k) {
            CHECK(seg_t(1U, k) >= 1500);
            if (seg_y(1U, k) == -35.0f) {
                saw_trough = true;
            }
        }
        CHECK(saw_trough);
    }
}

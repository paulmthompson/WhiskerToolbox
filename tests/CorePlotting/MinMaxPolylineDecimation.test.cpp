/**
 * @file MinMaxPolylineDecimation.test.cpp
 * @brief Unit tests for `CorePlotting::decimatePolyLineBatchMinMax`.
 */

#include "CorePlotting/LineDecimation/MinMaxPolylineDecimation.hpp"
#include "CorePlotting/Transformers/GapDetector.hpp"

#include "TimeFrame/ClockTicks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <glm/glm.hpp>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {

[[nodiscard]] CorePlotting::RenderablePolyLineBatch makeStrip(
        std::vector<float> verts,
        glm::vec4 const color = {1.0f, 0.0f, 0.0f, 1.0f}) {
    CorePlotting::RenderablePolyLineBatch b;
    b.vertices = std::move(verts);
    b.line_start_indices.push_back(0);
    b.line_vertex_counts.push_back(static_cast<int32_t>(b.vertices.size() / 2U));
    b.global_color = color;
    return b;
}

}// namespace

TEST_CASE("decimatePolyLineBatchMinMax is identity when bucket_count is zero",
          "[CorePlotting][MinMaxPolylineDecimation]") {
    std::vector<float> v;
    for (int i = 0; i < 200; ++i) {
        float const x = static_cast<float>(i);
        float const y = std::sin(x * 0.1f);
        v.push_back(x);
        v.push_back(y);
    }
    auto const in = makeStrip(std::move(v));
    auto const out = CorePlotting::decimatePolyLineBatchMinMax(in, CorePlotting::MinMaxDecimationParams{0});
    REQUIRE(out.vertices == in.vertices);
    REQUIRE(out.line_start_indices == in.line_start_indices);
    REQUIRE(out.line_vertex_counts == in.line_vertex_counts);
}

TEST_CASE("decimatePolyLineBatchMinMax preserves first and last vertices",
          "[CorePlotting][MinMaxPolylineDecimation]") {
    std::vector<float> v;
    for (int i = 0; i < 500; ++i) {
        float const x = static_cast<float>(i);
        float const y = static_cast<float>(i % 17) * 0.1f;
        v.push_back(x);
        v.push_back(y);
    }
    auto const in = makeStrip(std::move(v));
    auto const out = CorePlotting::decimatePolyLineBatchMinMax(in, CorePlotting::MinMaxDecimationParams{64});
    REQUIRE(!out.vertices.empty());
    REQUIRE(out.vertices[0] == in.vertices[0]);
    REQUIRE(out.vertices[1] == in.vertices[1]);
    size_t const n = in.vertices.size();
    REQUIRE(out.vertices[out.vertices.size() - 2U] == in.vertices[n - 2U]);
    REQUIRE(out.vertices[out.vertices.size() - 1U] == in.vertices[n - 1U]);
}

TEST_CASE("decimatePolyLineBatchMinMax reduces vertex count for dense strips",
          "[CorePlotting][MinMaxPolylineDecimation]") {
    std::vector<float> v;
    for (int i = 0; i < 10'000; ++i) {
        float const x = static_cast<float>(i);
        v.push_back(x);
        v.push_back(std::sin(x * 0.02f));
    }
    auto const in = makeStrip(std::move(v));
    auto const out = CorePlotting::decimatePolyLineBatchMinMax(in, CorePlotting::MinMaxDecimationParams{256});
    REQUIRE(out.vertices.size() < in.vertices.size());
    REQUIRE(out.vertices.size() % 2U == 0U);
}

TEST_CASE("decimatePolyLineBatchMinMax handles two independent lines",
          "[CorePlotting][MinMaxPolylineDecimation]") {
    CorePlotting::RenderablePolyLineBatch in;
    // Line 0: 0..99
    for (int i = 0; i < 100; ++i) {
        in.vertices.push_back(static_cast<float>(i));
        in.vertices.push_back(static_cast<float>(i % 5));
    }
    // Line 1: 200..399 in x
    for (int i = 0; i < 100; ++i) {
        in.vertices.push_back(200.0f + static_cast<float>(i));
        in.vertices.push_back(static_cast<float>((i * 3) % 7));
    }
    in.line_start_indices.push_back(0);
    in.line_vertex_counts.push_back(100);
    in.line_start_indices.push_back(100);
    in.line_vertex_counts.push_back(100);

    auto const out = CorePlotting::decimatePolyLineBatchMinMax(in, CorePlotting::MinMaxDecimationParams{16});
    REQUIRE(out.line_start_indices.size() == 2U);
    REQUIRE(out.line_vertex_counts.size() == 2U);
    REQUIRE(out.line_start_indices[0] == 0);
    REQUIRE(out.line_start_indices[1] == out.line_vertex_counts[0]);
    int const total_v = out.line_vertex_counts[0] + out.line_vertex_counts[1];
    REQUIRE(static_cast<int>(out.vertices.size()) == total_v * 2);
}

TEST_CASE("decimatePolyLineBatchMinMax returns input on topology mismatch",
          "[CorePlotting][MinMaxPolylineDecimation]") {
    CorePlotting::RenderablePolyLineBatch in;
    in.vertices = {0.0f, 0.0f, 1.0f, 1.0f, 2.0f, 2.0f};
    in.line_start_indices.push_back(0);
    // missing line_vertex_counts on purpose
    auto const out = CorePlotting::decimatePolyLineBatchMinMax(in, CorePlotting::MinMaxDecimationParams{8});
    REQUIRE(out.vertices == in.vertices);
}

TEST_CASE("decimatePolyLineBatchMinMax correctly decimates integer-time batches",
          "[CorePlotting][MinMaxPolylineDecimation]") {
    CorePlotting::RenderablePolyLineBatch in;
    in.is_integer_time = true;
    in.view_start_time = 2000000;
    in.global_color = {1.0f, 1.0f, 0.0f, 1.0f};

    int32_t const base_time = 2331543;
    for (int i = 0; i < 10000; ++i) {
        int32_t const t = base_time + i;
        float const y = std::sin(static_cast<float>(i) * 0.05f);
        in.vertices.push_back(std::bit_cast<float>(t));
        in.vertices.push_back(y);
    }
    in.line_start_indices.push_back(0);
    in.line_vertex_counts.push_back(10000);

    auto const out = CorePlotting::decimatePolyLineBatchMinMax(in, CorePlotting::MinMaxDecimationParams{256});

    REQUIRE(out.is_integer_time == true);
    REQUIRE(out.view_start_time == 2000000);
    REQUIRE(out.vertices.size() < in.vertices.size());
    REQUIRE(out.vertices.size() >= 4U);
    REQUIRE(out.vertices.size() % 2U == 0U);

    // Verify first and last integer timestamps are preserved
    REQUIRE(std::bit_cast<int32_t>(out.vertices[0]) == base_time);
    REQUIRE(std::bit_cast<int32_t>(out.vertices[out.vertices.size() - 2U]) == base_time + 9999);
}

TEST_CASE("decimatePolyLineBatchMinMax preserves multi-segment GapDetector breaks and endpoints",
          "[CorePlotting][MinMaxPolylineDecimation][GapDetector]") {
    SECTION("Float-time GapDetector output with three segments separated by large ClockTicks gaps") {
        // Segment 0: [0..1999] (dense, will decimate), spike at i=500 -> y=50.0f
        // Gap: 2000..4999
        // Segment 1: [5000..5004] (short 5-sample island, stays raw)
        // Gap: 5005..9999
        // Segment 2: [10000..11999] (dense, will decimate), trough at i=11000 -> y=-40.0f
        std::vector<ClockTicks> times;
        std::vector<float> values;
        times.reserve(4005U);
        values.reserve(4005U);

        for (int i = 0; i < 2000; ++i) {
            times.emplace_back(i);
            values.push_back(i == 500 ? 50.0f : std::sin(static_cast<float>(i) * 0.05f));
        }
        for (int i = 5000; i < 5005; ++i) {
            times.emplace_back(i);
            values.push_back(static_cast<float>(i - 5000));
        }
        for (int i = 10000; i < 12000; ++i) {
            times.emplace_back(i);
            values.push_back(i == 11000 ? -40.0f : std::cos(static_cast<float>(i) * 0.05f));
        }

        CorePlotting::GapDetector detector;
        detector.setMaxStepTicks(ClockTicks{5});
        auto const segmented = detector.transform(times, values);
        REQUIRE(segmented.line_start_indices.size() == 3U);
        REQUIRE(segmented.line_vertex_counts == std::vector<int32_t>{2000, 5, 2000});

        auto const decimated = CorePlotting::decimatePolyLineBatchMinMax(
                segmented, CorePlotting::MinMaxDecimationParams{64});

        REQUIRE(decimated.line_start_indices.size() == 3U);
        REQUIRE(decimated.line_vertex_counts.size() == 3U);
        REQUIRE(decimated.line_vertex_counts[0] < 2000);
        REQUIRE(decimated.line_vertex_counts[1] == 5);
        REQUIRE(decimated.line_vertex_counts[2] < 2000);

        // Verify contiguous strip offsets and exact segment endpoints (never bridged across gaps)
        auto seg_x = [&](std::size_t seg_idx, int vertex_in_seg) -> float {
            int const v_idx = decimated.line_start_indices[seg_idx] + vertex_in_seg;
            return decimated.vertices[static_cast<std::size_t>(v_idx) * 2U];
        };
        auto seg_y = [&](std::size_t seg_idx, int vertex_in_seg) -> float {
            int const v_idx = decimated.line_start_indices[seg_idx] + vertex_in_seg;
            return decimated.vertices[static_cast<std::size_t>(v_idx) * 2U + 1U];
        };

        REQUIRE(decimated.line_start_indices[0] == 0);
        REQUIRE(decimated.line_start_indices[1] == decimated.line_vertex_counts[0]);
        REQUIRE(decimated.line_start_indices[2] ==
                decimated.line_vertex_counts[0] + decimated.line_vertex_counts[1]);

        REQUIRE(seg_x(0U, 0) == 0.0f);
        REQUIRE(seg_x(0U, decimated.line_vertex_counts[0] - 1) == 1999.0f);
        REQUIRE(seg_x(1U, 0) == 5000.0f);
        REQUIRE(seg_x(1U, 4) == 5004.0f);
        REQUIRE(seg_x(2U, 0) == 10000.0f);
        REQUIRE(seg_x(2U, decimated.line_vertex_counts[2] - 1) == 11999.0f);

        // Verify extrema preserved within their own segments and no vertex lands inside a gap
        bool found_peak_seg0 = false;
        for (int k = 0; k < decimated.line_vertex_counts[0]; ++k) {
            float const x = seg_x(0U, k);
            REQUIRE(x >= 0.0f);
            REQUIRE(x <= 1999.0f);
            if (seg_y(0U, k) == 50.0f) {
                found_peak_seg0 = true;
            }
        }
        REQUIRE(found_peak_seg0);

        bool found_trough_seg2 = false;
        for (int k = 0; k < decimated.line_vertex_counts[2]; ++k) {
            float const x = seg_x(2U, k);
            REQUIRE(x >= 10000.0f);
            REQUIRE(x <= 11999.0f);
            if (seg_y(2U, k) == -40.0f) {
                found_trough_seg2 = true;
            }
        }
        REQUIRE(found_trough_seg2);
    }

    SECTION("Integer-time GapDetector::segmentByGaps output above 2^24 decimates per segment") {
        std::int32_t constexpr kBase = 30'000'000;
        std::vector<CorePlotting::MappedAnalogVertex> vertices;
        vertices.reserve(2000U);

        // Segment 0: kBase + [0..999]
        for (int i = 0; i < 1000; ++i) {
            std::int32_t const t = kBase + i;
            vertices.emplace_back(
                    std::bit_cast<float>(t),
                    std::sin(static_cast<float>(i) * 0.03f),
                    ClockTicks{t});
        }
        // Gap of 500 ticks, Segment 1: kBase + [1500..2499]
        for (int i = 1500; i < 2500; ++i) {
            std::int32_t const t = kBase + i;
            vertices.emplace_back(
                    std::bit_cast<float>(t),
                    std::cos(static_cast<float>(i) * 0.03f),
                    ClockTicks{t});
        }

        CorePlotting::GapDetector::Config cfg;
        cfg.gap_spec.max_step_ticks = ClockTicks{2};
        auto segmented = CorePlotting::GapDetector::segmentByGaps(vertices, cfg);
        segmented.is_integer_time = true;
        segmented.view_start_time = kBase;

        REQUIRE(segmented.line_start_indices.size() == 2U);

        auto const decimated = CorePlotting::decimatePolyLineBatchMinMax(
                segmented, CorePlotting::MinMaxDecimationParams{32});

        REQUIRE(decimated.is_integer_time == true);
        REQUIRE(decimated.view_start_time == kBase);
        REQUIRE(decimated.line_start_indices.size() == 2U);
        REQUIRE(decimated.line_vertex_counts[0] < 1000);
        REQUIRE(decimated.line_vertex_counts[1] < 1000);

        auto seg_t = [&](std::size_t seg_idx, int vertex_in_seg) -> std::int32_t {
            int const v_idx = decimated.line_start_indices[seg_idx] + vertex_in_seg;
            return std::bit_cast<std::int32_t>(decimated.vertices[static_cast<std::size_t>(v_idx) * 2U]);
        };

        REQUIRE(seg_t(0U, 0) == kBase);
        REQUIRE(seg_t(0U, decimated.line_vertex_counts[0] - 1) == kBase + 999);
        REQUIRE(seg_t(1U, 0) == kBase + 1500);
        REQUIRE(seg_t(1U, decimated.line_vertex_counts[1] - 1) == kBase + 2499);
    }
}

/**
 * @file AnalogDifference.cpp
 * @brief Implementation of gap-aware analog time series differencing container transform
 */

#include "AnalogDifference.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/SegmentGapPolicy.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

struct DifferenceGeometry {
    std::ptrdiff_t off_a{0};
    std::ptrdiff_t off_b{0};
    std::size_t left_edge{0U};
    std::size_t right_edge{0U};
    float sample_inv_scale{1.0f};
};

[[nodiscard]] DifferenceGeometry resolveGeometry(DifferenceMethod method, int window) noexcept {
    assert(window >= 1);
    auto const w = static_cast<std::size_t>(window);
    auto const ws = static_cast<std::ptrdiff_t>(window);
    switch (method) {
        case DifferenceMethod::Backward:
            return DifferenceGeometry{
                    .off_a = -ws,
                    .off_b = 0,
                    .left_edge = w,
                    .right_edge = 0U,
                    .sample_inv_scale = 1.0f};
        case DifferenceMethod::Forward:
            return DifferenceGeometry{
                    .off_a = 0,
                    .off_b = ws,
                    .left_edge = 0U,
                    .right_edge = w,
                    .sample_inv_scale = 1.0f};
        case DifferenceMethod::Central:
            return DifferenceGeometry{
                    .off_a = -ws,
                    .off_b = ws,
                    .left_edge = w,
                    .right_edge = w,
                    .sample_inv_scale = 1.0f / (2.0f * static_cast<float>(window))};
    }
    return {};
}

[[nodiscard]] std::size_t clampToSegment(
        std::ptrdiff_t idx,
        Neuralyzer::Time::ContiguousIndexSegment const & seg) noexcept {
    auto const lo = static_cast<std::ptrdiff_t>(seg.begin_idx);
    auto const hi = static_cast<std::ptrdiff_t>(seg.end_idx - 1U);
    if (idx <= lo) {
        return seg.begin_idx;
    }
    if (idx >= hi) {
        return seg.end_idx - 1U;
    }
    return static_cast<std::size_t>(idx);
}

void computeInteriorConstantScale(
        float const * src,
        float * dst,
        std::size_t count,
        DifferenceGeometry const & geom,
        float inv_scale) noexcept {
    float const * const src_a = src + geom.off_a;
    float const * const src_b = src + geom.off_b;
    for (std::size_t i = 0U; i < count; ++i) {
        dst[i] = (src_b[i] - src_a[i]) * inv_scale;
    }
}

void computeInteriorVariableTicks(
        float const * src,
        std::int64_t const * ticks,
        float * dst,
        std::size_t count,
        DifferenceGeometry const & geom) noexcept {
    float const * const src_a = src + geom.off_a;
    float const * const src_b = src + geom.off_b;
    std::int64_t const * const t_a = ticks + geom.off_a;
    std::int64_t const * const t_b = ticks + geom.off_b;
    float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
    for (std::size_t i = 0U; i < count; ++i) {
        std::int64_t const dt = t_b[i] - t_a[i];
        if (dt == 0) {
            dst[i] = kNaN;
        } else {
            double const dv = static_cast<double>(src_b[i]) - static_cast<double>(src_a[i]);
            dst[i] = static_cast<float>(dv / static_cast<double>(dt));
        }
    }
}

void fillClampedRange(
        float const * data,
        std::int64_t const * ticks,
        float * dst_full,
        Neuralyzer::Time::ContiguousIndexSegment const & seg,
        DifferenceGeometry const & geom,
        Neuralyzer::Time::ContiguousIndexSegment const & range,
        DerivativeScaling scaling,
        std::optional<std::int64_t> uniform_step) noexcept {
    float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
    for (std::size_t global_i = range.begin_idx; global_i < range.end_idx; ++global_i) {
        auto const gi = static_cast<std::ptrdiff_t>(global_i);
        std::size_t const idx_a = clampToSegment(gi + geom.off_a, seg);
        std::size_t const idx_b = clampToSegment(gi + geom.off_b, seg);

        if (scaling == DerivativeScaling::PerSample) {
            dst_full[global_i] = (data[idx_b] - data[idx_a]) * geom.sample_inv_scale;
        } else if (idx_a == idx_b) {
            dst_full[global_i] = 0.0f;
        } else if (uniform_step.has_value()) {
            double const dt = static_cast<double>(
                                      static_cast<std::ptrdiff_t>(idx_b) - static_cast<std::ptrdiff_t>(idx_a)) *
                              static_cast<double>(*uniform_step);
            double const dv = static_cast<double>(data[idx_b]) - static_cast<double>(data[idx_a]);
            dst_full[global_i] = static_cast<float>(dv / dt);
        } else {
            std::int64_t const dt = ticks[idx_b] - ticks[idx_a];
            if (dt == 0) {
                dst_full[global_i] = kNaN;
            } else {
                double const dv =
                        static_cast<double>(data[idx_b]) - static_cast<double>(data[idx_a]);
                dst_full[global_i] = static_cast<float>(dv / static_cast<double>(dt));
            }
        }
    }
}

}// namespace

auto analogDifference(
        AnalogTimeSeries const & input,
        AnalogDifferenceParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<AnalogTimeSeries> {

    int const window = params.window.value();
    if (window < 1) {
        ctx.logMessage("AnalogDifference: window must be >= 1");
        return nullptr;
    }

    std::size_t const n = input.getNumSamples();
    if (n == 0U) {
        ctx.logMessage("AnalogDifference: input is empty");
        return nullptr;
    }

    auto const & time_storage = input.getTimeStorage();
    if (!time_storage || time_storage->size() != n) {
        ctx.logMessage("AnalogDifference: data and time storage size mismatch");
        return nullptr;
    }

    std::vector<float> fallback_values;
    std::span<float const> data = input.getAnalogTimeSeries();
    if (data.empty()) {
        fallback_values.reserve(n);
        for (auto const & sample: input.getAllSamples()) {
            fallback_values.push_back(sample.value());
        }
        data = fallback_values;
    }

    ctx.reportProgress(0);

    auto const segments = detail::queryContiguousSegments(input, params.gap_policy, ctx);
    if (!segments || segments->empty()) {
        return nullptr;
    }

    DifferenceGeometry const geom = resolveGeometry(params.method, window);
    DerivativeScaling const scaling = params.scaling;
    DifferenceEdgePolicy const edge_policy = params.edge_policy;
    TimeFrame const * const clock = input.getTimeFrame().get();

    // Hoist clock-uniformity check and optional tick materialization outside all loops
    std::optional<std::int64_t> const uniform_step =
            (scaling == DerivativeScaling::PerClockTick)
                    ? detail::uniformDenseClockStep(*time_storage, clock)
                    : std::nullopt;
    bool const use_const_scale =
            (scaling == DerivativeScaling::PerSample) || uniform_step.has_value();
    float const interior_inv_scale =
            (scaling == DerivativeScaling::PerSample)
                    ? geom.sample_inv_scale
                    : (uniform_step.has_value()
                               ? static_cast<float>(
                                         1.0 / (static_cast<double>(geom.off_b - geom.off_a) *
                                                static_cast<double>(*uniform_step)))
                               : 1.0f);

    std::vector<std::int64_t> materialized_ticks;
    if (!use_const_scale) {
        materialized_ticks = detail::materializeSampleClockTicks(*time_storage, clock);
    }
    std::int64_t const * const ticks_ptr =
            materialized_ticks.empty() ? nullptr : materialized_ticks.data();

    // --- Skip policy: emit only complete-window interior slices ---
    if (edge_policy == DifferenceEdgePolicy::Skip) {
        std::size_t const min_seg_len = geom.left_edge + geom.right_edge + 1U;
        std::vector<Neuralyzer::Time::ContiguousIndexSegment> kept_ranges;
        kept_ranges.reserve(segments->size());
        std::size_t total_kept = 0U;

        for (auto const & seg: *segments) {
            if (seg.size() < min_seg_len) {
                continue;
            }
            std::size_t const i_begin = seg.begin_idx + geom.left_edge;
            std::size_t const i_end = seg.end_idx - geom.right_edge;
            kept_ranges.push_back(
                    Neuralyzer::Time::ContiguousIndexSegment{
                            .begin_idx = i_begin,
                            .end_idx = i_end});
            total_kept += (i_end - i_begin);
        }

        if (total_kept == 0U) {
            ctx.logMessage("AnalogDifference: Skip policy eliminated all samples");
            return nullptr;
        }

        std::vector<float> out_values(total_kept);
        std::size_t dst_cursor = 0U;

        for (auto const & range: kept_ranges) {
            if (ctx.shouldCancel()) {
                return nullptr;
            }
            std::size_t const count = range.size();
            if (use_const_scale) {
                computeInteriorConstantScale(
                        data.data() + range.begin_idx,
                        out_values.data() + dst_cursor,
                        count,
                        geom,
                        interior_inv_scale);
            } else {
                computeInteriorVariableTicks(
                        data.data() + range.begin_idx,
                        ticks_ptr + range.begin_idx,
                        out_values.data() + dst_cursor,
                        count,
                        geom);
            }
            dst_cursor += count;
        }

        auto out_time_storage = detail::buildSubsetTimeStorage(*time_storage, kept_ranges);
        auto result = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(out_values))),
                std::move(out_time_storage));
        if (auto tf = input.getTimeFrame()) {
            result->setTimeFrame(std::move(tf));
        }
        ctx.reportProgress(100);
        return result;
    }

    // --- Size-preserving policies (NaN, Zero, Clamp): share input TimeIndexStorage in O(1) ---
    std::vector<float> out_values(n);
    float const edge_fill =
            (edge_policy == DifferenceEdgePolicy::NaN)
                    ? std::numeric_limits<float>::quiet_NaN()
                    : 0.0f;

    for (auto const & seg: *segments) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }
        std::size_t const seg_len = seg.size();
        if (seg_len == 0U) {
            continue;
        }

        std::size_t const left_end = seg.begin_idx + std::min(geom.left_edge, seg_len);
        std::size_t const right_begin =
                (seg_len > geom.right_edge) ? (seg.end_idx - geom.right_edge) : seg.begin_idx;
        std::size_t const interior_begin = left_end;
        std::size_t const interior_end = std::max(interior_begin, right_begin);

        // 1. Left edge (<= window samples)
        if (interior_begin > seg.begin_idx) {
            if (edge_policy == DifferenceEdgePolicy::Clamp) {
                fillClampedRange(
                        data.data(),
                        ticks_ptr,
                        out_values.data(),
                        seg,
                        geom,
                        Neuralyzer::Time::ContiguousIndexSegment{
                                .begin_idx = seg.begin_idx,
                                .end_idx = interior_begin},
                        scaling,
                        uniform_step);
            } else {
                std::fill(
                        out_values.data() + seg.begin_idx,
                        out_values.data() + interior_begin,
                        edge_fill);
            }
        }

        // 2. Branchless interior
        if (interior_end > interior_begin) {
            std::size_t const count = interior_end - interior_begin;
            if (use_const_scale) {
                computeInteriorConstantScale(
                        data.data() + interior_begin,
                        out_values.data() + interior_begin,
                        count,
                        geom,
                        interior_inv_scale);
            } else {
                computeInteriorVariableTicks(
                        data.data() + interior_begin,
                        ticks_ptr + interior_begin,
                        out_values.data() + interior_begin,
                        count,
                        geom);
            }
        }

        // 3. Right edge (<= window samples)
        if (seg.end_idx > interior_end) {
            if (edge_policy == DifferenceEdgePolicy::Clamp) {
                fillClampedRange(
                        data.data(),
                        ticks_ptr,
                        out_values.data(),
                        seg,
                        geom,
                        Neuralyzer::Time::ContiguousIndexSegment{
                                .begin_idx = interior_end,
                                .end_idx = seg.end_idx},
                        scaling,
                        uniform_step);
            } else {
                std::fill(
                        out_values.data() + interior_end,
                        out_values.data() + seg.end_idx,
                        edge_fill);
            }
        }
    }

    auto result = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(out_values))),
            time_storage);
    if (auto tf = input.getTimeFrame()) {
        result->setTimeFrame(std::move(tf));
    }
    ctx.reportProgress(100);
    return result;
}

void annotateAnalogDifferenceSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "method").tooltip =
            "Backward: (x[i] - x[i-w]) / dt. "
            "Central: (x[i+w] - x[i-w]) / dt. "
            "Forward: (x[i+w] - x[i]) / dt.";
    requireField(schema, "window").tooltip =
            "Lag in samples within each contiguous segment for the difference window";
    requireField(schema, "edge_policy").tooltip =
            "How to handle samples where the window extends beyond segment or series boundaries";
    annotateDerivativeScalingSchema(schema, "scaling");
    annotateSegmentGapPolicySchema(schema, "gap_policy");
}

}// namespace Neuralyzer::Transforms::V2::Examples

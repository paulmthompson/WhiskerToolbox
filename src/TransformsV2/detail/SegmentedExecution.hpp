/**
 * @file SegmentedExecution.hpp
 * @brief Shared physical `ClockTicks` segment querying, timestamp resolution, and chunked 1D execution
 *
 * Centralizes how temporal container transforms obtain contiguous `ClockTicks` segments (hoisted
 * once per container via `DerivedPropertyCache` + `GapSegmentsTag`), detect uniform-step dense
 * clocks for $O(1)$ constant-`dt` fast paths, materialize physical timestamps without per-sample
 * virtual dispatch, build subset `TimeIndexStorage` preserving dense representations when possible,
 * and run chunk-local kernels over `AnalogTimeSeries` while applying `ShortChunkPolicy` to short
 * segments.
 *
 * @note Internal execution helper for `TransformsV2` algorithms; does not perform gap imputation
 *       or uncertainty propagation.
 */
#ifndef NEURALYZER_V2_DETAIL_SEGMENTED_EXECUTION_HPP
#define NEURALYZER_V2_DETAIL_SEGMENTED_EXECUTION_HPP

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DerivedPropertyCache.hpp"
#include "DataManager/GapSegmentsTag.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TemporalGapSegmentation.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/SegmentGapPolicy.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::detail {

/**
 * @brief Convert @p tfi to physical `ClockTicks` under @p clock, linearly extrapolating beyond
 *        clock boundaries with local boundary step (matching `partitionContiguousSegments` and
 *        `CouplingStencil` virtual-frame clock extrapolation).
 */
[[nodiscard]] inline std::int64_t extrapolateFrameClockTicks(
        TimeFrameIndex const tfi,
        TimeFrame const * clock) noexcept {
    std::int64_t const raw = tfi.getValue();
    if (clock == nullptr) {
        return raw;
    }
    auto const total = static_cast<std::int64_t>(clock->getTotalFrameCount());
    if (total <= 0) {
        return raw;
    }
    if (raw >= 0 && raw < total) {
        return clock->getTimeAtIndex(tfi).getValue();
    }
    auto const clamp_add = [](std::int64_t const a, std::int64_t const b) noexcept -> std::int64_t {
        if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) {
            return std::numeric_limits<std::int64_t>::max();
        }
        if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b) {
            return std::numeric_limits<std::int64_t>::min();
        }
        return a + b;
    };
    auto const clamp_sub = [](std::int64_t const a, std::int64_t const b) noexcept -> std::int64_t {
        if (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) {
            return std::numeric_limits<std::int64_t>::min();
        }
        if (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) {
            return std::numeric_limits<std::int64_t>::max();
        }
        return a - b;
    };
    auto const clamp_mul_non_neg =
            [](std::int64_t const a, std::int64_t const b) noexcept -> std::int64_t {
        if (a <= 0 || b <= 0) {
            return 0;
        }
        if (a > std::numeric_limits<std::int64_t>::max() / b) {
            return std::numeric_limits<std::int64_t>::max();
        }
        return a * b;
    };

    if (raw < 0) {
        std::int64_t const t0 = clock->getTimeAtIndex(TimeFrameIndex{0}).getValue();
        std::int64_t step0 = 1;
        if (total >= 2) {
            std::int64_t const t1 = clock->getTimeAtIndex(TimeFrameIndex{1}).getValue();
            step0 = std::max<std::int64_t>(1, clamp_sub(t1, t0));
        }
        return clamp_sub(t0, clamp_mul_non_neg(clamp_sub(0, raw), step0));
    }
    std::int64_t const t_last = clock->getTimeAtIndex(TimeFrameIndex{total - 1}).getValue();
    std::int64_t step_end = 1;
    if (total >= 2) {
        std::int64_t const t_prev = clock->getTimeAtIndex(TimeFrameIndex{total - 2}).getValue();
        step_end = std::max<std::int64_t>(1, clamp_sub(t_last, t_prev));
    }
    return clamp_add(t_last, clamp_mul_non_neg(clamp_sub(raw, total - 1), step_end));
}

/**
 * @brief Resolve the effective physical `ClockTicks` timestamp at storage position @p idx.
 *
 * @pre `idx < storage.size()`
 *
 * Uses @p clock when non-null and linearly extrapolates beyond `[0, total_frames)` using the
 * boundary tick step, matching `Neuralyzer::Time::partitionContiguousSegments`.
 */
[[nodiscard]] inline ClockTicks resolveSampleClockTicks(
        TimeIndexStorage const & storage,
        TimeFrame const * clock,
        std::size_t idx) noexcept {
    return ClockTicks{extrapolateFrameClockTicks(storage.getTimeFrameIndexAt(idx), clock)};
}

/**
 * @brief Return the exact constant positive `ClockTicks` step between adjacent storage indices
 *        when @p storage is dense and @p clock is either null or uniform covering all stored indices.
 *
 * When this returns a value `step > 0`, for every pair of storage positions `(a, b)`,
 * `T(b) - T(a) == (b - a) * step` holds exactly, enabling branchless constant-`inv_dt` loops.
 */
[[nodiscard]] inline std::optional<std::int64_t> uniformDenseClockStep(
        TimeIndexStorage const & storage,
        TimeFrame const * clock) noexcept {
    auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&storage);
    if (dense == nullptr) {
        return std::nullopt;
    }
    std::size_t const n = dense->size();
    if (clock == nullptr || clock->getTotalFrameCount() <= 0) {
        return std::int64_t{1};
    }
    if (n < 2U) {
        ClockStepSummary const & summary = clock->stepSummary();
        if (summary.is_uniform && summary.nominal_step_ticks.getValue() > 0) {
            return summary.nominal_step_ticks.getValue();
        }
        return std::nullopt;
    }
    ClockStepSummary const & summary = clock->stepSummary();
    if (!summary.is_uniform || summary.nominal_step_ticks.getValue() <= 0) {
        return std::nullopt;
    }
    std::int64_t const start_val = dense->getStartIndex().getValue();
    auto const total_frames = static_cast<std::int64_t>(clock->getTotalFrameCount());
    bool const in_bounds =
            (start_val >= 0) &&
            (static_cast<std::uint64_t>(start_val) + static_cast<std::uint64_t>(n) <=
             static_cast<std::uint64_t>(total_frames));
    if (!in_bounds) {
        return std::nullopt;
    }
    return summary.nominal_step_ticks.getValue();
}

/**
 * @brief Materialize physical `ClockTicks` for every storage position `[0, storage.size())`
 *        in a single pass without per-sample virtual dispatch on dense or sparse storage.
 */
[[nodiscard]] inline std::vector<std::int64_t> materializeSampleClockTicks(
        TimeIndexStorage const & storage,
        TimeFrame const * clock) {
    std::size_t const n = storage.size();
    std::vector<std::int64_t> ticks(n);
    if (n == 0U) {
        return ticks;
    }

    auto const total_frames =
            (clock != nullptr) ? static_cast<std::int64_t>(clock->getTotalFrameCount()) : 0;
    auto const resolve = [clock](std::int64_t const raw) noexcept -> std::int64_t {
        return extrapolateFrameClockTicks(TimeFrameIndex{raw}, clock);
    };

    if (auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&storage)) {
        std::int64_t const start = dense->getStartIndex().getValue();
        if (clock == nullptr || total_frames <= 0) {
            for (std::size_t i = 0U; i < n; ++i) {
                ticks[i] = start + static_cast<std::int64_t>(i);
            }
        } else if (start >= 0 &&
                   static_cast<std::uint64_t>(start) + static_cast<std::uint64_t>(n) <=
                           static_cast<std::uint64_t>(total_frames)) {
            for (std::size_t i = 0U; i < n; ++i) {
                ticks[i] = clock->getTimeAtIndex(
                                        TimeFrameIndex{start + static_cast<std::int64_t>(i)})
                                   .getValue();
            }
        } else {
            for (std::size_t i = 0U; i < n; ++i) {
                ticks[i] = resolve(start + static_cast<std::int64_t>(i));
            }
        }
        return ticks;
    }

    if (auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(&storage)) {
        auto const & indices = sparse->getTimeIndices();
        if (clock == nullptr || total_frames <= 0) {
            for (std::size_t i = 0U; i < n; ++i) {
                ticks[i] = indices[i].getValue();
            }
        } else {
            for (std::size_t i = 0U; i < n; ++i) {
                ticks[i] = resolve(indices[i].getValue());
            }
        }
        return ticks;
    }

    for (std::size_t i = 0U; i < n; ++i) {
        ticks[i] = resolve(storage.getTimeFrameIndexAt(i).getValue());
    }
    return ticks;
}

/**
 * @brief Build a `TimeIndexStorage` covering the union of sorted half-open storage index ranges
 *        @p kept_ranges from @p orig_storage.
 *
 * @pre Every range `r` in @p kept_ranges satisfies `r.begin_idx <= r.end_idx <= orig_storage.size()`.
 *
 * Returns an $O(1)$ `DenseTimeIndexStorage` when @p orig_storage is dense and @p kept_ranges
 * consists of a single contiguous range; otherwise avoids per-element virtual dispatch.
 */
[[nodiscard]] inline std::shared_ptr<TimeIndexStorage> buildSubsetTimeStorage(
        TimeIndexStorage const & orig_storage,
        std::span<Neuralyzer::Time::ContiguousIndexSegment const> kept_ranges) {
    if (kept_ranges.empty()) {
        return TimeIndexStorageFactory::createDenseFromZero(0U);
    }

    auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&orig_storage);
    if (dense != nullptr && kept_ranges.size() == 1U) {
        auto const & r = kept_ranges[0];
        TimeFrameIndex const start{
                dense->getStartIndex().getValue() + static_cast<std::int64_t>(r.begin_idx)};
        return TimeIndexStorageFactory::createDense(start, r.size());
    }

    std::size_t total_count = 0U;
    for (auto const & r: kept_ranges) {
        total_count += r.size();
    }

    std::vector<TimeFrameIndex> kept_times;
    kept_times.reserve(total_count);

    if (dense != nullptr) {
        std::int64_t const start = dense->getStartIndex().getValue();
        for (auto const & r: kept_ranges) {
            for (std::size_t i = r.begin_idx; i < r.end_idx; ++i) {
                kept_times.emplace_back(start + static_cast<std::int64_t>(i));
            }
        }
    } else if (auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(&orig_storage)) {
        auto const & indices = sparse->getTimeIndices();
        for (auto const & r: kept_ranges) {
            kept_times.insert(
                    kept_times.end(),
                    indices.begin() + static_cast<std::ptrdiff_t>(r.begin_idx),
                    indices.begin() + static_cast<std::ptrdiff_t>(r.end_idx));
        }
    } else {
        for (auto const & r: kept_ranges) {
            for (std::size_t i = r.begin_idx; i < r.end_idx; ++i) {
                kept_times.push_back(orig_storage.getTimeFrameIndexAt(i));
            }
        }
    }

    return std::make_shared<SparseTimeIndexStorage>(std::move(kept_times));
}

/**
 * @brief Query contiguous `ClockTicks` segments for an `AnalogTimeSeries` once per container
 *        through `ctx.property_cache` (cache-oblivious when null or unbound).
 */
[[nodiscard]] inline std::shared_ptr<std::vector<Neuralyzer::Time::ContiguousIndexSegment> const>
queryContiguousSegments(
        AnalogTimeSeries const & input,
        SegmentGapPolicy const & gap_policy,
        ComputeContext const & ctx) {
    return Neuralyzer::queryProperty<Neuralyzer::GapSegmentsTag>(
            ctx.property_cache,
            input,
            input.getTimeFrame().get(),
            gap_policy.toGapSpec());
}

/**
 * @brief Query contiguous `ClockTicks` segments for a `TensorData` once per container through
 *        `ctx.property_cache` (cache-oblivious when null or unbound).
 */
[[nodiscard]] inline std::shared_ptr<std::vector<Neuralyzer::Time::ContiguousIndexSegment> const>
queryContiguousSegments(
        TensorData const & input,
        SegmentGapPolicy const & gap_policy,
        ComputeContext const & ctx) {
    TimeFrame const * clock =
            (input.rowType() == RowType::TimeFrameIndex && input.rows().timeFrame())
                    ? input.rows().timeFrame().get()
                    : input.getTimeFrame().get();
    return Neuralyzer::queryProperty<Neuralyzer::GapSegmentsTag>(
            ctx.property_cache,
            input,
            clock,
            gap_policy.toGapSpec());
}

/**
 * @brief Execute a size-preserving chunk-local kernel across all contiguous `ClockTicks` segments
 *        of @p input, sharing `input.getTimeStorage()` in $O(1)$ without copying timestamps.
 *
 * Segments shorter than @p min_segment_length are filled with `NaN` or `0.0f` according to
 * `gap_policy.short_chunk_policy` (must not be `DropChunk`; use `executeSegmentedAnalog` when
 * chunks may be dropped). Viable segments invoke `kernel(seg, seg_out_span)` where `seg_out_span`
 * points directly into the output buffer at `[seg.begin_idx, seg.end_idx)` and returns `false`
 * only if cancelled.
 */
template<typename ChunkSpanKernelFn>
[[nodiscard]] std::shared_ptr<AnalogTimeSeries> executeSegmentedAnalogPreservingTimes(
        AnalogTimeSeries const & input,
        SegmentGapPolicy const & gap_policy,
        std::size_t min_segment_length,
        ComputeContext const & ctx,
        ChunkSpanKernelFn && kernel) {
    std::size_t const n = input.getNumSamples();
    if (n == 0U) {
        return nullptr;
    }
    assert(gap_policy.short_chunk_policy != ShortChunkPolicy::DropChunk);

    auto const & time_storage = input.getTimeStorage();
    if (!time_storage || time_storage->size() != n) {
        return nullptr;
    }

    auto const segments = queryContiguousSegments(input, gap_policy, ctx);
    if (!segments || segments->empty()) {
        return nullptr;
    }

    std::vector<float> out_values(n);
    float const short_fill =
            (gap_policy.short_chunk_policy == ShortChunkPolicy::FillZero)
                    ? 0.0f
                    : std::numeric_limits<float>::quiet_NaN();

    for (auto const & seg: *segments) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }
        if (seg.empty()) {
            continue;
        }

        std::span<float> const seg_out(out_values.data() + seg.begin_idx, seg.size());
        if (seg.size() < min_segment_length) {
            std::ranges::fill(seg_out, short_fill);
            continue;
        }

        if (!kernel(seg, seg_out)) {
            return nullptr;
        }
    }

    auto result = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(out_values))),
            time_storage);
    if (auto tf = input.getTimeFrame()) {
        result->setTimeFrame(std::move(tf));
    }
    return result;
}

/**
 * @brief Execute a chunk-local kernel across all contiguous `ClockTicks` segments of @p input.
 *
 * Segments shorter than @p min_segment_length are handled according to
 * `gap_policy.short_chunk_policy` (`DropChunk`, `FillNaN`, or `FillZero`). Viable segments invoke
 * `kernel(seg, out_values, out_times)`, which must append equal counts of values and timestamps
 * for `seg` and return `false` only if cancelled.
 *
 * @return Materialized `AnalogTimeSeries` preserving `input.getTimeFrame()`, or `nullptr` if
 *         cancelled or if all output samples were dropped.
 */
template<typename ChunkKernelFn>
[[nodiscard]] std::shared_ptr<AnalogTimeSeries> executeSegmentedAnalog(
        AnalogTimeSeries const & input,
        SegmentGapPolicy const & gap_policy,
        std::size_t min_segment_length,
        ComputeContext const & ctx,
        ChunkKernelFn && kernel) {
    std::size_t const n = input.getNumSamples();
    if (n == 0U) {
        return nullptr;
    }

    auto const & time_storage = input.getTimeStorage();
    if (!time_storage || time_storage->size() != n) {
        return nullptr;
    }

    auto const segments = queryContiguousSegments(input, gap_policy, ctx);
    if (!segments || segments->empty()) {
        return nullptr;
    }

    std::vector<float> out_values;
    std::vector<TimeFrameIndex> out_times;
    out_values.reserve(n);
    out_times.reserve(n);

    auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(time_storage.get());
    auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(time_storage.get());

    for (auto const & seg: *segments) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }
        if (seg.empty()) {
            continue;
        }

        if (seg.size() < min_segment_length) {
            if (gap_policy.short_chunk_policy == ShortChunkPolicy::DropChunk) {
                continue;
            }
            float const fill =
                    (gap_policy.short_chunk_policy == ShortChunkPolicy::FillNaN)
                            ? std::numeric_limits<float>::quiet_NaN()
                            : 0.0f;
            out_values.insert(out_values.end(), seg.size(), fill);
            if (dense != nullptr) {
                std::int64_t const start = dense->getStartIndex().getValue();
                for (std::size_t idx = seg.begin_idx; idx < seg.end_idx; ++idx) {
                    out_times.emplace_back(start + static_cast<std::int64_t>(idx));
                }
            } else if (sparse != nullptr) {
                auto const & indices = sparse->getTimeIndices();
                out_times.insert(
                        out_times.end(),
                        indices.begin() + static_cast<std::ptrdiff_t>(seg.begin_idx),
                        indices.begin() + static_cast<std::ptrdiff_t>(seg.end_idx));
            } else {
                for (std::size_t idx = seg.begin_idx; idx < seg.end_idx; ++idx) {
                    out_times.push_back(time_storage->getTimeFrameIndexAt(idx));
                }
            }
            continue;
        }

        if (!kernel(seg, out_values, out_times)) {
            return nullptr;
        }
    }

    if (out_values.empty()) {
        return nullptr;
    }

    auto result = std::make_shared<AnalogTimeSeries>(std::move(out_values), std::move(out_times));
    if (auto tf = input.getTimeFrame()) {
        result->setTimeFrame(std::move(tf));
    }
    return result;
}

}// namespace Neuralyzer::Transforms::V2::detail

#endif// NEURALYZER_V2_DETAIL_SEGMENTED_EXECUTION_HPP

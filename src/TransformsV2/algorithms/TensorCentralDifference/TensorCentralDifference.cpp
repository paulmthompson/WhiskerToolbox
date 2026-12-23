/**
 * @file TensorCentralDifference.cpp
 * @brief Implementation of gap-aware central-difference feature augmentation for TensorData
 */

#include "TensorCentralDifference.hpp"

#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/SegmentGapPolicy.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"

#include <armadillo>

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

[[nodiscard]] float boundaryFillValue(DeltaBoundaryPolicy policy) noexcept {
    switch (policy) {
        case DeltaBoundaryPolicy::NaN:
            return std::numeric_limits<float>::quiet_NaN();
        case DeltaBoundaryPolicy::Zero:
        case DeltaBoundaryPolicy::Clamp:
        case DeltaBoundaryPolicy::Drop:
        default:
            return 0.0f;
    }
}

[[nodiscard]] float safeInverseDelta(std::int64_t dt) noexcept {
    if (dt == 0) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    return static_cast<float>(1.0 / static_cast<double>(dt));
}

void computeSegmentInteriorConstScale(
        float const * src_col,
        float * dst_col,
        Neuralyzer::Time::ContiguousIndexSegment const & interior,
        float inv_dt) noexcept {
    for (std::size_t r = interior.begin_idx; r < interior.end_idx; ++r) {
        dst_col[r] = (src_col[r + 1U] - src_col[r - 1U]) * inv_dt;
    }
}

void computeSegmentInteriorVarScale(
        float const * src_col,
        float const * inv_dt_row,
        float * dst_col,
        Neuralyzer::Time::ContiguousIndexSegment const & interior) noexcept {
    for (std::size_t r = interior.begin_idx; r < interior.end_idx; ++r) {
        dst_col[r] = (src_col[r + 1U] - src_col[r - 1U]) * inv_dt_row[r];
    }
}

}// namespace

auto tensorCentralDifference(
        TensorData const & input,
        TensorCentralDifferenceParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<TensorData> {

    // --- Validation ---
    if (input.ndim() != 2) {
        ctx.logMessage("TensorCentralDifference: Input must be 2D, got " +
                       std::to_string(input.ndim()) + "D");
        return nullptr;
    }

    if (input.rowType() != RowType::TimeFrameIndex) {
        ctx.logMessage("TensorCentralDifference: Input must have TimeFrameIndex rows");
        return nullptr;
    }

    std::size_t const num_rows = input.numRows();
    std::size_t const num_cols = input.numColumns();

    if (num_rows == 0U) {
        ctx.logMessage("TensorCentralDifference: Input has no rows");
        return nullptr;
    }

    ctx.reportProgress(0);

    // --- Query contiguous ClockTicks segments once per container ---
    auto const segments = detail::queryContiguousSegments(input, params.gap_policy, ctx);
    if (!segments || segments->empty()) {
        return nullptr;
    }

    // --- Determine surviving interior ranges (Drop mode) ---
    std::vector<Neuralyzer::Time::ContiguousIndexSegment> kept_ranges;
    std::size_t out_rows = num_rows;
    if (params.boundary_policy == DeltaBoundaryPolicy::Drop) {
        kept_ranges.reserve(segments->size());
        out_rows = 0U;
        for (auto const & seg: *segments) {
            if (seg.size() < 3U) {
                continue;
            }
            kept_ranges.push_back(
                    Neuralyzer::Time::ContiguousIndexSegment{
                            .begin_idx = seg.begin_idx + 1U,
                            .end_idx = seg.end_idx - 1U});
            out_rows += (seg.size() - 2U);
        }
        if (out_rows == 0U) {
            ctx.logMessage("TensorCentralDifference: Drop policy eliminated all rows");
            return nullptr;
        }
    }

    if (ctx.shouldCancel()) {
        return nullptr;
    }
    ctx.reportProgress(10);

    // --- Build column names ---
    std::size_t const delta_col_offset = params.include_original ? num_cols : 0U;
    std::size_t const total_out_cols = delta_col_offset + num_cols;

    std::vector<std::string> out_col_names;
    out_col_names.reserve(total_out_cols);

    auto const & src_names = input.columnNames();
    if (params.include_original) {
        for (std::size_t c = 0U; c < num_cols; ++c) {
            out_col_names.push_back(
                    c < src_names.size() ? src_names[c] : ("col" + std::to_string(c)));
        }
    }
    for (std::size_t c = 0U; c < num_cols; ++c) {
        std::string const & base =
                c < src_names.size() ? src_names[c] : ("col" + std::to_string(c));
        out_col_names.push_back(base + "_delta");
    }

    // --- Zero-copy column-major Armadillo view (no row-major transpose) ---
    TensorData const arma_input = input.toArmadillo();
    arma::fmat const & src = arma_input.asArmadilloMatrix();
    arma::fmat out_mat(out_rows, total_out_cols);

    // --- Hoist time-delta precomputation ONCE across all columns ---
    auto const & row_desc = input.rows();
    auto const & orig_storage = row_desc.timeStorage();
    TimeFrame const * clock = input.getTimeFrame().get();
    if (clock == nullptr) {
        clock = row_desc.timeFrame().get();
    }

    std::optional<std::int64_t> const uniform_step =
            (params.scaling == DerivativeScaling::PerClockTick)
                    ? detail::uniformDenseClockStep(orig_storage, clock)
                    : std::nullopt;
    bool const use_const_scale =
            (params.scaling == DerivativeScaling::PerSample) || uniform_step.has_value();
    float const inv_dt_interior =
            (params.scaling == DerivativeScaling::PerSample)
                    ? 0.5f
                    : (uniform_step.has_value()
                               ? static_cast<float>(1.0 / (2.0 * static_cast<double>(*uniform_step)))
                               : 0.5f);
    float const inv_dt_clamp_edge =
            (params.scaling == DerivativeScaling::PerSample)
                    ? 0.5f
                    : (uniform_step.has_value()
                               ? static_cast<float>(1.0 / static_cast<double>(*uniform_step))
                               : 0.5f);

    std::vector<float> inv_dt_by_row;
    if (!use_const_scale) {
        auto const ticks = detail::materializeSampleClockTicks(orig_storage, clock);
        inv_dt_by_row.assign(num_rows, 0.0f);
        for (auto const & seg: *segments) {
            if (seg.size() >= 3U) {
                for (std::size_t r = seg.begin_idx + 1U; r + 1U < seg.end_idx; ++r) {
                    inv_dt_by_row[r] = safeInverseDelta(ticks[r + 1U] - ticks[r - 1U]);
                }
            }
            if (params.boundary_policy == DeltaBoundaryPolicy::Clamp && seg.size() >= 2U) {
                inv_dt_by_row[seg.begin_idx] =
                        safeInverseDelta(ticks[seg.begin_idx + 1U] - ticks[seg.begin_idx]);
                inv_dt_by_row[seg.end_idx - 1U] =
                        safeInverseDelta(ticks[seg.end_idx - 1U] - ticks[seg.end_idx - 2U]);
            }
        }
    }

    // --- Drop mode: contiguous per-segment column copies + branchless interior deltas ---
    if (params.boundary_policy == DeltaBoundaryPolicy::Drop) {
        if (params.include_original) {
            for (std::size_t c = 0U; c < num_cols; ++c) {
                float const * const s = src.colptr(c);
                float * const d = out_mat.colptr(c);
                std::size_t dst_cursor = 0U;
                for (auto const & range: kept_ranges) {
                    std::size_t const count = range.size();
                    std::memcpy(d + dst_cursor, s + range.begin_idx, count * sizeof(float));
                    dst_cursor += count;
                }
            }
        }

        for (std::size_t c = 0U; c < num_cols; ++c) {
            if (ctx.shouldCancel()) {
                return nullptr;
            }
            float const * const s = src.colptr(c);
            float * const d = out_mat.colptr(delta_col_offset + c);
            std::size_t dst_cursor = 0U;

            if (use_const_scale) {
                for (auto const & range: kept_ranges) {
                    std::size_t const count = range.size();
                    float const * const s_prev = s + range.begin_idx - 1U;
                    float const * const s_next = s + range.begin_idx + 1U;
                    float * const dst = d + dst_cursor;
                    for (std::size_t i = 0U; i < count; ++i) {
                        dst[i] = (s_next[i] - s_prev[i]) * inv_dt_interior;
                    }
                    dst_cursor += count;
                }
            } else {
                for (auto const & range: kept_ranges) {
                    std::size_t const count = range.size();
                    float const * const s_prev = s + range.begin_idx - 1U;
                    float const * const s_next = s + range.begin_idx + 1U;
                    float const * const inv_dt = inv_dt_by_row.data() + range.begin_idx;
                    float * const dst = d + dst_cursor;
                    for (std::size_t i = 0U; i < count; ++i) {
                        dst[i] = (s_next[i] - s_prev[i]) * inv_dt[i];
                    }
                    dst_cursor += count;
                }
            }
        }

        ctx.reportProgress(80);
        auto out_time_storage = detail::buildSubsetTimeStorage(orig_storage, kept_ranges);
        ctx.reportProgress(100);
        return std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(
                        std::move(out_mat),
                        std::move(out_time_storage),
                        row_desc.timeFrame(),
                        std::move(out_col_names)));
    }

    // --- Size-preserving policies (NaN, Zero, Clamp): 1 memcpy for originals + column deltas ---
    if (params.include_original) {
        std::memcpy(out_mat.memptr(), src.memptr(), num_rows * num_cols * sizeof(float));
    }

    float const fill = boundaryFillValue(params.boundary_policy);
    bool const is_clamp = (params.boundary_policy == DeltaBoundaryPolicy::Clamp);

    for (std::size_t c = 0U; c < num_cols; ++c) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }
        float const * const s = src.colptr(c);
        float * const d = out_mat.colptr(delta_col_offset + c);

        for (auto const & seg: *segments) {
            std::size_t const seg_len = seg.size();
            if (seg_len == 0U) {
                continue;
            }

            if (seg_len == 1U) {
                d[seg.begin_idx] = is_clamp ? 0.0f : fill;
                continue;
            }

            // Boundary rows (first and last row of segment)
            if (is_clamp) {
                float const left_inv =
                        use_const_scale ? inv_dt_clamp_edge : inv_dt_by_row[seg.begin_idx];
                float const right_inv =
                        use_const_scale ? inv_dt_clamp_edge : inv_dt_by_row[seg.end_idx - 1U];
                d[seg.begin_idx] = (s[seg.begin_idx + 1U] - s[seg.begin_idx]) * left_inv;
                d[seg.end_idx - 1U] =
                        (s[seg.end_idx - 1U] - s[seg.end_idx - 2U]) * right_inv;
            } else {
                d[seg.begin_idx] = fill;
                d[seg.end_idx - 1U] = fill;
            }

            // Branchless unit-stride interior rows
            if (seg_len >= 3U) {
                Neuralyzer::Time::ContiguousIndexSegment const interior{
                        .begin_idx = seg.begin_idx + 1U,
                        .end_idx = seg.end_idx - 1U};
                if (use_const_scale) {
                    computeSegmentInteriorConstScale(s, d, interior, inv_dt_interior);
                } else {
                    computeSegmentInteriorVarScale(s, inv_dt_by_row.data(), d, interior);
                }
            }
        }
    }

    ctx.reportProgress(100);
    return std::make_shared<TensorData>(
            TensorData::createTimeSeries2D(
                    std::move(out_mat),
                    row_desc.timeStoragePtr(),
                    row_desc.timeFrame(),
                    std::move(out_col_names)));
}

void annotateTensorCentralDifferenceSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "boundary_policy").tooltip =
            "How to handle segment/series boundary rows where t-1 or t+1 is missing";
    requireField(schema, "include_original").tooltip =
            "Include the original (unshifted) columns in the output";
    annotateDerivativeScalingSchema(schema, "scaling");
    annotateSegmentGapPolicySchema(schema, "gap_policy");
}

}// namespace Neuralyzer::Transforms::V2::Examples

/**
 * @file TensorTemporalNeighbors.cpp
 * @brief Implementation of gap-aware temporal neighbor feature augmentation for TensorData
 */

#include "TensorTemporalNeighbors.hpp"

#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/SegmentGapPolicy.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"

#include <armadillo>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

// ============================================================================
// buildOffsets
// ============================================================================

std::vector<int> TensorTemporalNeighborParams::buildOffsets() const {
    std::vector<int> result;

    // Lags (negative, descending magnitude -> ascending value: -range, ..., -step)
    if (lag_range > 0 && lag_step >= 1) {
        for (int v = lag_range; v >= lag_step; v -= lag_step) {
            result.push_back(-v);
        }
    }

    // Leads (positive, ascending)
    if (lead_range > 0 && lead_step >= 1) {
        for (int v = lead_step; v <= lead_range; v += lead_step) {
            result.push_back(v);
        }
    }

    return result;
}

namespace {

/// Build column names for one offset group (all columns)
std::vector<std::string> buildOffsetColumnNames(
        std::vector<std::string> const & src_names,
        std::size_t num_cols,
        int offset) {
    std::vector<std::string> names;
    names.reserve(num_cols);
    for (std::size_t ci = 0U; ci < num_cols; ++ci) {
        std::string const & base =
                ci < src_names.size() ? src_names[ci] : ("col" + std::to_string(ci));
        names.push_back(base + "_lag" + (offset >= 0 ? "+" : "") + std::to_string(offset));
    }
    return names;
}

/// Get fill value for a given boundary policy
[[nodiscard]] float fillValue(BoundaryPolicy policy) noexcept {
    switch (policy) {
        case BoundaryPolicy::NaN:
            return std::numeric_limits<float>::quiet_NaN();
        case BoundaryPolicy::Zero:
        case BoundaryPolicy::Clamp:
        case BoundaryPolicy::Drop:
        default:
            return 0.0f;
    }
}

}// namespace

auto tensorTemporalNeighbors(
        TensorData const & input,
        TensorTemporalNeighborParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<TensorData> {

    // --- Validation ---
    if (input.ndim() != 2) {
        ctx.logMessage("TensorTemporalNeighbors: Input must be 2D, got " +
                       std::to_string(input.ndim()) + "D");
        return nullptr;
    }

    if (input.rowType() != RowType::TimeFrameIndex) {
        ctx.logMessage("TensorTemporalNeighbors: Input must have TimeFrameIndex rows");
        return nullptr;
    }

    std::size_t const num_rows = input.numRows();
    std::size_t const num_cols = input.numColumns();

    if (num_rows == 0U) {
        ctx.logMessage("TensorTemporalNeighbors: Input has no rows");
        return nullptr;
    }

    // Build sorted offsets from lag/lead range parameters
    auto const offsets = params.buildOffsets();

    // If no offsets, return a materialized copy of the input (identity transform)
    if (offsets.empty()) {
        auto const & row_desc = input.rows();
        TensorData const arma_input = input.toArmadillo();
        arma::fmat copy_mat = arma_input.asArmadilloMatrix();
        return std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(
                        std::move(copy_mat),
                        row_desc.timeStoragePtr(),
                        row_desc.timeFrame(),
                        input.columnNames()));
    }

    ctx.reportProgress(0);

    // --- Query contiguous ClockTicks segments once per container ---
    auto const segments = detail::queryContiguousSegments(input, params.gap_policy, ctx);
    if (!segments || segments->empty()) {
        return nullptr;
    }

    // --- Determine surviving contiguous ranges (Drop mode) ---
    std::size_t const max_lag =
            (offsets.front() < 0) ? static_cast<std::size_t>(-offsets.front()) : 0U;
    std::size_t const max_lead =
            (offsets.back() > 0) ? static_cast<std::size_t>(offsets.back()) : 0U;
    std::size_t const min_surviving_seg_len = max_lag + max_lead + 1U;

    std::vector<Neuralyzer::Time::ContiguousIndexSegment> kept_ranges;
    std::size_t out_rows = num_rows;
    if (params.boundary_policy == BoundaryPolicy::Drop) {
        kept_ranges.reserve(segments->size());
        out_rows = 0U;
        for (auto const & seg: *segments) {
            if (seg.size() < min_surviving_seg_len) {
                continue;
            }
            std::size_t const r_begin = seg.begin_idx + max_lag;
            std::size_t const r_end = seg.end_idx - max_lead;
            kept_ranges.push_back(
                    Neuralyzer::Time::ContiguousIndexSegment{
                            .begin_idx = r_begin,
                            .end_idx = r_end});
            out_rows += (r_end - r_begin);
        }
        if (out_rows == 0U) {
            ctx.logMessage("TensorTemporalNeighbors: Drop policy eliminated all rows");
            return nullptr;
        }
    }

    if (ctx.shouldCancel()) {
        return nullptr;
    }
    ctx.reportProgress(10);

    // --- Compute output dimensions and column names ---
    constexpr std::size_t kMaxOutputColumns = 16'384U;
    constexpr std::size_t kMaxOutputElements = 67'108'864U;// 64M float elements (~256 MB)

    std::size_t const num_offsets = offsets.size();
    std::size_t const offset_col_start = params.include_original ? num_cols : 0U;
    if (offset_col_start > kMaxOutputColumns ||
        (num_cols > 0U && num_offsets > (kMaxOutputColumns - offset_col_start) / num_cols)) {
        ctx.logMessage("TensorTemporalNeighbors: Requested neighbor expansion exceeds maximum output column limit");
        return nullptr;
    }
    std::size_t const total_out_cols = offset_col_start + num_cols * num_offsets;
    if (total_out_cols > 0U && out_rows > kMaxOutputElements / total_out_cols) {
        ctx.logMessage("TensorTemporalNeighbors: Requested neighbor expansion exceeds maximum output tensor element limit");
        return nullptr;
    }

    std::vector<std::string> out_col_names;
    out_col_names.reserve(total_out_cols);

    if (params.include_original) {
        auto const & src_names = input.columnNames();
        for (std::size_t c = 0U; c < num_cols; ++c) {
            out_col_names.push_back(
                    c < src_names.size() ? src_names[c] : ("col" + std::to_string(c)));
        }
    }
    for (int const offset: offsets) {
        auto names = buildOffsetColumnNames(input.columnNames(), num_cols, offset);
        out_col_names.insert(out_col_names.end(), names.begin(), names.end());
    }

    // --- Zero-copy column-major Armadillo view (pure memcpy + fill_n per segment) ---
    TensorData const arma_input = input.toArmadillo();
    arma::fmat const & src = arma_input.asArmadilloMatrix();
    arma::fmat out_mat(out_rows, total_out_cols);

    auto const & row_desc = input.rows();

    // --- Drop mode: contiguous memcpy per surviving segment range ---
    if (params.boundary_policy == BoundaryPolicy::Drop) {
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

        for (std::size_t oi = 0U; oi < num_offsets; ++oi) {
            if (ctx.shouldCancel()) {
                return nullptr;
            }
            std::ptrdiff_t const offset = offsets[oi];
            std::size_t const group_base = offset_col_start + oi * num_cols;
            for (std::size_t c = 0U; c < num_cols; ++c) {
                float const * const s = src.colptr(c);
                float * const d = out_mat.colptr(group_base + c);
                std::size_t dst_cursor = 0U;
                for (auto const & range: kept_ranges) {
                    std::size_t const count = range.size();
                    auto const src_start = static_cast<std::size_t>(
                            static_cast<std::ptrdiff_t>(range.begin_idx) + offset);
                    std::memcpy(d + dst_cursor, s + src_start, count * sizeof(float));
                    dst_cursor += count;
                }
            }
        }

        ctx.reportProgress(80);
        auto out_time_storage = detail::buildSubsetTimeStorage(row_desc.timeStorage(), kept_ranges);
        ctx.reportProgress(100);
        return std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(
                        std::move(out_mat),
                        std::move(out_time_storage),
                        row_desc.timeFrame(),
                        std::move(out_col_names)));
    }

    // --- Size-preserving policies (NaN, Zero, Clamp): 1 memcpy for originals + shift memcpys ---
    if (params.include_original) {
        std::memcpy(out_mat.memptr(), src.memptr(), num_rows * num_cols * sizeof(float));
    }

    float const fill = fillValue(params.boundary_policy);
    bool const is_clamp = (params.boundary_policy == BoundaryPolicy::Clamp);

    for (std::size_t oi = 0U; oi < num_offsets; ++oi) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }
        int const offset = offsets[oi];
        std::size_t const group_base = offset_col_start + oi * num_cols;

        if (offset < 0) {
            auto const lag = static_cast<std::size_t>(-offset);
            for (std::size_t c = 0U; c < num_cols; ++c) {
                float const * const s = src.colptr(c);
                float * const d = out_mat.colptr(group_base + c);
                for (auto const & seg: *segments) {
                    std::size_t const seg_len = seg.size();
                    if (seg_len == 0U) {
                        continue;
                    }
                    std::size_t const edge_count = std::min(lag, seg_len);
                    float const edge_val = is_clamp ? s[seg.begin_idx] : fill;
                    std::fill_n(d + seg.begin_idx, edge_count, edge_val);
                    if (seg_len > lag) {
                        std::memcpy(
                                d + seg.begin_idx + lag,
                                s + seg.begin_idx,
                                (seg_len - lag) * sizeof(float));
                    }
                }
            }
        } else {
            auto const lead = static_cast<std::size_t>(offset);
            for (std::size_t c = 0U; c < num_cols; ++c) {
                float const * const s = src.colptr(c);
                float * const d = out_mat.colptr(group_base + c);
                for (auto const & seg: *segments) {
                    std::size_t const seg_len = seg.size();
                    if (seg_len == 0U) {
                        continue;
                    }
                    if (seg_len > lead) {
                        std::size_t const copy_count = seg_len - lead;
                        std::memcpy(
                                d + seg.begin_idx,
                                s + seg.begin_idx + lead,
                                copy_count * sizeof(float));
                        float const edge_val = is_clamp ? s[seg.end_idx - 1U] : fill;
                        std::fill_n(d + seg.begin_idx + copy_count, lead, edge_val);
                    } else {
                        float const edge_val = is_clamp ? s[seg.end_idx - 1U] : fill;
                        std::fill_n(d + seg.begin_idx, seg_len, edge_val);
                    }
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

void annotateTensorTemporalNeighborsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & lag_range = requireField(schema, "lag_range");
    lag_range.tooltip = "Maximum lag offset magnitude (past). 0 disables lags.";
    lag_range.min_value = 0.0;

    auto & lag_step = requireField(schema, "lag_step");
    lag_step.tooltip = "Step size between lag offsets";
    lag_step.min_value = 1.0;

    auto & lead_range = requireField(schema, "lead_range");
    lead_range.tooltip = "Maximum lead offset magnitude (future). 0 disables leads.";
    lead_range.min_value = 0.0;

    auto & lead_step = requireField(schema, "lead_step");
    lead_step.tooltip = "Step size between lead offsets";
    lead_step.min_value = 1.0;

    requireField(schema, "boundary_policy").tooltip =
            "How to handle rows where an offset falls outside the segment or tensor";
    requireField(schema, "include_original").tooltip =
            "Include the original (unshifted) columns in the output";
    annotateSegmentGapPolicySchema(schema, "gap_policy");
}

}// namespace Neuralyzer::Transforms::V2::Examples

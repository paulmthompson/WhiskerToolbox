/**
 * @file ImputeShortGaps.cpp
 * @brief Physical `ClockTicks` temporal imputation with exact `PiecewiseRunMap` provenance.
 */
#include "ImputeShortGaps.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/ArmadilloTensorStorage.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"

#include <armadillo>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

using Neuralyzer::Entity::Lineage::ContiguousIndexRun;
using Neuralyzer::Entity::Lineage::PiecewiseRunMap;
using Neuralyzer::Entity::Lineage::SparseIndexOutlier;

constexpr std::int64_t kMaxInsertedFramesPerGap = 100000;

struct BridgeLimits {
    std::int64_t max_ticks = 2;
    bool auto_frame_capped = true;
    std::int64_t max_frame_span = 2;
};

[[nodiscard]] BridgeLimits resolveBridgeLimits(
        ImputeShortGapsParams const & params,
        TimeFrame const * clock) noexcept {
    std::int64_t const requested = params.max_bridge_ticks.value();
    if (requested > 0) {
        return BridgeLimits{
                .max_ticks = requested,
                .auto_frame_capped = false,
                .max_frame_span = kMaxInsertedFramesPerGap};
    }

    std::int64_t nominal = 1;
    if (clock != nullptr && clock->getTotalFrameCount() >= 2) {
        std::int64_t const clock_nom = clock->stepSummary().nominal_step_ticks.getValue();
        if (clock_nom > 0) {
            nominal = clock_nom;
        }
    }
    constexpr std::int64_t kHalfMax = std::numeric_limits<std::int64_t>::max() / 2;
    std::int64_t const doubled = (nominal > kHalfMax) ? std::numeric_limits<std::int64_t>::max() : (nominal * 2);
    return BridgeLimits{
            .max_ticks = doubled,
            .auto_frame_capped = true,
            .max_frame_span = 2};
}

[[nodiscard]] inline bool isSpanBridgeable(
        std::int64_t t_left,
        std::int64_t t_right,
        std::int64_t idx_left,
        std::int64_t idx_right,
        BridgeLimits const & limits) noexcept {
    if (t_right <= t_left || idx_right <= idx_left) {
        return false;
    }
    std::int64_t const dt = t_right - t_left;
    std::int64_t const d_idx = idx_right - idx_left;
    if (dt > limits.max_ticks) {
        return false;
    }
    if (d_idx > kMaxInsertedFramesPerGap) {
        return false;
    }
    if (limits.auto_frame_capped && d_idx > limits.max_frame_span) {
        return false;
    }
    return true;
}

[[nodiscard]] inline std::int64_t resolveFrameTick(
        std::int64_t frame_val,
        TimeFrame const * clock,
        std::int64_t total_frames) noexcept {
    if (clock != nullptr && frame_val >= 0 && frame_val < total_frames) {
        return clock->getTimeAtIndex(TimeFrameIndex{frame_val}).getValue();
    }
    return frame_val;
}

struct BracketObservation {
    std::size_t src_idx = 0U;
    std::int64_t frame_idx = 0;
    std::int64_t tick = 0;
    double value = 0.0;
};

struct LocalCubicContext {
    BracketObservation left;
    BracketObservation right;
    std::optional<BracketObservation> left_prev;
    std::optional<BracketObservation> right_next;
};

struct EvaluatedImputation {
    float value = 0.0f;
    std::array<std::size_t, 4> ancestors{};
    std::size_t ancestor_count = 0U;
};

struct PchipSlopeInput {
    double h_left = 1.0;
    double d_left = 0.0;
    double h_right = 1.0;
    double d_right = 0.0;
};

[[nodiscard]] double computePchipSlope(PchipSlopeInput const & in) noexcept {
    if (in.d_left * in.d_right <= 0.0) {
        return 0.0;
    }
    double const w1 = 2.0 * in.h_right + in.h_left;
    double const w2 = in.h_right + 2.0 * in.h_left;
    return (w1 + w2) / (w1 / in.d_left + w2 / in.d_right);
}

[[nodiscard]] EvaluatedImputation evaluateImputationAt(
        TemporalImputationMethod method,
        LocalCubicContext const & ctx,
        std::int64_t target_tick) noexcept {
    EvaluatedImputation res;
    double const t_l = static_cast<double>(ctx.left.tick);
    double const t_r = static_cast<double>(ctx.right.tick);
    double const t = static_cast<double>(target_tick);
    double const h = t_r - t_l;

    switch (method) {
        case TemporalImputationMethod::ZeroOrderHold: {
            res.value = static_cast<float>(ctx.left.value);
            res.ancestors[0] = ctx.left.src_idx;
            res.ancestor_count = 1U;
            return res;
        }
        case TemporalImputationMethod::Nearest: {
            std::int64_t const dist_l = target_tick - ctx.left.tick;
            std::int64_t const dist_r = ctx.right.tick - target_tick;
            if (dist_l <= dist_r) {
                res.value = static_cast<float>(ctx.left.value);
                res.ancestors[0] = ctx.left.src_idx;
            } else {
                res.value = static_cast<float>(ctx.right.value);
                res.ancestors[0] = ctx.right.src_idx;
            }
            res.ancestor_count = 1U;
            return res;
        }
        case TemporalImputationMethod::Linear: {
            double const s = (h > 0.0) ? ((t - t_l) / h) : 0.0;
            res.value = static_cast<float>(ctx.left.value + s * (ctx.right.value - ctx.left.value));
            res.ancestors[0] = ctx.left.src_idx;
            res.ancestors[1] = ctx.right.src_idx;
            res.ancestor_count = 2U;
            return res;
        }
        case TemporalImputationMethod::CubicSpline: {
            double const delta = (h > 0.0) ? ((ctx.right.value - ctx.left.value) / h) : 0.0;
            double m_l = delta;
            double m_r = delta;

            if (ctx.left_prev.has_value()) {
                double const h_prev = t_l - static_cast<double>(ctx.left_prev->tick);
                if (h_prev > 0.0) {
                    double const d_prev = (ctx.left.value - ctx.left_prev->value) / h_prev;
                    m_l = computePchipSlope(PchipSlopeInput{
                            .h_left = h_prev,
                            .d_left = d_prev,
                            .h_right = h,
                            .d_right = delta});
                    res.ancestors[res.ancestor_count++] = ctx.left_prev->src_idx;
                }
            }
            res.ancestors[res.ancestor_count++] = ctx.left.src_idx;
            res.ancestors[res.ancestor_count++] = ctx.right.src_idx;
            if (ctx.right_next.has_value()) {
                double const h_next = static_cast<double>(ctx.right_next->tick) - t_r;
                if (h_next > 0.0) {
                    double const d_next = (ctx.right_next->value - ctx.right.value) / h_next;
                    m_r = computePchipSlope(PchipSlopeInput{
                            .h_left = h,
                            .d_left = delta,
                            .h_right = h_next,
                            .d_right = d_next});
                    res.ancestors[res.ancestor_count++] = ctx.right_next->src_idx;
                }
            }

            double const s = (h > 0.0) ? ((t - t_l) / h) : 0.0;
            double const s2 = s * s;
            double const s3 = s2 * s;
            double const h00 = 2.0 * s3 - 3.0 * s2 + 1.0;
            double const h10 = s3 - 2.0 * s2 + s;
            double const h01 = -2.0 * s3 + 3.0 * s2;
            double const h11 = s3 - s2;
            res.value = static_cast<float>(
                    h00 * ctx.left.value +
                    h10 * h * m_l +
                    h01 * ctx.right.value +
                    h11 * h * m_r);
            return res;
        }
    }
    return res;
}

inline void appendObservedRun(
        std::vector<ContiguousIndexRun> & runs,
        std::size_t dst_idx,
        std::size_t src_idx) {
    if (!runs.empty() &&
        runs.back().dst_start + runs.back().count == dst_idx &&
        runs.back().src_start + runs.back().count == src_idx) {
        ++runs.back().count;
    } else {
        runs.push_back(ContiguousIndexRun{
                .dst_start = dst_idx,
                .src_start = src_idx,
                .count = 1U});
    }
}

inline void appendUniqueOutliers(
        std::vector<SparseIndexOutlier> & outliers,
        std::size_t dst_idx,
        std::span<std::size_t const> ancestors) {
    for (std::size_t const src_idx: ancestors) {
        outliers.push_back(SparseIndexOutlier{.dst_idx = dst_idx, .src_idx = src_idx});
    }
}

[[nodiscard]] std::vector<std::int64_t> materializeFrameIndices(
        TimeIndexStorage const & storage) {
    std::size_t const n = storage.size();
    std::vector<std::int64_t> frames(n);
    if (auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(&storage)) {
        std::int64_t const start = dense->getStartIndex().getValue();
        for (std::size_t i = 0U; i < n; ++i) {
            frames[i] = start + static_cast<std::int64_t>(i);
        }
    } else if (auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(&storage)) {
        auto const & indices = sparse->getTimeIndices();
        for (std::size_t i = 0U; i < n; ++i) {
            frames[i] = indices[i].getValue();
        }
    } else {
        for (std::size_t i = 0U; i < n; ++i) {
            frames[i] = storage.getTimeFrameIndexAt(i).getValue();
        }
    }
    return frames;
}

[[nodiscard]] std::shared_ptr<TimeIndexStorage> buildOutputTimeStorage(
        std::vector<TimeFrameIndex> out_times) {
    std::size_t const m = out_times.size();
    if (m == 0U) {
        return TimeIndexStorageFactory::createDenseFromZero(0U);
    }
    bool dense = true;
    std::int64_t const start = out_times[0].getValue();
    for (std::size_t i = 1U; i < m; ++i) {
        if (out_times[i].getValue() != start + static_cast<std::int64_t>(i)) {
            dense = false;
            break;
        }
    }
    if (dense) {
        return TimeIndexStorageFactory::createDense(out_times[0], m);
    }
    return std::make_shared<SparseTimeIndexStorage>(std::move(out_times));
}

}// namespace

void annotateImputeShortGapsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & method = requireField(schema, "method");
    method.display_name = "Imputation Method";
    method.tooltip =
            "Interpolation kernel applied across eligible short gaps (Linear, ZeroOrderHold, Nearest, CubicSpline)";

    auto & max_bridge = requireField(schema, "max_bridge_ticks");
    max_bridge.display_name = "Max Bridge (ClockTicks)";
    max_bridge.tooltip =
            "Maximum physical ClockTicks gap to bridge (0 = automatic up to 2x clock nominal step)";
    max_bridge.min_value = 0.0;

    auto & nan_flag = requireField(schema, "impute_nan_values");
    nan_flag.display_name = "Impute NaN Runs";
    nan_flag.tooltip =
            "Also reconstruct interior non-finite/NaN runs whose physical span is within Max Bridge";
}

ImputationExecutionResult imputeShortGapsWithProvenance(
        AnalogTimeSeries const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx) {
    if (ctx.shouldCancel()) {
        return {.series = nullptr, .provenance_map = {}};
    }

    auto const data = input.getAnalogTimeSeries();
    std::size_t const n = data.size();
    if (n == 0U) {
        return {.series = nullptr, .provenance_map = {}};
    }

    auto const & time_storage = input.getTimeStorage();
    if (!time_storage || time_storage->size() != n) {
        return {.series = nullptr, .provenance_map = {}};
    }

    TimeFrame const * clock = input.getTimeFrame().get();
    auto const total_frames =
            (clock != nullptr) ? static_cast<std::int64_t>(clock->getTotalFrameCount()) : 0;
    BridgeLimits const limits = resolveBridgeLimits(params, clock);

    bool const is_dense_storage = time_storage->isDense();
    bool has_any_non_finite = false;
    if (params.impute_nan_values) {
        has_any_non_finite = std::ranges::any_of(
                data, [](float const v) noexcept { return !std::isfinite(v); });
    }

    // O(N) fast path: dense storage with no NaN runs to impute -> exact 1:1 copy sharing TimeIndexStorage
    if (is_dense_storage && !has_any_non_finite) {
        std::vector<float> copied(data.begin(), data.end());
        auto result = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(copied))),
                time_storage);
        if (auto tf = input.getTimeFrame()) {
            result->setTimeFrame(std::move(tf));
        }
        PiecewiseRunMap prov({ContiguousIndexRun{.dst_start = 0U, .src_start = 0U, .count = n}}, {});
        ctx.reportProgress(100);
        return {.series = std::move(result), .provenance_map = std::move(prov)};
    }

    std::vector<std::int64_t> const frames = materializeFrameIndices(*time_storage);
    std::vector<std::int64_t> const ticks = detail::materializeSampleClockTicks(*time_storage, clock);

    // Collect indices of all finite observations in order
    std::vector<std::size_t> finite_pos;
    finite_pos.reserve(n);
    for (std::size_t i = 0U; i < n; ++i) {
        if (std::isfinite(data[i])) {
            finite_pos.push_back(i);
        }
    }

    // If fewer than 2 finite observations exist, no interior gap can be bracketed
    if (finite_pos.size() < 2U) {
        std::vector<float> copied(data.begin(), data.end());
        auto result = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(copied))),
                time_storage);
        if (auto tf = input.getTimeFrame()) {
            result->setTimeFrame(std::move(tf));
        }
        PiecewiseRunMap prov({ContiguousIndexRun{.dst_start = 0U, .src_start = 0U, .count = n}}, {});
        ctx.reportProgress(100);
        return {.series = std::move(result), .provenance_map = std::move(prov)};
    }

    std::vector<float> out_values;
    std::vector<TimeFrameIndex> out_times;
    out_values.reserve(n);
    out_times.reserve(n);

    std::vector<ContiguousIndexRun> runs;
    std::vector<SparseIndexOutlier> outliers;

    auto emit_observed = [&](std::size_t const src_idx) {
        std::size_t const dst_idx = out_values.size();
        out_values.push_back(data[src_idx]);
        out_times.emplace_back(frames[src_idx]);
        appendObservedRun(runs, dst_idx, src_idx);
    };

    // Leading non-finite samples before the first finite observation remain untouched
    for (std::size_t i = 0U; i < finite_pos.front(); ++i) {
        emit_observed(i);
    }

    bool const use_cubic = (params.method == TemporalImputationMethod::CubicSpline);
    std::size_t const num_finite = finite_pos.size();

    for (std::size_t k = 0U; k + 1U < num_finite; ++k) {
        if ((k & 4095U) == 0U && ctx.shouldCancel()) {
            return {.series = nullptr, .provenance_map = {}};
        }

        std::size_t const src_l = finite_pos[k];
        std::size_t const src_r = finite_pos[k + 1U];
        emit_observed(src_l);

        bool const has_intermediate_nan = (src_r > src_l + 1U);
        bool const has_missing_frames = (frames[src_r] > frames[src_l] + 1);

        if (!has_intermediate_nan && !has_missing_frames) {
            continue;
        }

        bool const eligible_for_kind = params.impute_nan_values || !has_intermediate_nan;
        bool const bridgeable =
                eligible_for_kind &&
                isSpanBridgeable(ticks[src_l], ticks[src_r], frames[src_l], frames[src_r], limits);

        if (!bridgeable) {
            for (std::size_t i = src_l + 1U; i < src_r; ++i) {
                emit_observed(i);
            }
            continue;
        }

        LocalCubicContext cubic_ctx{
                .left = BracketObservation{
                        .src_idx = src_l,
                        .frame_idx = frames[src_l],
                        .tick = ticks[src_l],
                        .value = static_cast<double>(data[src_l])},
                .right = BracketObservation{.src_idx = src_r, .frame_idx = frames[src_r], .tick = ticks[src_r], .value = static_cast<double>(data[src_r])},
                .left_prev = std::nullopt,
                .right_next = std::nullopt};

        if (use_cubic) {
            if (k > 0U) {
                std::size_t const src_lp = finite_pos[k - 1U];
                if (isSpanBridgeable(
                            ticks[src_lp], ticks[src_l], frames[src_lp], frames[src_l], limits)) {
                    cubic_ctx.left_prev = BracketObservation{
                            .src_idx = src_lp,
                            .frame_idx = frames[src_lp],
                            .tick = ticks[src_lp],
                            .value = static_cast<double>(data[src_lp])};
                }
            }
            if (k + 2U < num_finite) {
                std::size_t const src_rn = finite_pos[k + 2U];
                if (isSpanBridgeable(
                            ticks[src_r], ticks[src_rn], frames[src_r], frames[src_rn], limits)) {
                    cubic_ctx.right_next = BracketObservation{
                            .src_idx = src_rn,
                            .frame_idx = frames[src_rn],
                            .tick = ticks[src_rn],
                            .value = static_cast<double>(data[src_rn])};
                }
            }
        }

        for (std::int64_t f = frames[src_l] + 1; f < frames[src_r]; ++f) {
            std::int64_t const target_tick = resolveFrameTick(f, clock, total_frames);
            EvaluatedImputation const eval = evaluateImputationAt(params.method, cubic_ctx, target_tick);
            std::size_t const dst_idx = out_values.size();
            out_values.push_back(eval.value);
            out_times.emplace_back(f);
            appendUniqueOutliers(
                    outliers,
                    dst_idx,
                    std::span<std::size_t const>(eval.ancestors.data(), eval.ancestor_count));
        }
    }

    // Final finite observation and any trailing non-finite samples
    for (std::size_t i = finite_pos.back(); i < n; ++i) {
        emit_observed(i);
    }

    auto out_storage = buildOutputTimeStorage(std::move(out_times));
    auto result = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(out_values))),
            std::move(out_storage));
    if (auto tf = input.getTimeFrame()) {
        result->setTimeFrame(std::move(tf));
    }

    ctx.reportProgress(100);
    return {
            .series = std::move(result),
            .provenance_map = PiecewiseRunMap(std::move(runs), std::move(outliers))};
}

std::shared_ptr<AnalogTimeSeries> imputeShortGaps(
        AnalogTimeSeries const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx) {
    auto res = imputeShortGapsWithProvenance(input, params, ctx);
    if (res.series && ctx.output_mapping != nullptr) {
        *ctx.output_mapping = std::move(res.provenance_map);
    }
    return std::move(res.series);
}

TensorImputationExecutionResult tensorImputeShortGapsWithProvenance(
        TensorData const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx) {
    if (ctx.shouldCancel() || input.isEmpty() || input.ndim() != 2U) {
        return {.tensor = nullptr, .provenance_map = {}};
    }

    std::size_t const n_rows = input.numRows();
    std::size_t const n_cols = input.numColumns();
    if (n_rows == 0U || n_cols == 0U) {
        return {.tensor = nullptr, .provenance_map = {}};
    }

    auto const & row_desc = input.rows();
    bool const is_time_rows = (row_desc.type() == RowType::TimeFrameIndex);
    bool const is_ordinal_rows = (row_desc.type() == RowType::Ordinal);

    // Non-temporal row axes (Interval, EntityId) have no continuous time gap axis: pass through 1:1.
    if (!is_time_rows && !is_ordinal_rows) {
        TensorData const arma_view = input.toArmadillo();
        arma::fmat copy_mat = arma_view.asArmadilloMatrix();
        auto const & col_names = input.columnNames();
        std::shared_ptr<TensorData> out_tensor;
        if (row_desc.type() == RowType::Interval) {
            auto ivs = row_desc.intervals();
            std::vector<TimeFrameInterval> iv_vec(ivs.begin(), ivs.end());
            auto tf_sp = input.getTimeFrame();
            if (!tf_sp) {
                tf_sp = row_desc.timeFrame();
            }
            out_tensor = std::make_shared<TensorData>(
                    TensorData::createFromIntervals(
                            std::move(copy_mat), std::move(iv_vec), tf_sp, col_names));
            if (tf_sp) {
                out_tensor->setTimeFrame(tf_sp);
            }
        } else {
            auto eids = row_desc.entityIds();
            std::vector<EntityId> eid_vec(eids.begin(), eids.end());
            out_tensor = std::make_shared<TensorData>(
                    TensorData::createFromEntityIds(
                            std::move(copy_mat), std::move(eid_vec), input.getTimeFrame(), col_names));
        }
        ctx.reportProgress(100);
        return {
                .tensor = std::move(out_tensor),
                .provenance_map = PiecewiseRunMap(
                        {ContiguousIndexRun{.dst_start = 0U, .src_start = 0U, .count = n_rows}}, {})};
    }

    TimeFrame const * clock = nullptr;
    if (is_time_rows) {
        clock = input.getTimeFrame().get();
        if (clock == nullptr) {
            clock = row_desc.timeFrame().get();
        }
    }
    auto const total_frames =
            (clock != nullptr) ? static_cast<std::int64_t>(clock->getTotalFrameCount()) : 0;
    BridgeLimits const limits = resolveBridgeLimits(params, clock);

    std::vector<std::int64_t> src_frames(n_rows);
    std::vector<std::int64_t> src_ticks(n_rows);
    if (is_time_rows) {
        auto const & ts = row_desc.timeStorage();
        src_frames = materializeFrameIndices(ts);
        src_ticks = detail::materializeSampleClockTicks(ts, clock);
    } else {
        for (std::size_t r = 0U; r < n_rows; ++r) {
            src_frames[r] = static_cast<std::int64_t>(r);
            src_ticks[r] = static_cast<std::int64_t>(r);
        }
    }

    // Build output row skeleton: original rows plus any inserted missing TimeFrameIndex rows
    struct OutputRowSlot {
        std::int64_t frame = 0;
        std::int64_t tick = 0;
        std::optional<std::size_t> src_row;
    };

    std::vector<OutputRowSlot> out_slots;
    out_slots.reserve(n_rows);
    std::vector<std::size_t> src_to_dst_row(n_rows, 0U);
    bool inserted_any_row = false;

    for (std::size_t r = 0U; r < n_rows; ++r) {
        src_to_dst_row[r] = out_slots.size();
        out_slots.push_back(OutputRowSlot{
                .frame = src_frames[r],
                .tick = src_ticks[r],
                .src_row = r});

        if (is_time_rows && r + 1U < n_rows && src_frames[r + 1U] > src_frames[r] + 1) {
            if (isSpanBridgeable(
                        src_ticks[r], src_ticks[r + 1U], src_frames[r], src_frames[r + 1U], limits)) {
                inserted_any_row = true;
                for (std::int64_t f = src_frames[r] + 1; f < src_frames[r + 1U]; ++f) {
                    out_slots.push_back(OutputRowSlot{
                            .frame = f,
                            .tick = resolveFrameTick(f, clock, total_frames),
                            .src_row = std::nullopt});
                }
            }
        }
    }

    std::size_t const out_rows = out_slots.size();
    TensorData const arma_view = input.toArmadillo();
    arma::fmat const & src_mat = arma_view.asArmadilloMatrix();

    arma::fmat out_mat(static_cast<arma::uword>(out_rows), static_cast<arma::uword>(n_cols));
    out_mat.fill(std::numeric_limits<float>::quiet_NaN());

    // Track per-output-row imputation status and accumulated source row ancestors
    std::vector<std::uint8_t> row_has_imputed(out_rows, 0U);
    std::vector<std::vector<std::size_t>> row_ancestors(out_rows);
    for (std::size_t dr = 0U; dr < out_rows; ++dr) {
        if (!out_slots[dr].src_row.has_value()) {
            row_has_imputed[dr] = 1U;
        }
    }

    bool const use_cubic = (params.method == TemporalImputationMethod::CubicSpline);
    std::vector<std::size_t> col_finite;
    col_finite.reserve(n_rows);

    for (std::size_t c = 0U; c < n_cols; ++c) {
        if (ctx.shouldCancel()) {
            return {.tensor = nullptr, .provenance_map = {}};
        }

        float const * const src_col = src_mat.colptr(static_cast<arma::uword>(c));
        float * const dst_col = out_mat.colptr(static_cast<arma::uword>(c));

        col_finite.clear();
        for (std::size_t r = 0U; r < n_rows; ++r) {
            float const v = src_col[r];
            dst_col[src_to_dst_row[r]] = v;
            if (std::isfinite(v)) {
                col_finite.push_back(r);
            }
        }

        std::size_t const num_finite = col_finite.size();
        for (std::size_t k = 0U; k + 1U < num_finite; ++k) {
            std::size_t const src_l = col_finite[k];
            std::size_t const src_r = col_finite[k + 1U];
            std::size_t const dst_l = src_to_dst_row[src_l];
            std::size_t const dst_r = src_to_dst_row[src_r];

            if (dst_r <= dst_l + 1U) {
                continue;
            }

            bool const has_intermediate_nan = (src_r > src_l + 1U);
            bool const eligible_for_kind = params.impute_nan_values || !has_intermediate_nan;
            if (!eligible_for_kind ||
                !isSpanBridgeable(
                        src_ticks[src_l], src_ticks[src_r], src_frames[src_l], src_frames[src_r], limits)) {
                continue;
            }

            LocalCubicContext cubic_ctx{
                    .left = BracketObservation{
                            .src_idx = src_l,
                            .frame_idx = src_frames[src_l],
                            .tick = src_ticks[src_l],
                            .value = static_cast<double>(src_col[src_l])},
                    .right = BracketObservation{.src_idx = src_r, .frame_idx = src_frames[src_r], .tick = src_ticks[src_r], .value = static_cast<double>(src_col[src_r])},
                    .left_prev = std::nullopt,
                    .right_next = std::nullopt};

            if (use_cubic) {
                if (k > 0U) {
                    std::size_t const src_lp = col_finite[k - 1U];
                    if (isSpanBridgeable(
                                src_ticks[src_lp],
                                src_ticks[src_l],
                                src_frames[src_lp],
                                src_frames[src_l],
                                limits)) {
                        cubic_ctx.left_prev = BracketObservation{
                                .src_idx = src_lp,
                                .frame_idx = src_frames[src_lp],
                                .tick = src_ticks[src_lp],
                                .value = static_cast<double>(src_col[src_lp])};
                    }
                }
                if (k + 2U < num_finite) {
                    std::size_t const src_rn = col_finite[k + 2U];
                    if (isSpanBridgeable(
                                src_ticks[src_r],
                                src_ticks[src_rn],
                                src_frames[src_r],
                                src_frames[src_rn],
                                limits)) {
                        cubic_ctx.right_next = BracketObservation{
                                .src_idx = src_rn,
                                .frame_idx = src_frames[src_rn],
                                .tick = src_ticks[src_rn],
                                .value = static_cast<double>(src_col[src_rn])};
                    }
                }
            }

            for (std::size_t dr = dst_l + 1U; dr < dst_r; ++dr) {
                EvaluatedImputation const eval =
                        evaluateImputationAt(params.method, cubic_ctx, out_slots[dr].tick);
                dst_col[dr] = eval.value;
                row_has_imputed[dr] = 1U;
                auto & anc_vec = row_ancestors[dr];
                for (std::size_t a = 0U; a < eval.ancestor_count; ++a) {
                    anc_vec.push_back(eval.ancestors[a]);
                }
            }
        }
    }

    // Build compact PiecewiseRunMap: 100%-observed rows -> runs, rows with any imputed cell -> outliers
    std::vector<ContiguousIndexRun> runs;
    std::vector<SparseIndexOutlier> outliers;
    for (std::size_t dr = 0U; dr < out_rows; ++dr) {
        std::optional<std::size_t> const src_row = out_slots[dr].src_row;
        if (row_has_imputed[dr] == 0U && src_row.has_value()) {
            appendObservedRun(runs, dr, *src_row);
            continue;
        }
        auto & anc_vec = row_ancestors[dr];
        if (src_row.has_value()) {
            anc_vec.push_back(*src_row);
        }
        std::ranges::sort(anc_vec);
        auto const unique_sub = std::ranges::unique(anc_vec);
        anc_vec.erase(unique_sub.begin(), unique_sub.end());
        appendUniqueOutliers(outliers, dr, anc_vec);
    }

    auto const & col_names = input.columnNames();
    std::shared_ptr<TensorData> out_tensor;

    if (is_time_rows) {
        std::shared_ptr<TimeIndexStorage> out_ts;
        if (!inserted_any_row) {
            out_ts = row_desc.timeStoragePtr();
        } else {
            std::vector<TimeFrameIndex> out_times;
            out_times.reserve(out_rows);
            for (auto const & slot: out_slots) {
                out_times.emplace_back(slot.frame);
            }
            out_ts = buildOutputTimeStorage(std::move(out_times));
        }
        auto tf_sp = input.getTimeFrame();
        if (!tf_sp) {
            tf_sp = row_desc.timeFrame();
        }
        out_tensor = std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(
                        std::move(out_mat), std::move(out_ts), tf_sp, col_names));
        if (tf_sp) {
            out_tensor->setTimeFrame(tf_sp);
        }
    } else {
        out_tensor = std::make_shared<TensorData>(
                TensorData::createOrdinal2DFromStorage(
                        TensorStorageWrapper(ArmadilloTensorStorage(std::move(out_mat))),
                        nullptr,
                        col_names));
    }

    ctx.reportProgress(100);
    return {
            .tensor = std::move(out_tensor),
            .provenance_map = PiecewiseRunMap(std::move(runs), std::move(outliers))};
}

std::shared_ptr<TensorData> tensorImputeShortGaps(
        TensorData const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx) {
    auto res = tensorImputeShortGapsWithProvenance(input, params, ctx);
    if (res.tensor && ctx.output_mapping != nullptr) {
        *ctx.output_mapping = std::move(res.provenance_map);
    }
    return std::move(res.tensor);
}

}// namespace Neuralyzer::Transforms::V2::Examples

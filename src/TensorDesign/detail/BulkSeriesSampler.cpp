/**
 * @file BulkSeriesSampler.cpp
 * @brief Implementation of bulk $O(N)$ row-axis sampling for `AnalogTimeSeries` and `RaggedAnalogTimeSeries`
 */
#include "TensorDesign/detail/BulkSeriesSampler.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "TensorDesign/detail/DesignProvenance.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <variant>

namespace Neuralyzer::TensorDesign::detail {

namespace {

using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

struct AlignedIndexQueries {
    std::vector<TimeFrameIndex> indices;
    std::vector<std::uint8_t> valid;
    bool is_sorted = true;
};

[[nodiscard]] bool sharesTimeFrame(
        std::shared_ptr<TimeFrame const> const & a,
        std::shared_ptr<TimeFrame const> const & b) noexcept {
    if (!a || !b) {
        return false;
    }
    if (a.get() == b.get()) {
        return true;
    }
    return a->containerId().isValid() && a->containerId() == b->containerId();
}

[[nodiscard]] std::optional<TimeFrameIndex> resolvePrecedingFrameInBounds(
        TimeFrame const & tf,
        ClockTicks const query_tick,
        ClockTicks const first_tick,
        ClockTicks const last_tick) {
    if (query_tick < first_tick || query_tick > last_tick) {
        return std::nullopt;
    }
    TimeFrameIndex const candidate = tf.getIndexAtTime(query_tick, /*preceding=*/false);
    if (tf.getTimeAtIndex(candidate) == query_tick) {
        return candidate;
    }
    if (candidate <= TimeFrameIndex{0}) {
        return std::nullopt;
    }
    return TimeFrameIndex{candidate.getValue() - 1};
}

[[nodiscard]] AlignedIndexQueries extractQueriesFromTimeStorage(TimeIndexStorage const & ts, std::size_t const n) {
    AlignedIndexQueries out;
    out.indices.reserve(n);
    out.valid.assign(n, 1U);
    for (std::size_t i = 0U; i < n; ++i) {
        TimeFrameIndex const idx = ts.getTimeFrameIndexAt(i);
        if (!out.indices.empty() && idx < out.indices.back()) {
            out.is_sorted = false;
        }
        out.indices.push_back(idx);
    }
    return out;
}

[[nodiscard]] AlignedIndexQueries alignClockTicksToSeriesFrame(
        std::span<ClockTicks const> const row_ticks,
        TimeFrame const * const series_tf) {
    std::size_t const n = row_ticks.size();
    AlignedIndexQueries out;
    out.indices.assign(n, TimeFrameIndex{-1});
    out.valid.assign(n, 0U);
    if (n == 0U) {
        return out;
    }

    if (series_tf == nullptr) {
        constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();
        std::optional<TimeFrameIndex> prev_valid;
        for (std::size_t i = 0U; i < n; ++i) {
            if (row_ticks[i].getValue() == kUnresolvedSentinelTick) {
                continue;
            }
            TimeFrameIndex const idx{row_ticks[i].getValue()};
            if (prev_valid.has_value() && idx < *prev_valid) {
                out.is_sorted = false;
            }
            prev_valid = idx;
            out.indices[i] = idx;
            out.valid[i] = 1U;
        }
        return out;
    }

    int const total_frames = series_tf->getTotalFrameCount();
    if (total_frames <= 0) {
        return out;
    }
    ClockTicks const first_tick = series_tf->getTimeAtIndex(TimeFrameIndex{0});
    ClockTicks const last_tick =
            series_tf->getTimeAtIndex(TimeFrameIndex{static_cast<std::int64_t>(total_frames - 1)});

    std::optional<TimeFrameIndex> prev_valid;
    for (std::size_t i = 0U; i < n; ++i) {
        auto const aligned =
                resolvePrecedingFrameInBounds(*series_tf, row_ticks[i], first_tick, last_tick);
        if (!aligned.has_value()) {
            continue;
        }
        if (prev_valid.has_value() && *aligned < *prev_valid) {
            out.is_sorted = false;
        }
        prev_valid = *aligned;
        out.indices[i] = *aligned;
        out.valid[i] = 1U;
    }
    return out;
}

[[nodiscard]] std::vector<float> sampleAnalogAtQueries(
        AnalogTimeSeries const & series,
        AlignedIndexQueries const & queries) {
    std::size_t const n_rows = queries.indices.size();
    auto const & out_ts = series.getTimeStorage();
    std::size_t const n_samples = series.getNumSamples();
    if (!out_ts || n_samples == 0U || out_ts->size() == 0U) {
        return std::vector<float>(n_rows, kNaN);
    }

    auto const span = series.getAnalogTimeSeries();
    bool const has_span = (span.size() == n_samples);
    auto const vals_view = series.viewValues();
    auto const value_at = [&](std::size_t const pos) -> float {
        return has_span ? span[pos] : vals_view[pos];
    };

    std::vector<float> result(n_rows, kNaN);
    std::size_t const valid_count = std::min(n_samples, out_ts->size());

    if (out_ts->isDense()) {
        std::int64_t const out_start = out_ts->getTimeFrameIndexAt(0).getValue();
        auto const out_len = static_cast<std::int64_t>(valid_count);
        for (std::size_t i = 0U; i < n_rows; ++i) {
            if (queries.valid[i] == 0U) {
                continue;
            }
            std::int64_t const rel = queries.indices[i].getValue() - out_start;
            if (rel >= 0 && rel < out_len) {
                result[i] = value_at(static_cast<std::size_t>(rel));
            }
        }
        return result;
    }

    if (queries.is_sorted) {
        std::size_t out_pos = 0U;
        for (std::size_t i = 0U; i < n_rows; ++i) {
            if (queries.valid[i] == 0U) {
                continue;
            }
            TimeFrameIndex const target = queries.indices[i];
            while (out_pos < valid_count && out_ts->getTimeFrameIndexAt(out_pos) < target) {
                ++out_pos;
            }
            if (out_pos < valid_count && out_ts->getTimeFrameIndexAt(out_pos) == target) {
                result[i] = value_at(out_pos);
            }
        }
        return result;
    }

    for (std::size_t i = 0U; i < n_rows; ++i) {
        if (queries.valid[i] == 0U) {
            continue;
        }
        auto const pos = out_ts->findArrayPositionForTimeIndex(queries.indices[i]);
        if (pos.has_value() && *pos < valid_count) {
            result[i] = value_at(*pos);
        }
    }
    return result;
}

[[nodiscard]] std::vector<float> sampleRaggedAnalogAtQueries(
        RaggedAnalogTimeSeries const & series,
        AlignedIndexQueries const & queries,
        TimeFrame const * const effective_tf) {
    std::size_t const n_rows = queries.indices.size();
    std::vector<float> result(n_rows, kNaN);

    if (queries.is_sorted) {
        auto elems = series.elementsView();
        auto it = elems.begin();
        auto const end = elems.end();
        for (std::size_t i = 0U; i < n_rows; ++i) {
            if (queries.valid[i] == 0U) {
                continue;
            }
            TimeFrameIndex const target = queries.indices[i];
            while (it != end && (*it).time() < target) {
                ++it;
            }
            if (it != end && (*it).time() == target) {
                result[i] = (*it).value();
            }
        }
        return result;
    }

    int const frame_count = (effective_tf != nullptr) ? effective_tf->getTotalFrameCount() : 0;
    for (std::size_t i = 0U; i < n_rows; ++i) {
        if (queries.valid[i] == 0U) {
            continue;
        }
        TimeFrameIndex const t = queries.indices[i];
        if (frame_count > 0) {
            if (t.getValue() < 0 || t.getValue() >= frame_count) {
                continue;
            }
            auto const span =
                    series.getSpanAtTime(effective_tf->getTimeAtIndex(t), ClockLookupMode::Exact);
            if (!span.empty()) {
                result[i] = span[0];
            }
        } else {
            auto const span =
                    series.getSpanAtTime(ClockTicks{t.getValue()}, ClockLookupMode::Exact);
            if (!span.empty()) {
                result[i] = span[0];
            }
        }
    }
    return result;
}

}// namespace

std::expected<std::vector<float>, PipelineError> sampleFloatSeriesAtRowAxis(
        DataTypeVariant const & series_output,
        ExtractedRowAxis const & rows,
        std::shared_ptr<TimeFrame const> const & fallback_series_tf,
        std::string_view const column_name) {
    return std::visit(
            [&](auto const & ptr) -> std::expected<std::vector<float>, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return makeDesignError(
                            PipelineErrorCode::MissingInputSource,
                            "Bulk-sampled series pointer is null",
                            std::string{column_name});
                }

                if constexpr (std::is_same_v<T, AnalogTimeSeries> ||
                              std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    std::shared_ptr<TimeFrame const> const series_tf = ptr->getTimeFrame();
                    std::shared_ptr<TimeFrame const> const effective_tf =
                            series_tf ? series_tf : fallback_series_tf;

                    if (rows.row_descriptor.type() == ::RowType::TimeFrameIndex) {
                        auto const row_ts = rows.row_descriptor.timeStoragePtr();
                        auto const row_tf = rows.row_descriptor.timeFrame();
                        if (row_ts != nullptr && row_ts->size() >= rows.num_rows &&
                            ((!row_tf && !effective_tf) || sharesTimeFrame(row_tf, effective_tf))) {
                            if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                                auto const & out_ts = ptr->getTimeStorage();
                                auto const span = ptr->getAnalogTimeSeries();
                                if (out_ts && span.size() == rows.num_rows &&
                                    out_ts->size() == rows.num_rows &&
                                    (row_ts.get() == out_ts.get() ||
                                     (row_ts->isDense() && out_ts->isDense() &&
                                      row_ts->getTimeFrameIndexAt(0) ==
                                              out_ts->getTimeFrameIndexAt(0)))) {
                                    return std::vector<float>(span.begin(), span.end());
                                }
                                return sampleAnalogAtQueries(
                                        *ptr, extractQueriesFromTimeStorage(*row_ts, rows.num_rows));
                            } else {
                                return sampleRaggedAnalogAtQueries(
                                        *ptr,
                                        extractQueriesFromTimeStorage(*row_ts, rows.num_rows),
                                        effective_tf.get());
                            }
                        }
                    }

                    auto const * row_ticks = std::get_if<std::vector<ClockTicks>>(&rows.values);
                    if (row_ticks == nullptr || row_ticks->size() != rows.num_rows) {
                        return makeDesignError(
                                PipelineErrorCode::InputTypeMismatch,
                                "Bulk series sampling requires a ClockTicks row axis",
                                std::string{column_name});
                    }
                    AlignedIndexQueries const queries =
                            alignClockTicksToSeriesFrame(*row_ticks, effective_tf.get());
                    if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                        return sampleAnalogAtQueries(*ptr, queries);
                    } else {
                        return sampleRaggedAnalogAtQueries(*ptr, queries, effective_tf.get());
                    }
                } else {
                    return makeDesignError(
                            PipelineErrorCode::OutputTypeMismatch,
                            "Bulk series sampling requires AnalogTimeSeries or RaggedAnalogTimeSeries output",
                            std::string{column_name});
                }
            },
            series_output);
}

}// namespace Neuralyzer::TensorDesign::detail

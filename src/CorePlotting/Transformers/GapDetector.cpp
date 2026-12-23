/**
 * @file GapDetector.cpp
 * @brief Implementation of `CorePlotting::GapDetector` using lossless 64-bit `ClockTicks`.
 */
#include "GapDetector.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace CorePlotting {

namespace {

[[nodiscard]] ClockTicks lookupClockTicks(
        TimeFrameIndex const idx,
        TimeFrame const & time_frame,
        std::int64_t const clock_frame_count) noexcept {
    std::int64_t const raw = idx.getValue();
    if (raw >= 0 && raw < clock_frame_count) {
        return time_frame.getTimeAtIndex(idx);
    }
    return ClockTicks{raw};
}

}// namespace

GapDetector::GapDetector(Config const & config)
    : _config(config) {}

void GapDetector::setGapSpec(Neuralyzer::Time::ClockTicksGapSpec spec) {
    _config.gap_spec = spec;
}

void GapDetector::setMaxStepTicks(std::optional<ClockTicks> max_step_ticks) {
    _config.gap_spec.max_step_ticks = max_step_ticks;
    _config.gap_spec.ignore_gaps = false;
}

void GapDetector::setValueThreshold(float threshold) {
    _config.value_threshold = threshold;
}

void GapDetector::setMinSegmentLength(int length) {
    _config.min_segment_length = length;
}

bool GapDetector::isGapBetween(
        SampleTransition const & transition,
        std::optional<ClockTicks> const max_step_ticks,
        float const value_threshold) noexcept {
    if (max_step_ticks.has_value()) {
        std::int64_t const prev_val = transition.prev_time.getValue();
        std::int64_t const curr_val = transition.curr_time.getValue();
        if (curr_val < prev_val || (curr_val - prev_val) > max_step_ticks->getValue()) {
            return true;
        }
    }

    if (value_threshold > 0.0f) {
        if (std::abs(transition.curr_value - transition.prev_value) > value_threshold) {
            return true;
        }
    }

    return false;
}

RenderablePolyLineBatch GapDetector::transform(
        AnalogTimeSeries const & series,
        TimeFrame const & time_frame,
        EntityId const entity_id,
        ClockTicks const x_origin) const {
    RenderablePolyLineBatch batch;
    batch.global_entity_id = entity_id;

    auto const & time_storage = series.getTimeStorage();
    std::size_t const num_samples = series.getNumSamples();
    if (!time_storage || num_samples == 0U || time_storage->size() != num_samples) {
        return batch;
    }

    auto const segments = Neuralyzer::Time::partitionContiguousSegments(
            *time_storage, &time_frame, _config.gap_spec);
    if (segments.empty()) {
        return batch;
    }

    std::size_t const min_segment_len = static_cast<std::size_t>(std::max(_config.min_segment_length, 1));
    std::int64_t const clock_frames = static_cast<std::int64_t>(time_frame.getTotalFrameCount());
    auto const data_span = series.getAnalogTimeSeries();
    bool const has_contiguous_span = (data_span.size() == num_samples);
    bool const check_value = (_config.value_threshold > 0.0f);

    batch.vertices.reserve(num_samples * 2U);
    batch.line_start_indices.reserve(segments.size());
    batch.line_vertex_counts.reserve(segments.size());

    auto const * dense_time = dynamic_cast<DenseTimeIndexStorage const *>(time_storage.get());
    std::int64_t const dense_start = (dense_time != nullptr) ? dense_time->getStartIndex().getValue() : 0;

    auto index_at = [&](std::size_t const i) -> TimeFrameIndex {
        if (dense_time != nullptr) {
            return TimeFrameIndex{dense_start + static_cast<std::int64_t>(i)};
        }
        return time_storage->getTimeFrameIndexAt(i);
    };

    if (!check_value) {
        for (auto const & seg: segments) {
            if (seg.size() < min_segment_len) {
                continue;
            }

            auto const start_index = static_cast<int32_t>(batch.vertices.size() / 2U);
            auto const vertex_count = static_cast<int32_t>(seg.size());

            if (has_contiguous_span) {
                for (std::size_t i = seg.begin_idx; i < seg.end_idx; ++i) {
                    ClockTicks const t = lookupClockTicks(index_at(i), time_frame, clock_frames);
                    batch.vertices.push_back(static_cast<float>(t - x_origin));
                    batch.vertices.push_back(data_span[i]);
                }
            } else {
                for (auto const & tv: series.viewTimeValueRange(
                             DataArrayIndex{seg.begin_idx}, DataArrayIndex{seg.end_idx})) {
                    ClockTicks const t = lookupClockTicks(tv.time_frame_index, time_frame, clock_frames);
                    batch.vertices.push_back(static_cast<float>(t - x_origin));
                    batch.vertices.push_back(tv.value());
                }
            }

            batch.line_start_indices.push_back(start_index);
            batch.line_vertex_counts.push_back(vertex_count);
        }
        return batch;
    }

    // Sub-split each temporally contiguous segment by optional amplitude threshold.
    std::size_t const min_segment_floats = min_segment_len * 2U;
    std::vector<float> segment_vertices;
    segment_vertices.reserve(num_samples * 2U);

    auto finalize_subsegment = [&]() {
        if (segment_vertices.size() >= min_segment_floats) {
            auto const start_index = static_cast<int32_t>(batch.vertices.size() / 2U);
            auto const vertex_count = static_cast<int32_t>(segment_vertices.size() / 2U);
            batch.line_start_indices.push_back(start_index);
            batch.line_vertex_counts.push_back(vertex_count);
            batch.vertices.insert(batch.vertices.end(),
                                  segment_vertices.begin(),
                                  segment_vertices.end());
        }
        segment_vertices.clear();
    };

    for (auto const & seg: segments) {
        if (seg.size() < min_segment_len) {
            continue;
        }

        segment_vertices.clear();
        bool first_in_seg = true;
        float prev_value = 0.0f;

        auto push_sample = [&](TimeFrameIndex const idx, float const value) {
            if (!first_in_seg && std::abs(value - prev_value) > _config.value_threshold) {
                finalize_subsegment();
            }
            ClockTicks const t = lookupClockTicks(idx, time_frame, clock_frames);
            segment_vertices.push_back(static_cast<float>(t - x_origin));
            segment_vertices.push_back(value);
            prev_value = value;
            first_in_seg = false;
        };

        if (has_contiguous_span) {
            for (std::size_t i = seg.begin_idx; i < seg.end_idx; ++i) {
                push_sample(index_at(i), data_span[i]);
            }
        } else {
            for (auto const & tv: series.viewTimeValueRange(
                         DataArrayIndex{seg.begin_idx}, DataArrayIndex{seg.end_idx})) {
                push_sample(tv.time_frame_index, tv.value());
            }
        }

        finalize_subsegment();
    }

    return batch;
}

RenderablePolyLineBatch GapDetector::transform(
        std::span<ClockTicks const> const clock_times,
        std::span<float const> const data_values,
        EntityId const entity_id,
        TimeFrame const * clock,
        ClockTicks const x_origin) const {
    RenderablePolyLineBatch batch;
    batch.global_entity_id = entity_id;

    if (clock_times.size() != data_values.size() || clock_times.empty()) {
        return batch;
    }

    auto const max_step_ticks = Neuralyzer::Time::resolveMaxStepTicks(_config.gap_spec, clock);
    std::size_t const min_segment_floats = static_cast<std::size_t>(std::max(_config.min_segment_length, 1)) * 2U;

    batch.vertices.reserve(clock_times.size() * 2U);

    std::vector<float> segment_vertices;
    segment_vertices.reserve(clock_times.size() * 2U);

    auto finalize_segment = [&]() {
        if (segment_vertices.size() >= min_segment_floats) {
            auto const start_index = static_cast<int32_t>(batch.vertices.size() / 2U);
            auto const vertex_count = static_cast<int32_t>(segment_vertices.size() / 2U);
            batch.line_start_indices.push_back(start_index);
            batch.line_vertex_counts.push_back(vertex_count);
            batch.vertices.insert(batch.vertices.end(),
                                  segment_vertices.begin(),
                                  segment_vertices.end());
        }
        segment_vertices.clear();
    };

    for (std::size_t i = 0U; i < clock_times.size(); ++i) {
        if (i > 0U &&
            isGapBetween(SampleTransition{
                                 .prev_time = clock_times[i - 1U],
                                 .curr_time = clock_times[i],
                                 .prev_value = data_values[i - 1U],
                                 .curr_value = data_values[i]},
                         max_step_ticks, _config.value_threshold)) {
            finalize_segment();
        }

        segment_vertices.push_back(static_cast<float>(clock_times[i] - x_origin));
        segment_vertices.push_back(data_values[i]);
    }

    finalize_segment();

    return batch;
}

RenderablePolyLineBatch GapDetector::segmentByGaps(
        std::vector<MappedAnalogVertex> const & vertices,
        Config const & config,
        TimeFrame const * clock) {
    return segmentByGaps(std::span<MappedAnalogVertex const>{vertices}, config, clock);
}

}// namespace CorePlotting

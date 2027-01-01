/**
 * @file StochasticDataBuilders.cpp
 * @brief Out-of-line spec-driven `DataTypeVariant` container builders shared by coverage-guided
 *        and PRNG-driven stochastic test suites.
 */

#include "stochastic/StochasticDataBuilders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::TestStochastic {

namespace {

constexpr std::int64_t kClockFrameCount = 700;
constexpr std::int32_t kDefaultCanvasExtent = 32;

[[nodiscard]] std::int64_t clampFrameOffset(std::int64_t const raw) noexcept {
    return std::clamp<std::int64_t>(raw, 0, 560);
}

[[nodiscard]] std::shared_ptr<AnalogTimeSeries> buildAnalogFromSamples(
        std::span<FuzzSamplePayload const> samples,
        std::uint8_t const clock_mode,
        std::shared_ptr<TimeFrame> const & clock) {
    if ((clock_mode & 1U) == 0U) {
        std::vector<float> vals;
        vals.reserve(samples.size());
        for (FuzzSamplePayload const & s: samples) {
            vals.push_back(s.primary);
        }
        auto series = std::make_shared<AnalogTimeSeries>(std::move(vals), samples.size());
        series->setTimeFrame(clock);
        return series;
    }

    std::map<std::int64_t, float> time_to_val;
    for (FuzzSamplePayload const & s: samples) {
        time_to_val[clampFrameOffset(s.time_offset)] = s.primary;
    }
    std::vector<float> vals;
    std::vector<TimeFrameIndex> times;
    vals.reserve(time_to_val.size());
    times.reserve(time_to_val.size());
    for (auto const & [t, v]: time_to_val) {
        times.emplace_back(t);
        vals.push_back(v);
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));
    series->setTimeFrame(clock);
    return series;
}

[[nodiscard]] std::shared_ptr<TensorData> buildTensorFromSamples(
        std::span<FuzzSamplePayload const> samples,
        FuzzContainerSpec const & spec,
        std::shared_ptr<TimeFrame> const & clock) {
    if (samples.empty()) {
        return std::make_shared<TensorData>();
    }

    std::size_t const cols = std::clamp<std::size_t>(spec.tensor_cols, 1U, 8U);
    std::vector<std::string> col_names;
    col_names.reserve(cols);
    for (std::size_t c = 0U; c < cols; ++c) {
        col_names.push_back("c" + std::to_string(c));
    }

    auto const cell_value = [](FuzzSamplePayload const & s, std::size_t const c) noexcept -> float {
        return (c % 2U == 0U)
                       ? (s.primary + static_cast<float>(c) * 0.25f)
                       : (s.secondary - static_cast<float>(c) * 0.25f);
    };

    std::uint8_t const rep_kind = spec.clock_mode % 5U;

    // Representation 1: TimeFrameIndex-indexed rows (deduplicated & sorted)
    if (rep_kind == 1U) {
        std::map<std::int64_t, FuzzSamplePayload const *> unique_rows;
        for (FuzzSamplePayload const & s: samples) {
            unique_rows[clampFrameOffset(s.time_offset)] = &s;
        }
        std::size_t const rows = unique_rows.size();
        std::vector<TimeFrameIndex> row_times;
        std::vector<float> flat(rows * cols, 0.0f);
        row_times.reserve(rows);
        std::size_t r_idx = 0U;
        for (auto const & [t, s_ptr]: unique_rows) {
            row_times.emplace_back(t);
            for (std::size_t c = 0U; c < cols; ++c) {
                flat[r_idx * cols + c] = cell_value(*s_ptr, c);
            }
            ++r_idx;
        }
        auto ts = TimeIndexStorageFactory::createFromTimeIndices(std::move(row_times));
        return std::make_shared<TensorData>(TensorData::createTimeSeries2D(
                flat, rows, cols, std::move(ts), clock, std::move(col_names)));
    }

    std::size_t const rows = samples.size();

    // Representation 3: LazyColumnTensorStorage-backed ordinal tensor
    if (rep_kind == 3U) {
        std::vector<ColumnSource> lazy_cols;
        lazy_cols.reserve(cols);
        for (std::size_t c = 0U; c < cols; ++c) {
            std::vector<float> col_data(rows, 0.0f);
            for (std::size_t r = 0U; r < rows; ++r) {
                col_data[r] = cell_value(samples[r], c);
            }
            lazy_cols.push_back(ColumnSource{
                    .name = col_names[c],
                    .provider = [captured = std::move(col_data)]() { return captured; },
                    .cache = std::nullopt});
        }
        return std::make_shared<TensorData>(TensorData::createFromLazyColumns(
                rows, std::move(lazy_cols), RowDescriptor::ordinal(rows)));
    }

    std::vector<float> flat(rows * cols, 0.0f);
    for (std::size_t r = 0U; r < rows; ++r) {
        for (std::size_t c = 0U; c < cols; ++c) {
            flat[r * cols + c] = cell_value(samples[r], c);
        }
    }

    // Representation 2: Interval-indexed rows
    if (rep_kind == 2U) {
        std::vector<TimeFrameInterval> row_ivs;
        row_ivs.reserve(rows);
        for (FuzzSamplePayload const & s: samples) {
            std::int64_t const start = clampFrameOffset(s.time_offset);
            std::int64_t const width = static_cast<std::int64_t>(s.sub_count % 16U);
            row_ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + width});
        }
        return std::make_shared<TensorData>(TensorData::createFromIntervals(
                flat, rows, cols, row_ivs, clock, std::move(col_names)));
    }

    // Representation 4: EntityId foreign-key rows
    if (rep_kind == 4U) {
        std::vector<EntityId> entity_ids;
        entity_ids.reserve(rows);
        for (std::size_t r = 0U; r < rows; ++r) {
            entity_ids.emplace_back(static_cast<std::uint64_t>(r + 1U));
        }
        return std::make_shared<TensorData>(TensorData::createFromEntityIds(
                flat, rows, cols, std::move(entity_ids), clock, std::move(col_names)));
    }

    // Representation 0: Dense ordinal 2D tensor
    return std::make_shared<TensorData>(
            TensorData::createOrdinal2D(flat, rows, cols, std::move(col_names)));
}

}// namespace

std::shared_ptr<TimeFrame> makeFuzzTimeFrame(std::uint8_t const clock_mode) {
    static std::array<std::shared_ptr<TimeFrame>, 3> const kCachedClocks = []() {
        std::array<std::shared_ptr<TimeFrame>, 3> clocks;
        for (std::size_t mode = 0U; mode < clocks.size(); ++mode) {
            std::vector<int> ticks;
            ticks.reserve(static_cast<std::size_t>(kClockFrameCount));
            int running = 0;
            for (int i = 0; i < static_cast<int>(kClockFrameCount); ++i) {
                ticks.push_back(running);
                switch (mode) {
                    case 0U:
                        running += 1;
                        break;
                    case 1U:
                        running += 10;
                        break;
                    default:
                        running += 1 + ((i * 7 + 3) % 9);
                        break;
                }
            }
            clocks[mode] = std::make_shared<TimeFrame>(std::move(ticks));
        }
        return clocks;
    }();
    return kCachedClocks[clock_mode % 3U];
}

DataTypeVariant buildFuzzContainer(FuzzContainerSpec const & spec) {
    auto const clock = makeFuzzTimeFrame(spec.clock_mode);
    std::size_t const n = std::min<std::size_t>(spec.samples.size(), 32U);
    std::span<FuzzSamplePayload const> const bounded_samples(spec.samples.data(), n);

    switch (spec.data_type) {
        case DM_DataType::Analog:
            return buildAnalogFromSamples(bounded_samples, spec.clock_mode, clock);

        case DM_DataType::RaggedAnalog:
            return buildRaggedContainerFromSamples<RaggedAnalogTimeSeries>(
                    bounded_samples, clock, kDefaultCanvasExtent);

        case DM_DataType::Points:
            return buildRaggedContainerFromSamples<PointData>(
                    bounded_samples, clock, kDefaultCanvasExtent);

        case DM_DataType::Line:
            return buildRaggedContainerFromSamples<LineData>(
                    bounded_samples, clock, kDefaultCanvasExtent);

        case DM_DataType::Mask:
            return buildRaggedContainerFromSamples<MaskData>(
                    bounded_samples, clock, kDefaultCanvasExtent);

        case DM_DataType::DigitalEvent: {
            std::vector<TimeFrameIndex> events;
            events.reserve(n);
            for (FuzzSamplePayload const & s: bounded_samples) {
                events.emplace_back(clampFrameOffset(s.time_offset));
            }
            auto ev_series = std::make_shared<DigitalEventSeries>(std::move(events));
            ev_series->setTimeFrame(clock);
            return ev_series;
        }

        case DM_DataType::DigitalInterval: {
            std::vector<TimeFrameInterval> intervals;
            intervals.reserve(n);
            for (FuzzSamplePayload const & s: bounded_samples) {
                std::int64_t const start = clampFrameOffset(s.time_offset);
                std::int64_t const width =
                        clampFiniteToInt64(std::abs(static_cast<double>(s.primary)), 0, 64, 0);
                intervals.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + width});
            }
            if ((spec.clock_mode & 1U) != 0U) {
                return DigitalIntervalSeries::createOverlapping(std::move(intervals), clock);
            }
            auto iv_series = std::make_shared<DigitalIntervalSeries>(std::move(intervals));
            iv_series->setTimeFrame(clock);
            return iv_series;
        }

        case DM_DataType::Tensor:
        default:
            return buildTensorFromSamples(bounded_samples, spec, clock);
    }
}

FuzzContainerSpec makeRandomContainerSpec(
        DM_DataType const data_type,
        std::mt19937_64 & rng,
        std::size_t const max_samples) {
    std::size_t const cap = std::min<std::size_t>(max_samples, 32U);
    std::size_t const count = randomIndex(rng, cap + 1U);
    std::uniform_real_distribution<float> val_dist(-25.0f, 25.0f);

    FuzzContainerSpec spec;
    spec.data_type = data_type;
    spec.clock_mode = static_cast<std::uint8_t>(randomIndex(rng, 15U));
    spec.tensor_cols = static_cast<std::uint8_t>(1U + randomIndex(rng, 6U));
    spec.samples.reserve(count);

    for (std::size_t i = 0U; i < count; ++i) {
        spec.samples.push_back(FuzzSamplePayload{
                .time_offset = randomInt64(rng, 0, kDefaultMaxFrameIndex),
                .primary = val_dist(rng),
                .secondary = val_dist(rng),
                .sub_count = static_cast<std::uint8_t>(1U + randomIndex(rng, 8U))});
    }
    return spec;
}

DataTypeVariant makeRandomContainerVariant(
        DM_DataType const data_type,
        std::mt19937_64 & rng,
        std::size_t const max_samples) {
    return buildFuzzContainer(makeRandomContainerSpec(data_type, rng, max_samples));
}

}// namespace Neuralyzer::TestStochastic

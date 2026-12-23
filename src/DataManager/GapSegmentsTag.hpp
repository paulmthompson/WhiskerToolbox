/**
 * @file GapSegmentsTag.hpp
 * @brief Clock-dependent derived-property tag caching physical `ClockTicks` contiguous segments
 *
 * Bridges Tier-0 `Neuralyzer::Time::partitionContiguousSegments` with `DerivedPropertyCache` for
 * time-indexed containers (`AnalogTimeSeries` and `RowType::TimeFrameIndex` `TensorData`). Because
 * `depends_on_clock` is `true`, cache entries track both the container's `(containerId, version)`
 * and the clock's `(containerId, version)` alongside `ClockTicksGapSpec`, invalidating automatically
 * whenever either the series indices or its physical clock changes.
 *
 * @note Owns only the tag adapter and parameter hashing; gap segmentation math resides in
 *       `TimeFrame/TemporalGapSegmentation.hpp` and memoization resides in `DerivedPropertyCache`.
 */
#ifndef DATAMANAGER_GAP_SEGMENTS_TAG_HPP
#define DATAMANAGER_GAP_SEGMENTS_TAG_HPP

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DerivedPropertyCache.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TemporalGapSegmentation.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace Neuralyzer {

/**
 * @brief Derived-property tag partitioning a time-indexed container into maximal gap-free segments.
 */
struct GapSegmentsTag {
    using Params = Neuralyzer::Time::ClockTicksGapSpec;
    using Result = std::vector<Neuralyzer::Time::ContiguousIndexSegment>;

    struct ParamsHash {
        [[nodiscard]] std::size_t operator()(Params const & p) const noexcept {
            std::size_t seed = std::hash<bool>{}(p.ignore_gaps);
            seed = detail::combineHash(seed, std::hash<bool>{}(p.max_step_ticks.has_value()));
            if (p.max_step_ticks.has_value()) {
                seed = detail::combineHash(
                        seed, std::hash<std::int64_t>{}(p.max_step_ticks->getValue()));
            }
            // Normalize -0.0 to +0.0 so equal doubles always produce identical hashes.
            double const mult = (p.cadence_multiplier == 0.0) ? 0.0 : p.cadence_multiplier;
            seed = detail::combineHash(seed, std::hash<double>{}(mult));
            return seed;
        }
    };

    static constexpr bool depends_on_clock = true;

    /**
     * @brief Partition @p series into contiguous `ClockTicks` segments under @p clock and @p params.
     *
     * Uses @p clock strictly as supplied (pass `series.getTimeFrame().get()` to evaluate against
     * the container's bound clock; `nullptr` falls back to 1 tick per `TimeFrameIndex`).
     */
    [[nodiscard]] static Result compute(
            AnalogTimeSeries const & series,
            TimeFrame const * clock,
            Params const & params = {}) {
        auto const & time_storage = series.getTimeStorage();
        if (!time_storage) {
            return {};
        }
        return Neuralyzer::Time::partitionContiguousSegments(*time_storage, clock, params);
    }

    /**
     * @brief Partition a `TensorData` container into contiguous `ClockTicks` segments.
     *
     * For `RowType::TimeFrameIndex`, partitions `tensor.rows().timeStorage()` under @p clock.
     * Non-temporal row types (`Ordinal`, `Interval`, `EntityId`) have no `TimeFrameIndex` gaps
     * and return a single segment covering `[0, numRows())` (or empty if `numRows() == 0`).
     */
    [[nodiscard]] static Result compute(
            TensorData const & tensor,
            TimeFrame const * clock,
            Params const & params = {}) {
        if (tensor.rowType() != RowType::TimeFrameIndex) {
            std::size_t const n = tensor.numRows();
            if (n == 0U) {
                return {};
            }
            return {Neuralyzer::Time::ContiguousIndexSegment{.begin_idx = 0U, .end_idx = n}};
        }
        return Neuralyzer::Time::partitionContiguousSegments(
                tensor.rows().timeStorage(), clock, params);
    }
};

}// namespace Neuralyzer

#endif// DATAMANAGER_GAP_SEGMENTS_TAG_HPP

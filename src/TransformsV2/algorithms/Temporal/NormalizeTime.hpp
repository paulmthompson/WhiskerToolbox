#ifndef NEURALYZER_V2_NORMALIZE_TIME_HPP
#define NEURALYZER_V2_NORMALIZE_TIME_HPP

/**
 * @file NormalizeTime.hpp
 * @brief Temporal normalization and clock-tick shifting transforms for event and analog time series
 *
 * Provides element-level value projections that normalize timestamps relative to a bound alignment
 * time (`PipelineValueStore`) and container-level event transforms that materialize relative
 * `ClockTicks` series or shift event timestamps by a constant `ClockTicks` offset while preserving
 * valid `TimeFrameIndex` storage and exact flat-index provenance when quantization merges events.
 *
 * @note Operates purely on series containers, `TimeFrame` clocks, and `ComputeContext`; does not
 *       own trial-gathering orchestration or host workspace registries.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/EventWithId.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicksReflector.hpp"
#include "core/ComputeContext.hpp"

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// V1 Parameters (manual alignment time setting)
// ============================================================================

// ============================================================================
// V2 Parameters (using param bindings)
// ============================================================================

/**
 * @brief Parameters for time normalization using value store bindings (V2 pattern)
 *
 * This is the recommended V2 replacement for NormalizeTimeParams that uses regular fields
 * populated via JSON parameter bindings instead of manual setAlignmentTime().
 *
 * ## Key Differences from NormalizeTimeParams
 *
 * - `alignment_time` is a regular ClockTicks field, not rfl::Skip
 * - No setAlignmentTime() method - values come from pipeline bindings
 * - Fully serializable via reflect-cpp
 *
 * ## Usage with Pipeline Bindings
 *
 * @code
 * // JSON pipeline definition
 * {
 *   "steps": [{
 *     "transform": "NormalizeTimeValueV2",
 *     "params": {},
 *     "param_bindings": {"alignment_time": "alignment_time"}
 *   }]
 * }
 *
 * // At runtime with GatherResult
 * auto store = buildGatherRowStore(gather_result, i);  // Contains "alignment_time"
 * // Pipeline applies bindings automatically
 * @endcode
 *
 * @see NormalizeTimeParams for legacy approach
 * @see PipelineValueStore for value store documentation
 * @see ParameterBinding.hpp for binding mechanism
 */
struct NormalizeTimeParamsV2 {
    /// Alignment time (t=0 reference point) - populated via binding
    ClockTicks alignment_time{0};
};

/**
 * @brief Parameters for shifting all DigitalEventSeries event times.
 */
struct ShiftDigitalEventSeriesParams {
    /// Clock-tick offset added to every event time.
    int64_t offset{0};
};

// ============================================================================
// V2 Transform Functions
// ============================================================================

/**
 * @brief Normalize a TimeFrameIndex to float value (V2 - uses bound params)
 *
 * This is the V2 version that uses NormalizeTimeParamsV2 with regular fields
 * populated via parameter bindings.
 *
 * @param time Input time to normalize
 * @param params Parameters with alignment_time bound from store
 * @return float The normalized time (time - alignment_time)
 *
 * @code
 * TimeFrameIndex event_time{125};
 * NormalizeTimeParamsV2 params{.alignment_time = 100};
 *
 * float norm_time = normalizeTimeValueV2(event_time, params);
 * // norm_time == 25.0f
 * @endcode
 */
[[nodiscard]] inline float normalizeTimeValueV2(
        TimeFrameIndex const & time,
        NormalizeTimeParamsV2 const & params) {
    return static_cast<float>(time.getValue() - params.alignment_time.getValue());
}

/**
 * @brief Normalize a ClockTicks value (V2 - uses bound params)
 *
 * @param time Input clock-tick time to normalize
 * @param params Parameters with alignment_time bound from store
 * @return ClockTicks The normalized time (time - alignment_time)
 */
[[nodiscard]] inline ClockTicks normalizeClockTicksValueV2(
        ClockTicks const & time,
        NormalizeTimeParamsV2 const & params) {
    return ClockTicks{time.getValue() - params.alignment_time.getValue()};
}

/**
 * @brief Normalize event time to float value (V2 - uses bound params)
 *
 * Convenience function for EventWithId that extracts time and normalizes.
 *
 * @param event Input event with absolute time
 * @param params Parameters with alignment_time bound from store
 * @return float The normalized time (event.time() - alignment_time)
 */
[[nodiscard]] inline float normalizeEventTimeValueV2(
        EventWithId const & event,
        NormalizeTimeParamsV2 const & params) {
    return static_cast<float>(event.time().getValue() - params.alignment_time.getValue());
}

// NOTE: A ClockTicksWithId-specific normalize transform is intentionally not
// registered. TransformPipeline value projections operate on ElementVariant
// types, and ElementVariant contains ClockTicks but not ClockTicksWithId. When
// bindValueProjectionV2 receives a ClockTicksWithId view element it extracts
// element.time() and passes ClockTicks into the pipeline. The original
// ClockTicksWithId remains available to the caller for EntityId access outside
// the TransformPipeline. Therefore NormalizeClockTicksValueV2 is the canonical
// pipeline transform for DigitalEventSeries view elements.
//
// If ElementVariant is later extended to include ClockTicksWithId, this helper
// can be restored and registered deliberately.
// [[nodiscard]] inline float normalizeClockTicksWithIdValueV2(
//         ClockTicksWithId const & event,
//         NormalizeTimeParamsV2 const & params) {
//     return static_cast<float>(event.time() - params.alignment_time);
// }

/**
 * @brief Normalize analog sample time to float value (V2 - uses bound params)
 *
 * @param sample Input sample with absolute time
 * @param params Parameters with alignment_time bound from store
 * @return float The normalized time (sample.time() - alignment_time)
 */
[[nodiscard]] inline float normalizeSampleTimeValueV2(
        AnalogTimeSeries::TimeValuePoint const & sample,
        NormalizeTimeParamsV2 const & params) {
    return static_cast<float>(sample.time().getValue() - params.alignment_time.getValue());
}

/**
 * @brief Normalize every event in a DigitalEventSeries into relative ClockTicks.
 *
 * Container signature: DigitalEventSeries -> DigitalEventSeries.
 * The output is backed by relative ClockTicks storage and preserves event EntityIds.
 *
 * @param input Input event series whose view() exposes ClockTicksWithId values
 * @param params Parameters containing the alignment time to subtract
 * @param ctx Compute context for cancellation
 * @return Relative-time DigitalEventSeries with no TimeFrame
 */
[[nodiscard]] inline std::shared_ptr<DigitalEventSeries> normalizeDigitalEventSeriesRelative(
        DigitalEventSeries const & input,
        NormalizeTimeParamsV2 const & params,
        ComputeContext const & ctx) {
    if (!input.storesRelativeTimes()) {
        if (input.size() == 0U) {
            return DigitalEventSeries::createFromRelativeClockTicks({}, {});
        }
        if (input.getTimeFrame() == nullptr) {
            return nullptr;
        }
    }

    std::vector<ClockTicks> events;
    std::vector<EntityId> entity_ids;
    events.reserve(input.size());
    entity_ids.reserve(input.size());

    for (auto const & event: input.view()) {
        if (ctx.shouldCancel()) {
            break;
        }
        events.emplace_back(event.time().getValue() - params.alignment_time.getValue());
        entity_ids.push_back(event.id());
    }

    return DigitalEventSeries::createFromRelativeClockTicks(std::move(events), std::move(entity_ids));
}

/**
 * @brief Shift every event in a DigitalEventSeries by a fixed clock-tick offset.
 *
 * Container signature: DigitalEventSeries -> DigitalEventSeries.
 * For relative-time series, offsets are added directly in relative `ClockTicks` storage.
 * For absolute-time series, each event is shifted in physical `ClockTicks` and mapped back
 * to `TimeFrameIndex` via the input series' `TimeFrame::getIndexAtTime()` so stored indices
 * remain valid on non-unit-stride clocks.
 */
[[nodiscard]] inline std::shared_ptr<DigitalEventSeries> shiftDigitalEventSeries(
        DigitalEventSeries const & input,
        ShiftDigitalEventSeriesParams const & params,
        ComputeContext const & ctx) {
    if (!input.storesRelativeTimes()) {
        if (input.size() == 0U) {
            auto empty = std::make_shared<DigitalEventSeries>();
            if (auto const tf = input.getTimeFrame()) {
                empty->setTimeFrame(tf);
            }
            if (ctx.output_mapping != nullptr) {
                *ctx.output_mapping =
                        Neuralyzer::Entity::Lineage::AffineBijection1To1{.element_count = 0U};
            }
            return empty;
        }
        if (input.getTimeFrame() == nullptr) {
            return nullptr;
        }
    }

    std::vector<ClockTicks> shifted_events;
    std::vector<EntityId> entity_ids;
    shifted_events.reserve(input.size());
    entity_ids.reserve(input.size());

    for (auto const & event: input.view()) {
        if (ctx.shouldCancel()) {
            break;
        }
        shifted_events.emplace_back(event.time().getValue() + params.offset);
        entity_ids.push_back(event.id());
    }

    if (input.storesRelativeTimes()) {
        auto result = DigitalEventSeries::createFromRelativeClockTicks(
                std::move(shifted_events), std::move(entity_ids));
        if (ctx.output_mapping != nullptr && result != nullptr) {
            *ctx.output_mapping =
                    Neuralyzer::Entity::Lineage::AffineBijection1To1{.element_count = result->size()};
        }
        return result;
    }

    auto const time_frame = input.getTimeFrame();
    std::vector<TimeFrameIndex> shifted_indices;
    shifted_indices.reserve(shifted_events.size());
    if (time_frame && time_frame->getTotalFrameCount() > 0) {
        for (auto const & shifted_event: shifted_events) {
            shifted_indices.push_back(time_frame->getIndexAtTime(shifted_event));
        }
    } else {
        for (auto const & shifted_event: shifted_events) {
            shifted_indices.emplace_back(shifted_event.getValue());
        }
    }

    std::vector<TimeFrameIndex> raw_indices;
    if (ctx.output_mapping != nullptr) {
        raw_indices = shifted_indices;
    }
    auto result = std::make_shared<DigitalEventSeries>(std::move(shifted_indices));
    if (time_frame) {
        result->setTimeFrame(time_frame);
    }
    if (ctx.output_mapping != nullptr) {
        std::size_t const src_count = raw_indices.size();
        std::size_t const dst_count = result->size();
        bool strictly_increasing = (src_count == dst_count);
        if (strictly_increasing) {
            for (std::size_t i = 1U; i < src_count; ++i) {
                if (raw_indices[i] <= raw_indices[i - 1U]) {
                    strictly_increasing = false;
                    break;
                }
            }
        }
        if (strictly_increasing) {
            *ctx.output_mapping =
                    Neuralyzer::Entity::Lineage::AffineBijection1To1{.element_count = dst_count};
        } else {
            std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
            dst_src_pairs.reserve(src_count);
            for (std::size_t src_idx = 0U; src_idx < src_count; ++src_idx) {
                TimeFrameIndex const target = raw_indices[src_idx];
                std::size_t lo = 0U;
                std::size_t hi = dst_count;
                while (lo < hi) {
                    std::size_t const mid = lo + (hi - lo) / 2U;
                    if (result->getStoredEvent(mid) < target) {
                        lo = mid + 1U;
                    } else {
                        hi = mid;
                    }
                }
                if (lo < dst_count && result->getStoredEvent(lo) == target) {
                    dst_src_pairs.emplace_back(lo, src_idx);
                }
            }
            *ctx.output_mapping =
                    Neuralyzer::Entity::Lineage::PiecewiseRunMap::fromIndexPairs(dst_src_pairs);
        }
    }
    return result;
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_NORMALIZE_TIME_HPP

#ifndef NEURALYZER_V2_NORMALIZE_TIME_HPP
#define NEURALYZER_V2_NORMALIZE_TIME_HPP

/**
 * @file NormalizeTime.hpp
 * @brief Temporal normalization and clock-tick shifting container transforms for event time series
 *
 * Provides container-level event transforms that materialize relative `ClockTicks` series
 * (`normalizeDigitalEventSeriesRelative`) or shift event timestamps by a constant `ClockTicks`
 * offset (`shiftDigitalEventSeries`) while preserving valid `TimeFrameIndex` storage and exact
 * flat-index provenance when quantization merges events.
 *
 * @note Operates purely on series containers, `TimeFrame` clocks, and `ComputeContext`; does not
 *       own trial-gathering orchestration or host workspace registries.
 */

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicksReflector.hpp"
#include "core/ComputeContext.hpp"

#include <memory>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Parameters for time normalization using `PipelineValueStore` parameter bindings.
 *
 * `alignment_time` is a regular `ClockTicks` field serializable via reflect-cpp and bindable
 * from a `PipelineValueStore` entry (for example an `"alignment_time"` key).
 */
struct NormalizeTimeParamsV2 {
    /// Alignment time (t=0 reference point) - populated via binding or explicit parameter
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
// Internal Provenance Helpers
// ============================================================================

namespace detail {

/**
 * @brief Build exact flat-index provenance mapping from unsorted/possibly-duplicated @p raw_keys
 *        to sorted deduplicated output keys accessed via @p dst_key_at.
 *
 * Emits an $O(1)$ `AffineBijection1To1` when @p raw_keys are strictly increasing and preserve
 * count, or a `PiecewiseRunMap` recording every `(dst_idx, src_idx)` pair when sorting or
 * deduplication reorders or merges events.
 */
template<typename KeyT, typename DstKeyAtFn>
[[nodiscard]] inline Neuralyzer::Entity::Lineage::MappingDescriptor
buildSortedUniqueEventOutputMapping(
        std::vector<KeyT> const & raw_keys,
        std::size_t const dst_count,
        DstKeyAtFn && dst_key_at) {
    std::size_t const src_count = raw_keys.size();
    bool strictly_increasing = (src_count == dst_count);
    if (strictly_increasing) {
        for (std::size_t i = 1U; i < src_count; ++i) {
            if (raw_keys[i] <= raw_keys[i - 1U]) {
                strictly_increasing = false;
                break;
            }
        }
    }
    if (strictly_increasing) {
        return Neuralyzer::Entity::Lineage::AffineBijection1To1{.element_count = dst_count};
    }
    std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
    dst_src_pairs.reserve(src_count);
    for (std::size_t src_idx = 0U; src_idx < src_count; ++src_idx) {
        KeyT const target = raw_keys[src_idx];
        std::size_t lo = 0U;
        std::size_t hi = dst_count;
        while (lo < hi) {
            std::size_t const mid = lo + (hi - lo) / 2U;
            if (dst_key_at(mid) < target) {
                lo = mid + 1U;
            } else {
                hi = mid;
            }
        }
        if (lo < dst_count && dst_key_at(lo) == target) {
            dst_src_pairs.emplace_back(lo, src_idx);
        }
    }
    return Neuralyzer::Entity::Lineage::PiecewiseRunMap::fromIndexPairs(dst_src_pairs);
}

}// namespace detail

// ============================================================================
// Container Transform Functions
// ============================================================================

/**
 * @brief Normalize every event in a DigitalEventSeries into relative ClockTicks.
 *
 * Container signature: DigitalEventSeries -> DigitalEventSeries.
 * The output is backed by relative ClockTicks storage and preserves event EntityIds.
 * When `ctx.output_mapping != nullptr`, emits `AffineBijection1To1` if events remain strictly
 * ordered without deduplication, or `PiecewiseRunMap` mapping each output slot to all
 * contributing source indices when sorting/deduplication reorders or merges events.
 *
 * @param input Input event series whose view() exposes ClockTicksWithId values
 * @param params Parameters containing the alignment time to subtract
 * @param ctx Compute context for cancellation and optional output provenance mapping
 * @return Relative-time DigitalEventSeries with no TimeFrame
 */
[[nodiscard]] inline std::shared_ptr<DigitalEventSeries> normalizeDigitalEventSeriesRelative(
        DigitalEventSeries const & input,
        NormalizeTimeParamsV2 const & params,
        ComputeContext const & ctx) {
    if (!input.storesRelativeTimes()) {
        if (input.size() == 0U) {
            if (ctx.output_mapping != nullptr) {
                *ctx.output_mapping =
                        Neuralyzer::Entity::Lineage::AffineBijection1To1{.element_count = 0U};
            }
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

    std::vector<ClockTicks> raw_events;
    if (ctx.output_mapping != nullptr) {
        raw_events = events;
    }

    auto result = DigitalEventSeries::createFromRelativeClockTicks(
            std::move(events), std::move(entity_ids));
    if (ctx.output_mapping != nullptr && result != nullptr) {
        *ctx.output_mapping = detail::buildSortedUniqueEventOutputMapping(
                raw_events, result->size(), [&result](std::size_t const idx) {
                    return result->getStoredRelativeEvent(idx);
                });
    }
    return result;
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
        std::vector<ClockTicks> raw_shifted;
        if (ctx.output_mapping != nullptr) {
            raw_shifted = shifted_events;
        }
        auto result = DigitalEventSeries::createFromRelativeClockTicks(
                std::move(shifted_events), std::move(entity_ids));
        if (ctx.output_mapping != nullptr && result != nullptr) {
            *ctx.output_mapping = detail::buildSortedUniqueEventOutputMapping(
                    raw_shifted, result->size(), [&result](std::size_t const idx) {
                        return result->getStoredRelativeEvent(idx);
                    });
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
        *ctx.output_mapping = detail::buildSortedUniqueEventOutputMapping(
                raw_indices, result->size(), [&result](std::size_t const idx) {
                    return result->getStoredEvent(idx);
                });
    }
    return result;
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_NORMALIZE_TIME_HPP

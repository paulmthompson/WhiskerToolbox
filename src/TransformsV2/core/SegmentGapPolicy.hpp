/**
 * @file SegmentGapPolicy.hpp
 * @brief Shared parameter types for physical `ClockTicks` gap splitting and finite-difference scaling
 *
 * Provides `SegmentGapPolicy`, `ShortChunkPolicy`, and `DerivativeScaling` as reusable reflectable
 * parameter sub-structs for temporal container transforms. Centralizing these types guarantees a
 * uniform JSON schema, uniform `ParameterSchema` UI hints, and a single conversion path into
 * Tier-0 `Neuralyzer::Time::ClockTicksGapSpec` across all gap-aware transforms.
 *
 * @note Pure parameter definitions and schema annotators; gap partitioning lives in Tier-0
 *       `TimeFrame/TemporalGapSegmentation.hpp` and chunk execution lives in
 *       `TransformsV2/detail/SegmentedExecution.hpp`.
 */
#ifndef NEURALYZER_V2_SEGMENT_GAP_POLICY_HPP
#define NEURALYZER_V2_SEGMENT_GAP_POLICY_HPP

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TemporalGapSegmentation.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Policy for contiguous segments shorter than an algorithm's minimum required length.
 */
enum class ShortChunkPolicy {
    DropChunk,///< Omit samples belonging to segments shorter than the minimum required length
    FillNaN,  ///< Preserve timestamps and fill short-segment output samples with quiet_NaN()
    FillZero  ///< Preserve timestamps and fill short-segment output samples with 0.0f
};

/**
 * @brief Denominator scaling convention for finite-difference derivatives within a contiguous segment.
 */
enum class DerivativeScaling {
    PerClockTick,///< Exact physical rate: (x[b] - x[a]) / (T(b) - T(a)) in ClockTicks (NaN if dt == 0)
    PerSample    ///< Discrete index-step difference (e.g. (x[i+w] - x[i-w]) / (2 * w))
};

/**
 * @brief Reusable reflectable parameter block governing physical `ClockTicks` gap splitting.
 */
struct SegmentGapPolicy {
    /// Split execution at physical `ClockTicks` gaps rather than bridging across dropouts/pauses.
    bool respect_gaps = true;

    /// Explicit maximum allowed step in `ClockTicks` between adjacent samples (`std::nullopt` = auto cadence).
    std::optional<std::int64_t> max_gap_ticks = std::nullopt;

    /// Multiplier over `TimeFrame::stepSummary().nominal_step_ticks` when `max_gap_ticks` is unset.
    double cadence_multiplier = 1.5;

    /// Handling for contiguous chunks shorter than an algorithm's minimum required sample length.
    ShortChunkPolicy short_chunk_policy = ShortChunkPolicy::FillNaN;

    /**
     * @brief Convert this parameter block to a Tier-0 `ClockTicksGapSpec`.
     */
    [[nodiscard]] Neuralyzer::Time::ClockTicksGapSpec toGapSpec() const noexcept {
        Neuralyzer::Time::ClockTicksGapSpec spec;
        spec.ignore_gaps = !respect_gaps;
        if (max_gap_ticks.has_value()) {
            spec.max_step_ticks = ClockTicks{std::max<std::int64_t>(0, *max_gap_ticks)};
        }
        spec.cadence_multiplier = cadence_multiplier;
        return spec;
    }

    [[nodiscard]] bool operator==(SegmentGapPolicy const &) const noexcept = default;
};

/**
 * @brief Annotate an embedded `SegmentGapPolicy` field (and its nested sub-schema) in @p schema.
 */
void annotateSegmentGapPolicySchema(
        ParameterSchema & schema,
        std::string const & field_name = "gap_policy");

/**
 * @brief Annotate a `DerivativeScaling` field in @p schema.
 */
void annotateDerivativeScalingSchema(
        ParameterSchema & schema,
        std::string const & field_name = "scaling");

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_SEGMENT_GAP_POLICY_HPP

/**
 * @file ImputeShortGapsCoupling.hpp
 * @brief Shared `CouplingStencil` extractor for `ImputeShortGaps` and `TensorImputeShortGaps`
 *
 * Both `AnalogTimeSeries` and `TensorData` temporal gap-imputation transforms share
 * `ImputeShortGapsParams` and identical temporal interpolation neighborhoods (`ZeroOrderHold`,
 * `Linear`, `Nearest`, `CubicSpline`). Factoring their stencil calculation into a registration-only
 * helper lets analog and tensor registration shards compile independently without duplicating logic.
 *
 * @note Internal to `TransformsV2` registration translation units; not part of any public API.
 */
#ifndef NEURALYZER_V2_IMPUTE_SHORT_GAPS_COUPLING_HPP
#define NEURALYZER_V2_IMPUTE_SHORT_GAPS_COUPLING_HPP

#include "Entity/Lineage/CouplingStencil.hpp"
#include "algorithms/ImputeShortGaps/ImputeShortGaps.hpp"

#include <cstdint>
#include <limits>

namespace Neuralyzer::Transforms::V2::Examples {

[[nodiscard]] inline Entity::Lineage::CouplingStencil imputeShortGapsStencil(
        ImputeShortGapsParams const & p) noexcept {
    using Entity::Lineage::WindowStencil;

    bool const in_ticks = (p.max_bridge_ticks.value() > 0);
    std::int64_t const base = in_ticks ? p.max_bridge_ticks.value() : 2;
    switch (p.method) {
        case TemporalImputationMethod::ZeroOrderHold:
            return WindowStencil{
                    .past_extent = base,
                    .future_extent = 0,
                    .in_clock_ticks = in_ticks,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        case TemporalImputationMethod::CubicSpline: {
            constexpr std::int64_t kHalfMax = std::numeric_limits<std::int64_t>::max() / 2;
            std::int64_t const ext =
                    (base > kHalfMax) ? std::numeric_limits<std::int64_t>::max() : (base * 2);
            return WindowStencil{
                    .past_extent = ext,
                    .future_extent = ext,
                    .in_clock_ticks = in_ticks,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        }
        case TemporalImputationMethod::Linear:
        case TemporalImputationMethod::Nearest:
        default:
            return WindowStencil{
                    .past_extent = base,
                    .future_extent = base,
                    .in_clock_ticks = in_ticks,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
    }
}

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_IMPUTE_SHORT_GAPS_COUPLING_HPP

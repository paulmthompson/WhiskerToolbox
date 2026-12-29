/**
 * @file TransformCouplingCatalog.cpp
 * @brief Built-in TransformsV2 temporal CouplingStencil extractors and thread-safe catalog lookup.
 */
#include "TransformsV2/core/TransformCouplingCatalog.hpp"

#include "TimeFrame/ClockTicksReflector.hpp"
#include "TimeFrame/TimeFrameIndexReflector.hpp"
#include "TransformsV2/algorithms/AnalogDifference/AnalogDifference.hpp"
#include "TransformsV2/algorithms/AnalogEventThreshold/AnalogEventThreshold.hpp"
#include "TransformsV2/algorithms/AnalogIntervalThreshold/AnalogIntervalThreshold.hpp"
#include "TransformsV2/algorithms/EventToInterval/EventToInterval.hpp"
#include "TransformsV2/algorithms/ImputeShortGaps/ImputeShortGaps.hpp"
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"
#include "TransformsV2/algorithms/SincInterpolation/SincInterpolation.hpp"
#include "TransformsV2/algorithms/SpikeWaveformExtraction/SpikeWaveformExtraction.hpp"
#include "TransformsV2/algorithms/Temporal/NormalizeTime.hpp"
#include "TransformsV2/algorithms/TensorCentralDifference/TensorCentralDifference.hpp"
#include "TransformsV2/algorithms/TensorPCA/TensorPCA.hpp"
#include "TransformsV2/algorithms/TensorRobustPCA/TensorRobustPCA.hpp"
#include "TransformsV2/algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::GlobalMomentCoupling;
using Entity::Lineage::IntervalWindowCoupling;
using Entity::Lineage::PointwiseCoupling;
using Entity::Lineage::WindowStencil;

template<typename ParamsT>
[[nodiscard]] ParamsT parseOrDefault(std::string_view const params_json) {
    if (params_json.empty() || params_json == "{}") {
        return ParamsT{};
    }
    auto parsed = rfl::json::read<ParamsT, rfl::DefaultIfMissing>(std::string{params_json});
    if (parsed) {
        return std::move(parsed.value());
    }
    return ParamsT{};
}

[[nodiscard]] std::uint16_t clampDofs(std::size_t const n) noexcept {
    if (n == 0U) {
        return 1U;
    }
    return static_cast<std::uint16_t>(
            std::min<std::size_t>(n, std::numeric_limits<std::uint16_t>::max()));
}

[[nodiscard]] std::int64_t clampMulNonNegInt64(
        std::int64_t const non_neg_a,
        std::int64_t const non_neg_b) noexcept {
    if (non_neg_a <= 0 || non_neg_b <= 0) {
        return 0;
    }
    if (non_neg_a > std::numeric_limits<std::int64_t>::max() / non_neg_b) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return non_neg_a * non_neg_b;
}

[[nodiscard]] CouplingStencil buildSegmentedWindowStencil(
        std::int64_t const past_samples,
        std::int64_t const future_samples,
        SegmentGapPolicy const & gap_policy,
        double const noise_variance_gain) noexcept {
    if (past_samples <= 0 && future_samples <= 0) {
        return PointwiseCoupling{};
    }
    if (!gap_policy.respect_gaps) {
        return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 1U};
    }
    if (gap_policy.max_gap_ticks.has_value()) {
        std::int64_t const max_step = std::max<std::int64_t>(0, *gap_policy.max_gap_ticks);
        return WindowStencil{
                .past_extent = clampMulNonNegInt64(past_samples, max_step),
                .future_extent = clampMulNonNegInt64(future_samples, max_step),
                .in_clock_ticks = true,
                .noise_variance_gain = noise_variance_gain,
                .second_moment_h2 = 0.0};
    }
    double const clamped_mult = std::clamp(
            std::isfinite(gap_policy.cadence_multiplier) ? gap_policy.cadence_multiplier : 1.0,
            1.0,
            1e9);
    auto const max_frames_per_step = static_cast<std::int64_t>(std::floor(clamped_mult));
    return WindowStencil{
            .past_extent = clampMulNonNegInt64(past_samples, max_frames_per_step),
            .future_extent = clampMulNonNegInt64(future_samples, max_frames_per_step),
            .in_clock_ticks = false,
            .noise_variance_gain = noise_variance_gain,
            .second_moment_h2 = 0.0};
}

}// namespace

TransformCouplingCatalog & TransformCouplingCatalog::instance() {
    static TransformCouplingCatalog catalog;
    return catalog;
}

TransformCouplingCatalog::TransformCouplingCatalog() {
    _registerBuiltInExtractors();
}

void TransformCouplingCatalog::registerExtractor(
        std::string transform_name,
        StencilExtractorFn extractor) {
    if (transform_name.empty() || !extractor) {
        return;
    }
    std::scoped_lock const lock(_mutex);
    _extractors.insert_or_assign(std::move(transform_name), std::move(extractor));
}

bool TransformCouplingCatalog::hasExtractor(std::string_view const transform_name) const {
    std::scoped_lock const lock(_mutex);
    return _extractors.contains(transform_name);
}

CouplingStencil TransformCouplingCatalog::resolveStencil(
        std::string_view const transform_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string_view const params_json) const {
    StencilExtractorFn extractor;
    {
        std::scoped_lock const lock(_mutex);
        auto const it = _extractors.find(transform_name);
        if (it == _extractors.end()) {
            return PointwiseCoupling{};
        }
        extractor = it->second;
    }
    return extractor(params_json);
}

void TransformCouplingCatalog::_registerBuiltInExtractors() {
    // 1. Finite differences & neighbor lag/lead windows
    _extractors.emplace("AnalogDifference", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::AnalogDifferenceParams>(json);
        auto const w = static_cast<std::int64_t>(std::max(1, p.window.value()));
        switch (p.method) {
            case Examples::DifferenceMethod::Backward:
                return buildSegmentedWindowStencil(w, 0, p.gap_policy, 2.0);
            case Examples::DifferenceMethod::Forward:
                return buildSegmentedWindowStencil(0, w, p.gap_policy, 2.0);
            case Examples::DifferenceMethod::Central:
            default: {
                double const wd = static_cast<double>(w);
                return buildSegmentedWindowStencil(w, w, p.gap_policy, 1.0 / (2.0 * wd * wd));
            }
        }
    });

    _extractors.emplace(
            "TensorCentralDifference",
            [](std::string_view const json) -> CouplingStencil {
                auto const p = parseOrDefault<Examples::TensorCentralDifferenceParams>(json);
                return buildSegmentedWindowStencil(1, 1, p.gap_policy, 0.5);
            });

    _extractors.emplace(
            "TensorTemporalNeighbors",
            [](std::string_view const json) -> CouplingStencil {
                auto const p = parseOrDefault<Examples::TensorTemporalNeighborParams>(json);
                auto const past = static_cast<std::int64_t>(std::max(0, p.lag_range));
                auto const future = static_cast<std::int64_t>(std::max(0, p.lead_range));
                return buildSegmentedWindowStencil(past, future, p.gap_policy, 1.0);
            });

    // 2. Band-limited sinc resampling, temporal imputation, & refractory/duration threshold detectors
    auto const impute_extractor = [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::ImputeShortGapsParams>(json);
        bool const in_ticks = (p.max_bridge_ticks.value() > 0);
        std::int64_t const base = in_ticks ? p.max_bridge_ticks.value() : 2;
        switch (p.method) {
            case Examples::TemporalImputationMethod::ZeroOrderHold:
                return WindowStencil{
                        .past_extent = base,
                        .future_extent = 0,
                        .in_clock_ticks = in_ticks,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            case Examples::TemporalImputationMethod::CubicSpline: {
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
            case Examples::TemporalImputationMethod::Linear:
            case Examples::TemporalImputationMethod::Nearest:
            default:
                return WindowStencil{
                        .past_extent = base,
                        .future_extent = base,
                        .in_clock_ticks = in_ticks,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
        }
    };
    _extractors.emplace("ImputeShortGaps", impute_extractor);
    _extractors.emplace("TensorImputeShortGaps", impute_extractor);

    _extractors.emplace("SincInterpolation", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::SincInterpolationParams>(json);
        if (p.upsampling_factor <= 1) {
            return PointwiseCoupling{};
        }
        auto const half_w = static_cast<std::int64_t>(std::max(1, p.kernel_half_width));
        return buildSegmentedWindowStencil(half_w, half_w, p.gap_policy, 1.0);
    });

    _extractors.emplace("AnalogEventThreshold", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::AnalogEventThresholdParams>(json);
        float const lockout = std::max(0.0f, p.lockout_time.value());
        if (!(lockout > 0.0f) || !std::isfinite(lockout)) {
            return PointwiseCoupling{};
        }
        // Greedy refractory lockout can cascade arbitrarily far forward along the series.
        return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 1U};
    });

    _extractors.emplace(
            "AnalogIntervalThreshold",
            [](std::string_view const /*json*/) -> CouplingStencil {
                // Contiguous threshold-run merging/splitting and lockout/duration rules couple
                // interval boundaries across arbitrarily long runs.
                return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 1U};
            });

    // 3. Peri-event expansion, snippet extraction, & interval reductions
    _extractors.emplace("EventToInterval", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::EventToIntervalParams>(json);
        std::int64_t const pre = std::max<std::int64_t>(0, p.pre_expansion.getValue());
        std::int64_t const post = std::max<std::int64_t>(0, p.post_expansion.getValue());
        if (pre == 0 && post == 0) {
            return PointwiseCoupling{};
        }
        return WindowStencil{
                .past_extent = pre,
                .future_extent = post,
                .in_clock_ticks = false,
                .noise_variance_gain = 1.0,
                .second_moment_h2 = 0.0};
    });

    _extractors.emplace(
            "SpikeWaveformExtraction",
            [](std::string_view const json) -> CouplingStencil {
                auto const p = parseOrDefault<SpikeWaveformExtractionParams>(json);
                double const fs = static_cast<double>(p.sampling_rate_hz.value());
                double const search_pad_ms =
                        (p.alignment_mode == WaveformAlignmentMode::OriginalEventTime)
                                ? 0.0
                                : static_cast<double>(p.search_window_ms.value());
                double const pre_ms = static_cast<double>(p.pre_window_ms.value()) + search_pad_ms;
                double const post_ms =
                        static_cast<double>(p.post_window_ms.value()) + search_pad_ms;
                auto const pre_samples =
                        static_cast<std::int64_t>(std::ceil((pre_ms * fs) / 1000.0));
                auto const post_samples =
                        static_cast<std::int64_t>(std::ceil((post_ms * fs) / 1000.0));
                return WindowStencil{
                        .past_extent = std::max<std::int64_t>(1, pre_samples),
                        .future_extent = std::max<std::int64_t>(1, post_samples),
                        .in_clock_ticks = false,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            });

    auto const zero_interval_gather = [](std::string_view const /*json*/) -> CouplingStencil {
        return IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{0},
                .post_offset_ticks = ClockTicks{0}};
    };
    _extractors.emplace("AnalogIntervalReduction", zero_interval_gather);
    _extractors.emplace("EventIntervalReduction", zero_interval_gather);
    _extractors.emplace("IntervalOverlapReduction", zero_interval_gather);
    _extractors.emplace("AnalogIntervalPeak", zero_interval_gather);

    // 4. Whole-container / global-moment transforms
    _extractors.emplace("ZScoreNormalizeV2", [](std::string_view const /*json*/) -> CouplingStencil {
        return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 2U};
    });

    _extractors.emplace("TensorPCA", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::TensorPCAParams>(json);
        return GlobalMomentCoupling{
                .couples_all_times = true,
                .estimated_dofs = clampDofs(p.n_components)};
    });

    _extractors.emplace("TensorRobustPCA", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<Examples::TensorRobustPCAParams>(json);
        return GlobalMomentCoupling{
                .couples_all_times = true,
                .estimated_dofs = clampDofs(p.n_components)};
    });

    auto const global_single_dof = [](std::string_view const /*json*/) -> CouplingStencil {
        return GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 1U};
    };
    _extractors.emplace("TensorICA", global_single_dof);
    _extractors.emplace("TensorWhitening", global_single_dof);
    _extractors.emplace("TensorTSNE", global_single_dof);
    _extractors.emplace("AnalogHilbertPhase", global_single_dof);
    _extractors.emplace("SwindaleEventDetection", global_single_dof);
    _extractors.emplace("PruneOverlappingIntervals", global_single_dof);

    // 5. Constant temporal shifts & alignment normalization (in ClockTicks)
    _extractors.emplace("ShiftDigitalEventSeries", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<ShiftDigitalEventSeriesParams>(json);
        if (p.offset == 0) {
            return PointwiseCoupling{};
        }
        if (p.offset > 0) {
            return WindowStencil{
                    .past_extent = p.offset,
                    .future_extent = 0,
                    .in_clock_ticks = true,
                    .noise_variance_gain = 1.0,
                    .second_moment_h2 = 0.0};
        }
        auto const mag = (p.offset == std::numeric_limits<std::int64_t>::min())
                                 ? std::numeric_limits<std::int64_t>::max()
                                 : -p.offset;
        return WindowStencil{
                .past_extent = 0,
                .future_extent = mag,
                .in_clock_ticks = true,
                .noise_variance_gain = 1.0,
                .second_moment_h2 = 0.0};
    });

    _extractors.emplace(
            "NormalizeDigitalEventSeriesRelative",
            [](std::string_view const json) -> CouplingStencil {
                auto const p = parseOrDefault<NormalizeTimeParamsV2>(json);
                std::int64_t const align = p.alignment_time.getValue();
                if (align == 0) {
                    return PointwiseCoupling{};
                }
                if (align > 0) {
                    return WindowStencil{
                            .past_extent = 0,
                            .future_extent = align,
                            .in_clock_ticks = true,
                            .noise_variance_gain = 1.0,
                            .second_moment_h2 = 0.0};
                }
                auto const mag = (align == std::numeric_limits<std::int64_t>::min())
                                         ? std::numeric_limits<std::int64_t>::max()
                                         : -align;
                return WindowStencil{
                        .past_extent = mag,
                        .future_extent = 0,
                        .in_clock_ticks = true,
                        .noise_variance_gain = 1.0,
                        .second_moment_h2 = 0.0};
            });

    _extractors.emplace("IntervalToTick", [](std::string_view const json) -> CouplingStencil {
        auto const p = parseOrDefault<IntervalToTickParams>(json);
        std::int64_t const off = p.offset.getValue();
        std::int64_t const pre =
                (off < 0)
                        ? ((off == std::numeric_limits<std::int64_t>::min())
                                   ? std::numeric_limits<std::int64_t>::max()
                                   : -off)
                        : 0;
        std::int64_t const post = (off > 0) ? off : 0;
        return IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{pre},
                .post_offset_ticks = ClockTicks{post}};
    });
}

}// namespace Neuralyzer::Transforms::V2

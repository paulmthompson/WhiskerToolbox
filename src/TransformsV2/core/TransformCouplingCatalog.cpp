/**
 * @file TransformCouplingCatalog.cpp
 * @brief Thread-safe `TransformCouplingCatalog` lookup and shared segmented-window stencil helpers.
 */
#include "TransformsV2/core/TransformCouplingCatalog.hpp"

#include "TransformsV2/core/SegmentGapPolicy.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::GlobalMomentCoupling;
using Entity::Lineage::PointwiseCoupling;
using Entity::Lineage::WindowStencil;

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

}// namespace

std::uint16_t clampCouplingDofs(std::size_t const n) noexcept {
    if (n == 0U) {
        return 1U;
    }
    return static_cast<std::uint16_t>(
            std::min<std::size_t>(n, std::numeric_limits<std::uint16_t>::max()));
}

CouplingStencil buildSegmentedWindowStencil(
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

TransformCouplingCatalog & TransformCouplingCatalog::instance() {
    static TransformCouplingCatalog catalog;
    return catalog;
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

}// namespace Neuralyzer::Transforms::V2

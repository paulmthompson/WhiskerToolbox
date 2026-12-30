/**
 * @file CouplingStencil.cpp
 * @brief Implementation of temporal CouplingStencil moments and cross-clock ClockTicksWindow dilation.
 */
#include "Entity/Lineage/CouplingStencil.hpp"

#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <ranges>
#include <vector>

namespace Neuralyzer::Entity::Lineage {

namespace {

[[nodiscard]] std::int64_t clampAddInt64(std::int64_t const a, std::int64_t const b) noexcept {
    if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return a + b;
}

[[nodiscard]] std::int64_t clampSubInt64(std::int64_t const a, std::int64_t const b) noexcept {
    if (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) {
        return std::numeric_limits<std::int64_t>::min();
    }
    if (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return a - b;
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

[[nodiscard]] ClockTicksWindow normalizeOrderedWindow(ClockTicksWindow w) noexcept {
    if (w.start > w.end) {
        std::swap(w.start, w.end);
    }
    return w;
}

/**
 * @brief Find the largest frame index `i` in `[0, N - 1]` with `clock.getTimeAtIndex(i) <= t`
 *        (`0` if `t <= t_0`).
 */
[[nodiscard]] std::int64_t findFloorFrameIndex(TimeFrame const & clock, ClockTicks const t) noexcept {
    int const total = clock.getTotalFrameCount();
    TimeFrameIndex const lb = clock.getIndexAtTime(t, /*preceding=*/false);
    std::int64_t idx = std::clamp<std::int64_t>(
            lb.getValue(), 0, static_cast<std::int64_t>(total - 1));
    if (idx > 0 && clock.getTimeAtIndex(TimeFrameIndex{idx}) > t) {
        --idx;
    }
    return idx;
}

/**
 * @brief Find the smallest frame index `i` in `[0, N - 1]` with `clock.getTimeAtIndex(i) >= t`
 *        (`N - 1` if `t >= t_{N - 1}`).
 */
[[nodiscard]] std::int64_t findCeilFrameIndex(TimeFrame const & clock, ClockTicks const t) noexcept {
    int const total = clock.getTotalFrameCount();
    TimeFrameIndex const lb = clock.getIndexAtTime(t, /*preceding=*/false);
    return std::clamp<std::int64_t>(
            lb.getValue(), 0, static_cast<std::int64_t>(total - 1));
}

/**
 * @brief Evaluate `clock` at virtual frame index `virtual_idx` without calling out-of-range
 *        `TimeFrame::getTimeAtIndex`, extrapolating linearly with local boundary tick step when
 *        `virtual_idx < 0` or `virtual_idx >= N`.
 */
[[nodiscard]] ClockTicks evaluateClockAtVirtualFrame(
        TimeFrame const & clock,
        std::int64_t const virtual_idx) noexcept {
    auto const total = static_cast<std::int64_t>(clock.getTotalFrameCount());
    if (virtual_idx >= 0 && virtual_idx < total) {
        return clock.getTimeAtIndex(TimeFrameIndex{virtual_idx});
    }

    if (virtual_idx < 0) {
        ClockTicks const t0 = clock.getTimeAtIndex(TimeFrameIndex{0});
        std::int64_t step0 = 1;
        if (total >= 2) {
            ClockTicks const t1 = clock.getTimeAtIndex(TimeFrameIndex{1});
            step0 = std::max<std::int64_t>(1, t1 - t0);
        }
        std::int64_t const deficit = clampSubInt64(0, virtual_idx);
        std::int64_t const delta_ticks = clampMulNonNegInt64(deficit, step0);
        return ClockTicks{clampSubInt64(t0.getValue(), delta_ticks)};
    }

    ClockTicks const t_last = clock.getTimeAtIndex(TimeFrameIndex{total - 1});
    std::int64_t step_end = 1;
    if (total >= 2) {
        ClockTicks const t_prev = clock.getTimeAtIndex(TimeFrameIndex{total - 2});
        step_end = std::max<std::int64_t>(1, t_last - t_prev);
    }
    std::int64_t const excess = clampSubInt64(virtual_idx, total - 1);
    std::int64_t const delta_ticks = clampMulNonNegInt64(excess, step_end);
    return ClockTicks{clampAddInt64(t_last.getValue(), delta_ticks)};
}

/**
 * @brief Expand `[w.start, w.end]` leftward by `left_extent` and rightward by `right_extent`.
 */
[[nodiscard]] ClockTicksWindow asymmetricExpand(
        ClockTicksWindow w,
        std::int64_t const raw_left_extent,
        std::int64_t const raw_right_extent,
        bool const in_clock_ticks,
        TimeFrame const * clock) noexcept {
    w = normalizeOrderedWindow(w);
    std::int64_t const left_ext = std::max<std::int64_t>(0, raw_left_extent);
    std::int64_t const right_ext = std::max<std::int64_t>(0, raw_right_extent);
    if (left_ext == 0 && right_ext == 0) {
        return w;
    }

    if (in_clock_ticks || clock == nullptr || clock->getTotalFrameCount() <= 0) {
        w.start = ClockTicks{clampSubInt64(w.start.getValue(), left_ext)};
        w.end = ClockTicks{clampAddInt64(w.end.getValue(), right_ext)};
        return w;
    }

    auto const total = static_cast<std::int64_t>(clock->getTotalFrameCount());
    ClockTicks const clock_first = clock->getTimeAtIndex(TimeFrameIndex{0});
    ClockTicks const clock_last = clock->getTimeAtIndex(TimeFrameIndex{total - 1});

    if (left_ext > 0) {
        ClockTicks candidate_start = w.start;
        if (w.start > clock_last) {
            std::int64_t step_end = 1;
            if (total >= 2) {
                step_end = std::max<std::int64_t>(
                        1, clock_last - clock->getTimeAtIndex(TimeFrameIndex{total - 2}));
            }
            candidate_start = ClockTicks{
                    clampSubInt64(w.start.getValue(), clampMulNonNegInt64(left_ext, step_end))};
        } else if (w.start < clock_first) {
            std::int64_t step0 = 1;
            if (total >= 2) {
                step0 = std::max<std::int64_t>(
                        1, clock->getTimeAtIndex(TimeFrameIndex{1}) - clock_first);
            }
            candidate_start = ClockTicks{
                    clampSubInt64(w.start.getValue(), clampMulNonNegInt64(left_ext, step0))};
        } else {
            std::int64_t const floor_idx = findFloorFrameIndex(*clock, w.start);
            candidate_start = evaluateClockAtVirtualFrame(*clock, clampSubInt64(floor_idx, left_ext));
        }
        w.start = std::min(w.start, candidate_start);
    }

    if (right_ext > 0) {
        ClockTicks candidate_end = w.end;
        if (w.end < clock_first) {
            std::int64_t step0 = 1;
            if (total >= 2) {
                step0 = std::max<std::int64_t>(
                        1, clock->getTimeAtIndex(TimeFrameIndex{1}) - clock_first);
            }
            candidate_end = ClockTicks{
                    clampAddInt64(w.end.getValue(), clampMulNonNegInt64(right_ext, step0))};
        } else if (w.end > clock_last) {
            std::int64_t step_end = 1;
            if (total >= 2) {
                step_end = std::max<std::int64_t>(
                        1, clock_last - clock->getTimeAtIndex(TimeFrameIndex{total - 2}));
            }
            candidate_end = ClockTicks{
                    clampAddInt64(w.end.getValue(), clampMulNonNegInt64(right_ext, step_end))};
        } else {
            std::int64_t const ceil_idx = findCeilFrameIndex(*clock, w.end);
            candidate_end = evaluateClockAtVirtualFrame(*clock, clampAddInt64(ceil_idx, right_ext));
        }
        w.end = std::max(w.end, candidate_end);
    }

    return w;
}

[[nodiscard]] ClockTicksWindow widenToEntireSession(
        ClockTicksWindow w,
        TimeFrame const * clock) noexcept {
    w = normalizeOrderedWindow(w);
    w.couples_entire_session = true;
    if (clock != nullptr && clock->getTotalFrameCount() > 0) {
        ClockTicks const first_tick = clock->getTimeAtIndex(TimeFrameIndex{0});
        ClockTicks const last_tick = clock->getTimeAtIndex(
                TimeFrameIndex{static_cast<std::int64_t>(clock->getTotalFrameCount() - 1)});
        w.start = std::min(w.start, first_tick);
        w.end = std::max(w.end, last_tick);
    }
    return w;
}

}// namespace

// =============================================================================
// WindowStencil Closed-Form Kernel Factories
// =============================================================================

WindowStencil WindowStencil::fromSymmetricBoxcar(
        std::int64_t const half_width,
        bool const extents_in_clock_ticks) noexcept {
    std::int64_t const k = std::max<std::int64_t>(0, half_width);
    auto const width = static_cast<double>(2 * k + 1);
    auto const kd = static_cast<double>(k);
    return WindowStencil{
            .past_extent = k,
            .future_extent = k,
            .in_clock_ticks = extents_in_clock_ticks,
            .noise_variance_gain = 1.0 / width,
            .second_moment_h2 = (kd * (kd + 1.0)) / 3.0};
}

WindowStencil WindowStencil::fromTruncatedGaussian(
        double const sigma,
        double const truncation_sigmas,
        bool const extents_in_clock_ticks) noexcept {
    if (!(sigma > 0.0) || !(truncation_sigmas > 0.0) || !std::isfinite(sigma) ||
        !std::isfinite(truncation_sigmas)) {
        return WindowStencil{
                .past_extent = 0,
                .future_extent = 0,
                .in_clock_ticks = extents_in_clock_ticks,
                .noise_variance_gain = 1.0,
                .second_moment_h2 = 0.0};
    }

    double const raw_radius = std::ceil(sigma * truncation_sigmas);
    auto const radius = static_cast<std::int64_t>(std::min(raw_radius, 1'000'000.0));
    if (radius <= 0) {
        return WindowStencil{
                .past_extent = 0,
                .future_extent = 0,
                .in_clock_ticks = extents_in_clock_ticks,
                .noise_variance_gain = 1.0,
                .second_moment_h2 = 0.0};
    }

    double const inv_two_sigma2 = 1.0 / (2.0 * sigma * sigma);
    double sum_w = 1.0;// center tap i = 0
    for (std::int64_t i = 1; i <= radius; ++i) {
        auto const id = static_cast<double>(i);
        sum_w += 2.0 * std::exp(-(id * id) * inv_two_sigma2);
    }

    double const w0 = 1.0 / sum_w;
    double sum_w2 = w0 * w0;
    double sum_i2_w = 0.0;
    for (std::int64_t i = 1; i <= radius; ++i) {
        auto const id = static_cast<double>(i);
        double const wi = std::exp(-(id * id) * inv_two_sigma2) / sum_w;
        sum_w2 += 2.0 * (wi * wi);
        sum_i2_w += 2.0 * (id * id) * wi;
    }

    return WindowStencil{
            .past_extent = radius,
            .future_extent = radius,
            .in_clock_ticks = extents_in_clock_ticks,
            .noise_variance_gain = sum_w2,
            .second_moment_h2 = sum_i2_w};
}

WindowStencil WindowStencil::fromCausalExponential(
        double const tau,
        double const truncation_taus,
        bool const extents_in_clock_ticks) noexcept {
    if (!(tau > 0.0) || !(truncation_taus > 0.0) || !std::isfinite(tau) ||
        !std::isfinite(truncation_taus)) {
        return WindowStencil{
                .past_extent = 0,
                .future_extent = 0,
                .in_clock_ticks = extents_in_clock_ticks,
                .noise_variance_gain = 1.0,
                .second_moment_h2 = 0.0};
    }

    double const raw_radius = std::ceil(tau * truncation_taus);
    auto const radius = static_cast<std::int64_t>(std::min(raw_radius, 1'000'000.0));
    double sum_w = 0.0;
    for (std::int64_t i = 0; i <= radius; ++i) {
        sum_w += std::exp(-static_cast<double>(i) / tau);
    }

    double sum_w2 = 0.0;
    double sum_i2_w = 0.0;
    for (std::int64_t i = 0; i <= radius; ++i) {
        auto const id = static_cast<double>(i);
        double const wi = std::exp(-id / tau) / sum_w;
        sum_w2 += wi * wi;
        sum_i2_w += (id * id) * wi;
    }

    return WindowStencil{
            .past_extent = radius,
            .future_extent = 0,
            .in_clock_ticks = extents_in_clock_ticks,
            .noise_variance_gain = sum_w2,
            .second_moment_h2 = sum_i2_w};
}

// =============================================================================
// Inspection & Cross-Clock Dilation
// =============================================================================

bool isAcausalStencil(CouplingStencil const & stencil) noexcept {
    if (auto const * ws = std::get_if<WindowStencil>(&stencil)) {
        return ws->future_extent > 0;
    }
    if (auto const * iv = std::get_if<IntervalWindowCoupling>(&stencil)) {
        return iv->post_offset_ticks.getValue() > 0;
    }
    if (auto const * gm = std::get_if<GlobalMomentCoupling>(&stencil)) {
        return gm->couples_all_times;
    }
    return false;
}

double stencilNoiseVarianceGain(CouplingStencil const & stencil) noexcept {
    if (auto const * ws = std::get_if<WindowStencil>(&stencil)) {
        return ws->noise_variance_gain;
    }
    return 1.0;
}

CouplingStencil composeCouplingStencils(
        CouplingStencil const & upstream,
        CouplingStencil const & downstream) noexcept {
    if (std::holds_alternative<PointwiseCoupling>(upstream)) {
        return downstream;
    }
    if (std::holds_alternative<PointwiseCoupling>(downstream)) {
        return upstream;
    }
    if (auto const * g_down = std::get_if<GlobalMomentCoupling>(&downstream);
        g_down != nullptr && g_down->couples_all_times) {
        return *g_down;
    }
    if (auto const * g_up = std::get_if<GlobalMomentCoupling>(&upstream);
        g_up != nullptr && g_up->couples_all_times) {
        return *g_up;
    }
    auto const * w1 = std::get_if<WindowStencil>(&upstream);
    auto const * w2 = std::get_if<WindowStencil>(&downstream);
    if (w1 != nullptr && w2 != nullptr && w1->in_clock_ticks == w2->in_clock_ticks) {
        return WindowStencil{
                .past_extent = clampAddInt64(w1->past_extent, w2->past_extent),
                .future_extent = clampAddInt64(w1->future_extent, w2->future_extent),
                .in_clock_ticks = w1->in_clock_ticks,
                .noise_variance_gain = std::min(w1->noise_variance_gain, w2->noise_variance_gain),
                .second_moment_h2 = w1->second_moment_h2 + w2->second_moment_h2};
    }
    auto const * iv1 = std::get_if<IntervalWindowCoupling>(&upstream);
    auto const * iv2 = std::get_if<IntervalWindowCoupling>(&downstream);
    if (iv1 != nullptr && iv2 != nullptr) {
        return IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{clampAddInt64(
                        iv1->pre_offset_ticks.getValue(), iv2->pre_offset_ticks.getValue())},
                .post_offset_ticks = ClockTicks{clampAddInt64(
                        iv1->post_offset_ticks.getValue(), iv2->post_offset_ticks.getValue())}};
    }
    if (iv1 != nullptr && w2 != nullptr && w2->in_clock_ticks) {
        return IntervalWindowCoupling{
                .pre_offset_ticks =
                        ClockTicks{clampAddInt64(iv1->pre_offset_ticks.getValue(), w2->past_extent)},
                .post_offset_ticks = ClockTicks{
                        clampAddInt64(iv1->post_offset_ticks.getValue(), w2->future_extent)}};
    }
    if (w1 != nullptr && w1->in_clock_ticks && iv2 != nullptr) {
        return IntervalWindowCoupling{
                .pre_offset_ticks =
                        ClockTicks{clampAddInt64(iv2->pre_offset_ticks.getValue(), w1->past_extent)},
                .post_offset_ticks = ClockTicks{
                        clampAddInt64(iv2->post_offset_ticks.getValue(), w1->future_extent)}};
    }
    return GlobalMomentCoupling{.couples_all_times = true};
}

CouplingStencil unionCouplingStencils(
        CouplingStencil const & lhs,
        CouplingStencil const & rhs) noexcept {
    if (std::holds_alternative<PointwiseCoupling>(lhs)) {
        return rhs;
    }
    if (std::holds_alternative<PointwiseCoupling>(rhs)) {
        return lhs;
    }
    if (auto const * g = std::get_if<GlobalMomentCoupling>(&lhs);
        g != nullptr && g->couples_all_times) {
        return *g;
    }
    if (auto const * g = std::get_if<GlobalMomentCoupling>(&rhs);
        g != nullptr && g->couples_all_times) {
        return *g;
    }
    if (auto const * iv1 = std::get_if<IntervalWindowCoupling>(&lhs)) {
        if (auto const * iv2 = std::get_if<IntervalWindowCoupling>(&rhs)) {
            return IntervalWindowCoupling{
                    .pre_offset_ticks = ClockTicks{std::max(
                            iv1->pre_offset_ticks.getValue(), iv2->pre_offset_ticks.getValue())},
                    .post_offset_ticks = ClockTicks{std::max(
                            iv1->post_offset_ticks.getValue(), iv2->post_offset_ticks.getValue())}};
        }
        if (auto const * w2 = std::get_if<WindowStencil>(&rhs);
            w2 != nullptr && w2->in_clock_ticks) {
            return IntervalWindowCoupling{
                    .pre_offset_ticks =
                            ClockTicks{std::max(iv1->pre_offset_ticks.getValue(), w2->past_extent)},
                    .post_offset_ticks = ClockTicks{
                            std::max(iv1->post_offset_ticks.getValue(), w2->future_extent)}};
        }
    }
    if (auto const * w1 = std::get_if<WindowStencil>(&lhs)) {
        if (auto const * w2 = std::get_if<WindowStencil>(&rhs);
            w2 != nullptr && w1->in_clock_ticks == w2->in_clock_ticks) {
            return WindowStencil{
                    .past_extent = std::max(w1->past_extent, w2->past_extent),
                    .future_extent = std::max(w1->future_extent, w2->future_extent),
                    .in_clock_ticks = w1->in_clock_ticks,
                    .noise_variance_gain =
                            std::max(w1->noise_variance_gain, w2->noise_variance_gain),
                    .second_moment_h2 = std::max(w1->second_moment_h2, w2->second_moment_h2)};
        }
        if (auto const * iv2 = std::get_if<IntervalWindowCoupling>(&rhs);
            iv2 != nullptr && w1->in_clock_ticks) {
            return IntervalWindowCoupling{
                    .pre_offset_ticks =
                            ClockTicks{std::max(w1->past_extent, iv2->pre_offset_ticks.getValue())},
                    .post_offset_ticks = ClockTicks{
                            std::max(w1->future_extent, iv2->post_offset_ticks.getValue())}};
        }
    }
    return GlobalMomentCoupling{.couples_all_times = true};
}

// NOLINTNEXTLINE(bugprone-exception-escape)
ClockTicksWindow dilateBackwardSupport(
        ClockTicksWindow query,
        CouplingStencil const & stencil,
        TimeFrame const * source_clock) noexcept {
    query = normalizeOrderedWindow(query);
    if (query.couples_entire_session) {
        return widenToEntireSession(query, source_clock);
    }

    if (auto const * ws = std::get_if<WindowStencil>(&stencil)) {
        return asymmetricExpand(
                query, ws->past_extent, ws->future_extent, ws->in_clock_ticks, source_clock);
    }
    if (auto const * iv = std::get_if<IntervalWindowCoupling>(&stencil)) {
        return asymmetricExpand(
                query,
                iv->pre_offset_ticks.getValue(),
                iv->post_offset_ticks.getValue(),
                /*in_clock_ticks=*/true,
                nullptr);
    }
    if (auto const * gm = std::get_if<GlobalMomentCoupling>(&stencil)) {
        if (gm->couples_all_times) {
            return widenToEntireSession(query, source_clock);
        }
    }
    return query;
}

// NOLINTNEXTLINE(bugprone-exception-escape)
ClockTicksWindow dilateForwardTaint(
        ClockTicksWindow query,
        CouplingStencil const & stencil,
        TimeFrame const * step_clock) noexcept {
    query = normalizeOrderedWindow(query);
    if (query.couples_entire_session) {
        return widenToEntireSession(query, step_clock);
    }

    if (auto const * ws = std::get_if<WindowStencil>(&stencil)) {
        // Adjoint swap: lookahead `future_extent` taints earlier outputs;
        // lookback `past_extent` taints later outputs.
        return asymmetricExpand(
                query, ws->future_extent, ws->past_extent, ws->in_clock_ticks, step_clock);
    }
    if (auto const * iv = std::get_if<IntervalWindowCoupling>(&stencil)) {
        return asymmetricExpand(
                query,
                iv->post_offset_ticks.getValue(),
                iv->pre_offset_ticks.getValue(),
                /*in_clock_ticks=*/true,
                nullptr);
    }
    if (auto const * gm = std::get_if<GlobalMomentCoupling>(&stencil)) {
        if (gm->couples_all_times) {
            return widenToEntireSession(query, step_clock);
        }
    }
    return query;
}

ClockTicksWindow dilateChainBackwardSupport(
        ClockTicksWindow terminal_query,
        std::span<CoupledStepClock const> const forward_ordered_steps) noexcept {
    ClockTicksWindow current = normalizeOrderedWindow(terminal_query);
    for (CoupledStepClock const & step: std::views::reverse(forward_ordered_steps)) {
        current = dilateBackwardSupport(current, step.stencil, step.step_clock);
    }
    return current;
}

ClockTicksWindow dilateChainForwardTaint(
        ClockTicksWindow root_perturbation,
        std::span<CoupledStepClock const> const forward_ordered_steps) noexcept {
    ClockTicksWindow current = normalizeOrderedWindow(root_perturbation);
    for (CoupledStepClock const & step: forward_ordered_steps) {
        current = dilateForwardTaint(current, step.stencil, step.step_clock);
    }
    return current;
}

}// namespace Neuralyzer::Entity::Lineage

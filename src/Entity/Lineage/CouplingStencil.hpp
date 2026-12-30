/**
 * @file CouplingStencil.hpp
 * @brief Temporal neighborhood coupling descriptors and cross-clock `ClockTicks` support dilation.
 * @ingroup Entity
 *
 * Even when an operation maps elements 1:1 by index, each output value may depend on a temporal
 * neighborhood of upstream samples (causal or symmetric filters, finite differences, lockout
 * windows, peri-event intervals) or on whole-container summary moments (mean, standard deviation,
 * covariance). `CouplingStencil` captures that temporal support and closed-form kernel moments in
 * a compact value type, while `dilateBackwardSupport` and `dilateForwardTaint` compose temporal
 * influence intervals across potentially heterogeneous `TimeFrame` clocks in physical `ClockTicks`.
 *
 * @note Pure temporal-support algebra: this header is independent of transform registries, JSON
 *       serialization, and container payloads.
 */
#ifndef NEURALYZER_ENTITY_LINEAGE_COUPLING_STENCIL_HPP
#define NEURALYZER_ENTITY_LINEAGE_COUPLING_STENCIL_HPP

#include "TimeFrame/ClockTicks.hpp"

#include <cstdint>
#include <span>
#include <variant>

class TimeFrame;

namespace Neuralyzer::Entity::Lineage {

/**
 * @brief Zero-bleed instantaneous coupling: output at `t` depends only on input at `t`.
 */
struct PointwiseCoupling {
    [[nodiscard]] constexpr bool operator==(PointwiseCoupling const &) const noexcept = default;
};

/**
 * @brief Local causal or two-sided temporal kernel coupling `[t - past_extent, t + future_extent]`.
 *
 * Extents are non-negative magnitudes expressed either in discrete `TimeFrameIndex` steps of the
 * step's operating `TimeFrame` (`in_clock_ticks == false`) or directly in physical `ClockTicks`
 * (`in_clock_ticks == true`).
 */
struct WindowStencil {
    std::int64_t past_extent = 0;    ///< Non-negative lookback radius (frames if `!in_clock_ticks`, else `ClockTicks`)
    std::int64_t future_extent = 0;  ///< Non-negative lookahead radius (`> 0` indicates acausal lookahead)
    bool in_clock_ticks = false;     ///< Unit selector for `past_extent` and `future_extent`
    double noise_variance_gain = 1.0;///< Discrete kernel energy `sum(w_i^2)` scaling white-noise variance
    double second_moment_h2 = 0.0;   ///< Discrete second moment `sum(i^2 * w_i)` quantifying curvature bias

    /**
     * @brief Construct closed-form stencil moments for a uniform symmetric boxcar of width `2 * half_width + 1`.
     */
    [[nodiscard]] static WindowStencil fromSymmetricBoxcar(
            std::int64_t half_width,
            bool extents_in_clock_ticks = false) noexcept;

    /**
     * @brief Construct normalized discrete kernel moments for a symmetric Gaussian truncated at
     *        `ceil(truncation_sigmas * sigma)`.
     */
    [[nodiscard]] static WindowStencil fromTruncatedGaussian(
            double sigma,
            double truncation_sigmas = 3.0,
            bool extents_in_clock_ticks = false) noexcept;

    /**
     * @brief Construct normalized discrete kernel moments for a causal one-sided exponential filter
     *        `w_i ~ exp(-i / tau)` (`i >= 0`, `future_extent == 0`).
     */
    [[nodiscard]] static WindowStencil fromCausalExponential(
            double tau,
            double truncation_taus = 5.0,
            bool extents_in_clock_ticks = false) noexcept;

    [[nodiscard]] constexpr bool operator==(WindowStencil const &) const noexcept = default;
};

/**
 * @brief Peri-event or interval-gather coupling `[t - pre_offset_ticks, t + post_offset_ticks]`
 *        expressed directly as non-negative `ClockTicks` magnitudes.
 */
struct IntervalWindowCoupling {
    ClockTicks pre_offset_ticks{0}; ///< Non-negative lookback before alignment event / interval start
    ClockTicks post_offset_ticks{0};///< Non-negative lookahead after alignment event / interval end

    [[nodiscard]] bool operator==(IntervalWindowCoupling const &) const noexcept = default;
};

/**
 * @brief Whole-container moment coupling where global statistics (mean, SD, covariance, FFT)
 *        couple every output element to the full input span.
 */
struct GlobalMomentCoupling {
    bool couples_all_times = true;   ///< True when every output depends on all input timestamps
    std::uint16_t estimated_dofs = 1;///< Global degrees of freedom consumed (e.g. 2 for mean + SD)

    [[nodiscard]] constexpr bool operator==(GlobalMomentCoupling const &) const noexcept = default;
};

/**
 * @brief Closed sum type over temporal neighborhood and global-moment coupling descriptors.
 */
using CouplingStencil = std::variant<
        PointwiseCoupling,
        WindowStencil,
        IntervalWindowCoupling,
        GlobalMomentCoupling>;

/**
 * @brief Inclusive physical `ClockTicks` interval `[start, end]` used across clock boundaries.
 */
struct ClockTicksWindow {
    ClockTicks start{0};
    ClockTicks end{0};
    bool couples_entire_session = false;

    /**
     * @brief Test whether two `ClockTicksWindow` ranges share at least one tick (or either spans
     *        the entire session).
     */
    [[nodiscard]] bool overlaps(ClockTicksWindow const & other) const noexcept {
        if (couples_entire_session || other.couples_entire_session) {
            return true;
        }
        return start <= other.end && other.start <= end;
    }

    [[nodiscard]] bool operator==(ClockTicksWindow const &) const noexcept = default;
};

/**
 * @brief Pair a step's @ref CouplingStencil with the operating `TimeFrame` used to interpret
 *        frame-unit @ref WindowStencil extents (`nullptr` falls back to 1 tick per frame).
 */
struct CoupledStepClock {
    CouplingStencil stencil{PointwiseCoupling{}};
    TimeFrame const * step_clock = nullptr;
};

/**
 * @brief Return `true` when @p stencil reads future timestamps (`future_extent > 0`,
 *        `post_offset_ticks > 0`, or `couples_all_times`).
 */
[[nodiscard]] bool isAcausalStencil(CouplingStencil const & stencil) noexcept;

/**
 * @brief Return the step's white-noise variance gain (`WindowStencil::noise_variance_gain`, or
 *        `1.0` for non-kernel variants).
 */
[[nodiscard]] double stencilNoiseVarianceGain(CouplingStencil const & stencil) noexcept;

/**
 * @brief Compose two sequential `CouplingStencil` descriptors (`upstream` followed by `downstream`)
 *        along a serial transformation chain.
 *
 * `PointwiseCoupling` acts as the identity element and `GlobalMomentCoupling` (`couples_all_times`)
 * acts as an absorbing whole-session element. Same-unit `WindowStencil` pairs and `ClockTicks`-unit
 * `WindowStencil` / `IntervalWindowCoupling` pairs sum their lookback and lookahead extents; mixed
 * frame-vs-tick window units without clock context conservatively widen to `GlobalMomentCoupling`.
 */
[[nodiscard]] CouplingStencil composeCouplingStencils(
        CouplingStencil const & upstream,
        CouplingStencil const & downstream) noexcept;

/**
 * @brief Compute the parallel `max`-envelope union of two `CouplingStencil` descriptors sharing
 *        a common upstream domain (such as sibling columns in a tabular design).
 *
 * `PointwiseCoupling` acts as the identity element and `GlobalMomentCoupling` (`couples_all_times`)
 * acts as an absorbing element. Compatible `WindowStencil` and `IntervalWindowCoupling` pairs take
 * the component-wise maximum of their lookback/lookahead extents and kernel moments; mixed
 * frame-vs-tick window units conservatively widen to `GlobalMomentCoupling`.
 */
[[nodiscard]] CouplingStencil unionCouplingStencils(
        CouplingStencil const & lhs,
        CouplingStencil const & rhs) noexcept;

/**
 * @brief Dilate an output query window `[query.start, query.end]` backward across one step to find
 *        its upstream causal/acausal support in physical `ClockTicks`.
 *
 * Frame-unit @ref WindowStencil extents (`!in_clock_ticks`) are mapped through @p source_clock
 * using conservative floor/ceiling frame lookups (extrapolating linearly at clock boundaries and
 * falling back to 1 tick/frame if @p source_clock is `nullptr` or empty).
 *
 * @post `result.start <= query.start` and `result.end >= query.end` (when `query.start <= query.end`).
 */
[[nodiscard]] ClockTicksWindow dilateBackwardSupport(
        ClockTicksWindow query,
        CouplingStencil const & stencil,
        TimeFrame const * source_clock = nullptr) noexcept;

/**
 * @brief Dilate an upstream artifact/perturbation window `[query.start, query.end]` forward across
 *        one step to find all downstream output `ClockTicks` potentially tainted by it.
 *
 * Adjoint to @ref dilateBackwardSupport: `past_extent` shifts `end` forward while `future_extent`
 * shifts `start` backward, using @p step_clock to convert frame-unit extents into `ClockTicks`.
 *
 * @post `result.start <= query.start` and `result.end >= query.end` (when `query.start <= query.end`).
 */
[[nodiscard]] ClockTicksWindow dilateForwardTaint(
        ClockTicksWindow query,
        CouplingStencil const & stencil,
        TimeFrame const * step_clock = nullptr) noexcept;

/**
 * @brief Compose @ref dilateBackwardSupport from the final step back to the first step in $O(M)$.
 * @param forward_ordered_steps Pipeline steps ordered from root input (`0`) to terminal output (`M - 1`).
 */
[[nodiscard]] ClockTicksWindow dilateChainBackwardSupport(
        ClockTicksWindow terminal_query,
        std::span<CoupledStepClock const> forward_ordered_steps) noexcept;

/**
 * @brief Compose @ref dilateForwardTaint from the first step forward to the final step in $O(M)$.
 * @param forward_ordered_steps Pipeline steps ordered from root input (`0`) to terminal output (`M - 1`).
 */
[[nodiscard]] ClockTicksWindow dilateChainForwardTaint(
        ClockTicksWindow root_perturbation,
        std::span<CoupledStepClock const> forward_ordered_steps) noexcept;

}// namespace Neuralyzer::Entity::Lineage

#endif// NEURALYZER_ENTITY_LINEAGE_COUPLING_STENCIL_HPP

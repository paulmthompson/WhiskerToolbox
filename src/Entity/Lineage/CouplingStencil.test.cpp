/**
 * @file CouplingStencil.test.cpp
 * @brief Unit, closed-form kernel moment, adjoint duality, and multi-clock dilation tests for CouplingStencil.
 */
#include "Entity/Lineage/CouplingStencil.hpp"

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace {

using Neuralyzer::Entity::Lineage::ClockTicksWindow;
using Neuralyzer::Entity::Lineage::composeCouplingStencils;
using Neuralyzer::Entity::Lineage::CoupledStepClock;
using Neuralyzer::Entity::Lineage::CouplingStencil;
using Neuralyzer::Entity::Lineage::dilateBackwardSupport;
using Neuralyzer::Entity::Lineage::dilateChainBackwardSupport;
using Neuralyzer::Entity::Lineage::dilateChainForwardTaint;
using Neuralyzer::Entity::Lineage::dilateForwardTaint;
using Neuralyzer::Entity::Lineage::GlobalMomentCoupling;
using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
using Neuralyzer::Entity::Lineage::isAcausalStencil;
using Neuralyzer::Entity::Lineage::PointwiseCoupling;
using Neuralyzer::Entity::Lineage::stencilNoiseVarianceGain;
using Neuralyzer::Entity::Lineage::unionCouplingStencils;
using Neuralyzer::Entity::Lineage::WindowStencil;

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
TimeFrame makeUniformClock(int const count, int const step_ticks, int const offset_ticks = 0) {
    std::vector<int> ticks;
    ticks.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        ticks.push_back(offset_ticks + i * step_ticks);
    }
    return TimeFrame(ticks);
}

}// namespace

TEST_CASE("CouplingStencil - Closed-form kernel moments and acausality predicates",
          "[entity][lineage][coupling_stencil]") {
    using Catch::Matchers::WithinAbs;

    CHECK_FALSE(isAcausalStencil(PointwiseCoupling{}));
    CHECK(stencilNoiseVarianceGain(PointwiseCoupling{}) == 1.0);

    // 5-tap symmetric boxcar (K = 2, W = 5): sum(w^2) = 1/5 = 0.2, sum(i^2 w) = 2*3/3 = 2.0
    WindowStencil const boxcar = WindowStencil::fromSymmetricBoxcar(2);
    CHECK(boxcar.past_extent == 2);
    CHECK(boxcar.future_extent == 2);
    CHECK(isAcausalStencil(boxcar));
    CHECK_THAT(boxcar.noise_variance_gain, WithinAbs(0.2, 1e-12));
    CHECK_THAT(boxcar.second_moment_h2, WithinAbs(2.0, 1e-12));

    // Truncated symmetric Gaussian (sigma = 4.0):
    // At 3*sigma (radius = 12), tail clipping reduces h2 slightly below 16 (~15.7026);
    // at 5*sigma (radius = 20), discrete h2 converges to sigma^2 = 16.0.
    WindowStencil const gauss = WindowStencil::fromTruncatedGaussian(4.0, 3.0);
    CHECK(gauss.past_extent == 12);
    CHECK(gauss.future_extent == 12);
    CHECK(isAcausalStencil(gauss));
    CHECK_THAT(gauss.noise_variance_gain, WithinAbs(0.0706, 2e-3));
    CHECK_THAT(gauss.second_moment_h2, WithinAbs(15.70, 0.05));

    WindowStencil const gauss_5s = WindowStencil::fromTruncatedGaussian(4.0, 5.0);
    CHECK_THAT(gauss_5s.second_moment_h2, WithinAbs(16.0, 1e-3));

    // Causal one-sided exponential (tau = 5.0): future_extent == 0 (strictly causal!)
    WindowStencil const causal_exp = WindowStencil::fromCausalExponential(5.0, 5.0);
    CHECK(causal_exp.past_extent == 25);
    CHECK(causal_exp.future_extent == 0);
    CHECK_FALSE(isAcausalStencil(causal_exp));
    CHECK(causal_exp.noise_variance_gain > 0.0);
    CHECK(causal_exp.noise_variance_gain < 1.0);

    CHECK_FALSE(isAcausalStencil(IntervalWindowCoupling{ClockTicks{50}, ClockTicks{0}}));
    CHECK(isAcausalStencil(IntervalWindowCoupling{ClockTicks{50}, ClockTicks{10}}));
    CHECK(isAcausalStencil(GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 2}));
    CHECK_FALSE(
            isAcausalStencil(GlobalMomentCoupling{.couples_all_times = false, .estimated_dofs = 0}));
}

TEST_CASE("CouplingStencil - Adjoint duality between dilateBackwardSupport and dilateForwardTaint",
          "[entity][lineage][coupling_stencil]") {
    // Irregular TTL camera clock (non-uniform tick spacing)
    TimeFrame const irregular_clock(
            std::vector<int>{100, 112, 130, 160, 175, 210, 250, 295, 310, 360});

    std::array<CouplingStencil, 5> const stencils = {{
            PointwiseCoupling{},
            WindowStencil{.past_extent = 2, .future_extent = 0, .in_clock_ticks = false},
            WindowStencil{.past_extent = 1, .future_extent = 3, .in_clock_ticks = false},
            WindowStencil{.past_extent = 25, .future_extent = 10, .in_clock_ticks = true},
            IntervalWindowCoupling{
                    .pre_offset_ticks = ClockTicks{18},
                    .post_offset_ticks = ClockTicks{35}},
    }};

    // Fundamental Adjoint Law across all pairs of clock ticks (g_i, q_j):
    //   g_i in BackwardSupport(q_j)  <==>  q_j in ForwardTaint(g_i)
    for (CouplingStencil const & stencil: stencils) {
        for (int i = 0; i < irregular_clock.getTotalFrameCount(); ++i) {
            ClockTicks const g_tick = irregular_clock.getTimeAtIndex(TimeFrameIndex{i});
            ClockTicksWindow const g_win{.start = g_tick, .end = g_tick};
            ClockTicksWindow const forward_taint =
                    dilateForwardTaint(g_win, stencil, &irregular_clock);
            CHECK(forward_taint.start <= g_tick);
            CHECK(forward_taint.end >= g_tick);

            for (int j = 0; j < irregular_clock.getTotalFrameCount(); ++j) {
                ClockTicks const q_tick = irregular_clock.getTimeAtIndex(TimeFrameIndex{j});
                ClockTicksWindow const q_win{.start = q_tick, .end = q_tick};
                ClockTicksWindow const backward_sup =
                        dilateBackwardSupport(q_win, stencil, &irregular_clock);
                CHECK(backward_sup.start <= q_tick);
                CHECK(backward_sup.end >= q_tick);

                CHECK(g_win.overlaps(backward_sup) == q_win.overlaps(forward_taint));
            }
        }
    }
}

TEST_CASE("CouplingStencil - Multi-clock O(M) chain dilation across 30kHz, 500Hz, and 100Hz clocks",
          "[entity][lineage][coupling_stencil]") {
    // Master tick rate = 30,000 Hz (1 tick = 1 / 30 ms):
    // - Clock A (30 kHz ephys): step = 1 tick, [0 .. 30000]
    // - Clock B (500 Hz video): step = 60 ticks (2 ms), [0, 60, 120, ..., 30000]
    // - Clock C (100 Hz summary): step = 300 ticks (10 ms), [0, 300, 600, ..., 30000]
    TimeFrame const clk_30khz = makeUniformClock(30001, 1);
    TimeFrame const clk_500hz = makeUniformClock(501, 60);
    TimeFrame const clk_100hz = makeUniformClock(101, 300);

    // 3-step pipeline:
    // Step 0 (on 30 kHz): Causal refractory filter looking back 90 frames (= 90 ticks = 3 ms)
    // Step 1 (on 500 Hz): Symmetric Gaussian smooth +/- 3 video frames (= +/- 180 ticks = +/- 6 ms)
    // Step 2 (on 100 Hz): Central difference +/- 1 summary frame (= +/- 300 ticks = +/- 10 ms)
    std::array<CoupledStepClock, 3> const chain = {{
            CoupledStepClock{
                    .stencil = WindowStencil{.past_extent = 90, .future_extent = 0},
                    .step_clock = &clk_30khz},
            CoupledStepClock{
                    .stencil = WindowStencil{.past_extent = 3, .future_extent = 3},
                    .step_clock = &clk_500hz},
            CoupledStepClock{
                    .stencil = WindowStencil{.past_extent = 1, .future_extent = 1},
                    .step_clock = &clk_100hz},
    }};

    // Query output at t = 6000 ticks (200 ms):
    // Expected backward support:
    //   start: 6000 - 300 (Step 2) - 180 (Step 1) - 90 (Step 0) = 5430 ticks
    //   end:   6000 + 300 (Step 2) + 180 (Step 1) +  0 (Step 0) = 6480 ticks
    ClockTicksWindow const terminal_q{.start = ClockTicks{6000}, .end = ClockTicks{6000}};
    ClockTicksWindow const root_support = dilateChainBackwardSupport(terminal_q, chain);
    CHECK_FALSE(root_support.couples_entire_session);
    CHECK(root_support.start == ClockTicks{5430});
    CHECK(root_support.end == ClockTicks{6480});

    // Adjoint check: a 1-tick raw artifact at [5430, 5430] taints forward by:
    //   Step 0 (30 kHz): [5430 - 0, 5430 + 90]   = [5430, 5520]
    //   Step 1 (500 Hz): [5400 - 180, 5520 + 180] = [5220, 5700]
    //   Step 2 (100 Hz): [5100 - 300, 5700 + 300] = [4800, 6000] -> reaches t = 6000!
    ClockTicksWindow const taint_from_edge = dilateChainForwardTaint(
            ClockTicksWindow{.start = ClockTicks{5430}, .end = ClockTicks{5430}}, chain);
    CHECK(taint_from_edge.end == ClockTicks{6000});
    CHECK(taint_from_edge.overlaps(terminal_q));

    // At 5129: Step 0 -> 5219 (ceil on 500 Hz = 5220) -> Step 1: 5220 + 180 = 5400 (exact 100 Hz bin)
    // -> Step 2: 5400 + 300 = 5700 < 6000!
    ClockTicksWindow const taint_outside = dilateChainForwardTaint(
            ClockTicksWindow{.start = ClockTicks{5129}, .end = ClockTicks{5129}}, chain);
    CHECK(taint_outside.end == ClockTicks{5700});
    CHECK_FALSE(taint_outside.overlaps(terminal_q));

    SECTION("Boundary extrapolation stays monotonic without out-of-range TimeFrame access") {
        // Grid-aligned query at 100 Hz bin 1 (t = 300): [300 - 570, 300 + 480] = [-270, 780]
        ClockTicksWindow const bin1_q{.start = ClockTicks{300}, .end = ClockTicks{300}};
        ClockTicksWindow const bin1_sup = dilateChainBackwardSupport(bin1_q, chain);
        CHECK(bin1_sup.start == ClockTicks{300 - 570});
        CHECK(bin1_sup.end == ClockTicks{300 + 480});

        // Sub-bin query [60, 120] conservatively brackets 100 Hz bins [0, 300] -> [-570, 780]
        ClockTicksWindow const near_zero_q{.start = ClockTicks{60}, .end = ClockTicks{120}};
        ClockTicksWindow const near_zero_sup = dilateChainBackwardSupport(near_zero_q, chain);
        CHECK(near_zero_sup.start == ClockTicks{-570});
        CHECK(near_zero_sup.end == ClockTicks{780});
    }

    SECTION("GlobalMomentCoupling Sticky Whole-Session Flag") {
        std::array<CoupledStepClock, 2> const global_chain = {{
                CoupledStepClock{
                        .stencil = GlobalMomentCoupling{.couples_all_times = true, .estimated_dofs = 2},
                        .step_clock = &clk_500hz},
                CoupledStepClock{
                        .stencil = PointwiseCoupling{},
                        .step_clock = &clk_500hz},
        }};
        ClockTicksWindow const sup = dilateChainBackwardSupport(terminal_q, global_chain);
        CHECK(sup.couples_entire_session);
        CHECK(sup.start == ClockTicks{0});
        CHECK(sup.end == ClockTicks{30000});
    }
}

TEST_CASE("CouplingStencil - Serial composeCouplingStencils and parallel unionCouplingStencils algebra",
          "[entity][lineage][coupling_stencil]") {
    using Catch::Matchers::WithinAbs;

    WindowStencil const w_frame_a{
            .past_extent = 3,
            .future_extent = 1,
            .in_clock_ticks = false,
            .noise_variance_gain = 0.5,
            .second_moment_h2 = 2.0};
    WindowStencil const w_frame_b{
            .past_extent = 2,
            .future_extent = 4,
            .in_clock_ticks = false,
            .noise_variance_gain = 0.25,
            .second_moment_h2 = 3.5};

    // Identity element: PointwiseCoupling
    CHECK(composeCouplingStencils(PointwiseCoupling{}, w_frame_a) == CouplingStencil{w_frame_a});
    CHECK(composeCouplingStencils(w_frame_a, PointwiseCoupling{}) == CouplingStencil{w_frame_a});
    CHECK(unionCouplingStencils(PointwiseCoupling{}, w_frame_a) == CouplingStencil{w_frame_a});
    CHECK(unionCouplingStencils(w_frame_a, PointwiseCoupling{}) == CouplingStencil{w_frame_a});

    // Serial same-unit WindowStencil sums extents and h2, takes min noise_variance_gain
    auto const serial_w = composeCouplingStencils(w_frame_a, w_frame_b);
    auto const * sw = std::get_if<WindowStencil>(&serial_w);
    REQUIRE(sw != nullptr);
    CHECK_FALSE(sw->in_clock_ticks);
    CHECK(sw->past_extent == 5);
    CHECK(sw->future_extent == 5);
    CHECK_THAT(sw->noise_variance_gain, WithinAbs(0.25, 1e-12));
    CHECK_THAT(sw->second_moment_h2, WithinAbs(5.5, 1e-12));

    // Parallel same-unit WindowStencil takes max envelope
    auto const parallel_w = unionCouplingStencils(w_frame_a, w_frame_b);
    auto const * pw = std::get_if<WindowStencil>(&parallel_w);
    REQUIRE(pw != nullptr);
    CHECK_FALSE(pw->in_clock_ticks);
    CHECK(pw->past_extent == 3);
    CHECK(pw->future_extent == 4);
    CHECK_THAT(pw->noise_variance_gain, WithinAbs(0.5, 1e-12));
    CHECK_THAT(pw->second_moment_h2, WithinAbs(3.5, 1e-12));

    // IntervalWindowCoupling <-> ClockTicks WindowStencil composition and parallel union
    IntervalWindowCoupling const iv_a{
            .pre_offset_ticks = ClockTicks{300},
            .post_offset_ticks = ClockTicks{100}};
    WindowStencil const w_ticks{
            .past_extent = 50,
            .future_extent = 450,
            .in_clock_ticks = true};

    CHECK(composeCouplingStencils(iv_a, w_ticks) ==
          CouplingStencil{IntervalWindowCoupling{
                  .pre_offset_ticks = ClockTicks{350},
                  .post_offset_ticks = ClockTicks{550}}});
    CHECK(unionCouplingStencils(iv_a, w_ticks) ==
          CouplingStencil{IntervalWindowCoupling{
                  .pre_offset_ticks = ClockTicks{300},
                  .post_offset_ticks = ClockTicks{450}}});

    // Mixed frame-unit WindowStencil and tick-unit WindowStencil conservatively widens to GlobalMomentCoupling
    CHECK(std::holds_alternative<GlobalMomentCoupling>(
            composeCouplingStencils(w_frame_a, w_ticks)));
    CHECK(std::holds_alternative<GlobalMomentCoupling>(
            unionCouplingStencils(w_frame_a, w_ticks)));
}

/**
 * @file test_transform_coupling_catalog.test.cpp
 * @brief Verification of TransformCouplingCatalog built-in extractors, JSON parameter sensitivity,
 *        PointwiseCoupling fallback, and ElementRegistry consistency.
 */
#include "TransformsV2/core/TransformCouplingCatalog.hpp"

#include "Entity/Lineage/CouplingStencil.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <variant>

namespace {

using Neuralyzer::Entity::Lineage::CouplingStencil;
using Neuralyzer::Entity::Lineage::GlobalMomentCoupling;
using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
using Neuralyzer::Entity::Lineage::isAcausalStencil;
using Neuralyzer::Entity::Lineage::PointwiseCoupling;
using Neuralyzer::Entity::Lineage::WindowStencil;
using Neuralyzer::Transforms::V2::ElementRegistry;
using Neuralyzer::Transforms::V2::TransformCouplingCatalog;

}// namespace

TEST_CASE("TransformCouplingCatalog - Built-in TransformsV2 stencil resolution and parameter parsing",
          "[transforms_v2][lineage][coupling_stencil]") {
    using Catch::Matchers::WithinAbs;

    auto const & catalog = TransformCouplingCatalog::instance();

    // 1. Pointwise transforms default to PointwiseCoupling without per-algorithm boilerplate
    CHECK_FALSE(catalog.hasExtractor("CalculateMaskArea"));
    CHECK(std::holds_alternative<PointwiseCoupling>(
            catalog.resolveStencil("CalculateMaskArea", "{}")));
    CHECK(std::holds_alternative<PointwiseCoupling>(
            catalog.resolveStencil("MaskToLine", "{}")));

    // 2. AnalogDifference reflects method causality and window lag
    {
        auto const bwd = catalog.resolveStencil(
                "AnalogDifference",
                R"({"method":"Backward","window":4,"edge_policy":"Skip"})");
        auto const * ws_bwd = std::get_if<WindowStencil>(&bwd);
        REQUIRE(ws_bwd != nullptr);
        CHECK(ws_bwd->past_extent == 4);
        CHECK(ws_bwd->future_extent == 0);
        CHECK_FALSE(ws_bwd->in_clock_ticks);
        CHECK_FALSE(isAcausalStencil(bwd));
        CHECK_THAT(ws_bwd->noise_variance_gain, WithinAbs(2.0, 1e-12));

        auto const cen = catalog.resolveStencil(
                "AnalogDifference",
                R"({"method":"Central","window":2,"edge_policy":"Clamp"})");
        auto const * ws_cen = std::get_if<WindowStencil>(&cen);
        REQUIRE(ws_cen != nullptr);
        CHECK(ws_cen->past_extent == 2);
        CHECK(ws_cen->future_extent == 2);
        CHECK(isAcausalStencil(cen));
        CHECK_THAT(ws_cen->noise_variance_gain, WithinAbs(0.125, 1e-12));
    }

    // 3. TensorCentralDifference & TensorTemporalNeighbors
    {
        auto const tcd = catalog.resolveStencil("TensorCentralDifference", "{}");
        auto const * ws_tcd = std::get_if<WindowStencil>(&tcd);
        REQUIRE(ws_tcd != nullptr);
        CHECK(ws_tcd->past_extent == 1);
        CHECK(ws_tcd->future_extent == 1);
        CHECK(isAcausalStencil(tcd));

        CHECK(std::holds_alternative<PointwiseCoupling>(
                catalog.resolveStencil("TensorTemporalNeighbors", "{}")));

        auto const ttn = catalog.resolveStencil(
                "TensorTemporalNeighbors",
                R"({"lag_range":5,"lag_step":1,"lead_range":2,"lead_step":1})");
        auto const * ws_ttn = std::get_if<WindowStencil>(&ttn);
        REQUIRE(ws_ttn != nullptr);
        CHECK(ws_ttn->past_extent == 5);
        CHECK(ws_ttn->future_extent == 2);
        CHECK(isAcausalStencil(ttn));

        // Gap policy overrides on segmented window transforms
        auto const no_gaps = catalog.resolveStencil(
                "AnalogDifference",
                R"({"method":"Central","window":2,"gap_policy":{"respect_gaps":false}})");
        CHECK(std::holds_alternative<GlobalMomentCoupling>(no_gaps));

        auto const explicit_ticks = catalog.resolveStencil(
                "TensorCentralDifference",
                R"({"gap_policy":{"respect_gaps":true,"max_gap_ticks":25}})");
        auto const * ws_ticks = std::get_if<WindowStencil>(&explicit_ticks);
        REQUIRE(ws_ticks != nullptr);
        CHECK(ws_ticks->in_clock_ticks);
        CHECK(ws_ticks->past_extent == 25);
        CHECK(ws_ticks->future_extent == 25);

        auto const wide_mult = catalog.resolveStencil(
                "TensorTemporalNeighbors",
                R"({"lag_range":3,"lead_range":1,"gap_policy":{"respect_gaps":true,"cadence_multiplier":2.5}})");
        auto const * ws_wide = std::get_if<WindowStencil>(&wide_mult);
        REQUIRE(ws_wide != nullptr);
        CHECK_FALSE(ws_wide->in_clock_ticks);
        CHECK(ws_wide->past_extent == 6);
        CHECK(ws_wide->future_extent == 2);
    }

    // 4. ImputeShortGaps, SincInterpolation, AnalogEventThreshold, EventToInterval, SpikeWaveformExtraction
    {
        auto const imp_auto = catalog.resolveStencil("ImputeShortGaps", R"({"method":"Linear","max_bridge_ticks":0})");
        auto const * ws_imp_auto = std::get_if<WindowStencil>(&imp_auto);
        REQUIRE(ws_imp_auto != nullptr);
        CHECK_FALSE(ws_imp_auto->in_clock_ticks);
        CHECK(ws_imp_auto->past_extent == 2);
        CHECK(ws_imp_auto->future_extent == 2);

        auto const imp_zoh = catalog.resolveStencil(
                "ImputeShortGaps", R"({"method":"ZeroOrderHold","max_bridge_ticks":25})");
        auto const * ws_imp_zoh = std::get_if<WindowStencil>(&imp_zoh);
        REQUIRE(ws_imp_zoh != nullptr);
        CHECK(ws_imp_zoh->in_clock_ticks);
        CHECK(ws_imp_zoh->past_extent == 25);
        CHECK(ws_imp_zoh->future_extent == 0);
        CHECK_FALSE(isAcausalStencil(imp_zoh));

        auto const imp_cubic = catalog.resolveStencil(
                "TensorImputeShortGaps", R"({"method":"CubicSpline","max_bridge_ticks":15})");
        auto const * ws_imp_cubic = std::get_if<WindowStencil>(&imp_cubic);
        REQUIRE(ws_imp_cubic != nullptr);
        CHECK(ws_imp_cubic->in_clock_ticks);
        CHECK(ws_imp_cubic->past_extent == 30);
        CHECK(ws_imp_cubic->future_extent == 30);

        CHECK(std::holds_alternative<PointwiseCoupling>(
                catalog.resolveStencil("SincInterpolation", R"({"upsampling_factor":1,"kernel_half_width":12})")));

        auto const sinc = catalog.resolveStencil(
                "SincInterpolation",
                R"({"upsampling_factor":4,"kernel_half_width":12})");
        auto const * ws_sinc = std::get_if<WindowStencil>(&sinc);
        REQUIRE(ws_sinc != nullptr);
        CHECK_FALSE(ws_sinc->in_clock_ticks);
        CHECK(ws_sinc->past_extent == 12);
        CHECK(ws_sinc->future_extent == 12);

        auto const sinc_no_gaps = catalog.resolveStencil(
                "SincInterpolation",
                R"({"upsampling_factor":4,"kernel_half_width":8,"gap_policy":{"respect_gaps":false}})");
        CHECK(std::holds_alternative<GlobalMomentCoupling>(sinc_no_gaps));

        auto const sinc_ticks = catalog.resolveStencil(
                "SincInterpolation",
                R"({"upsampling_factor":4,"kernel_half_width":4,"gap_policy":{"respect_gaps":true,"max_gap_ticks":10}})");
        auto const * ws_sinc_ticks = std::get_if<WindowStencil>(&sinc_ticks);
        REQUIRE(ws_sinc_ticks != nullptr);
        CHECK(ws_sinc_ticks->in_clock_ticks);
        CHECK(ws_sinc_ticks->past_extent == 40);
        CHECK(ws_sinc_ticks->future_extent == 40);

        CHECK(std::holds_alternative<PointwiseCoupling>(
                catalog.resolveStencil("AnalogEventThreshold", R"({"lockout_time":0.0})")));
        auto const thr = catalog.resolveStencil(
                "AnalogEventThreshold",
                R"({"threshold_value":1.5,"direction":"positive","lockout_time":45.2})");
        auto const * gm_thr = std::get_if<GlobalMomentCoupling>(&thr);
        REQUIRE(gm_thr != nullptr);
        CHECK(gm_thr->couples_all_times);

        auto const iv_thr_zero = catalog.resolveStencil(
                "AnalogIntervalThreshold",
                R"({"threshold_value":1.0,"lockout_time":0.0,"min_duration":0.0})");
        auto const * gm_iv_zero = std::get_if<GlobalMomentCoupling>(&iv_thr_zero);
        REQUIRE(gm_iv_zero != nullptr);
        CHECK(gm_iv_zero->couples_all_times);

        auto const iv_thr = catalog.resolveStencil(
                "AnalogIntervalThreshold",
                R"({"threshold_value":1.0,"lockout_time":12.0,"min_duration":8.5})");
        auto const * gm_iv = std::get_if<GlobalMomentCoupling>(&iv_thr);
        REQUIRE(gm_iv != nullptr);
        CHECK(gm_iv->couples_all_times);

        auto const e2i = catalog.resolveStencil(
                "EventToInterval",
                R"({"pre_expansion":10,"post_expansion":25})");
        auto const * ws_e2i = std::get_if<WindowStencil>(&e2i);
        REQUIRE(ws_e2i != nullptr);
        CHECK(ws_e2i->past_extent == 10);
        CHECK(ws_e2i->future_extent == 25);

        // 0.5 ms pre + 1.0 ms post @ 30 kHz (OriginalEventTime, 0 search pad) -> 15 pre, 30 post samples
        auto const wf = catalog.resolveStencil(
                "SpikeWaveformExtraction",
                R"({"pre_window_ms":0.5,"post_window_ms":1.0,"alignment_mode":"OriginalEventTime","sampling_rate_hz":30000.0})");
        auto const * ws_wf = std::get_if<WindowStencil>(&wf);
        REQUIRE(ws_wf != nullptr);
        CHECK(ws_wf->past_extent == 15);
        CHECK(ws_wf->future_extent == 30);
    }

    // 5. Interval reductions & Global-moment transforms
    {
        CHECK(std::holds_alternative<IntervalWindowCoupling>(
                catalog.resolveStencil("AnalogIntervalReduction", "{}")));
        CHECK(std::holds_alternative<IntervalWindowCoupling>(
                catalog.resolveStencil("EventIntervalReduction", "{}")));

        auto const zsc = catalog.resolveStencil("ZScoreNormalizeV2", "{}");
        auto const * gm_z = std::get_if<GlobalMomentCoupling>(&zsc);
        REQUIRE(gm_z != nullptr);
        CHECK(gm_z->couples_all_times);
        CHECK(gm_z->estimated_dofs == 2U);

        auto const pca = catalog.resolveStencil("TensorPCA", R"({"n_components":6})");
        auto const * gm_pca = std::get_if<GlobalMomentCoupling>(&pca);
        REQUIRE(gm_pca != nullptr);
        CHECK(gm_pca->couples_all_times);
        CHECK(gm_pca->estimated_dofs == 6U);

        auto const prune = catalog.resolveStencil("PruneOverlappingIntervals", "{}");
        auto const * gm_prune = std::get_if<GlobalMomentCoupling>(&prune);
        REQUIRE(gm_prune != nullptr);
        CHECK(gm_prune->couples_all_times);
    }

    // 5b. Constant temporal shifts & alignment normalization (ClockTicks)
    {
        CHECK(std::holds_alternative<PointwiseCoupling>(
                catalog.resolveStencil("ShiftDigitalEventSeries", R"({"offset":0})")));

        auto const shift_pos = catalog.resolveStencil("ShiftDigitalEventSeries", R"({"offset":25})");
        auto const * ws_pos = std::get_if<WindowStencil>(&shift_pos);
        REQUIRE(ws_pos != nullptr);
        CHECK(ws_pos->in_clock_ticks);
        CHECK(ws_pos->past_extent == 25);
        CHECK(ws_pos->future_extent == 0);

        auto const shift_neg = catalog.resolveStencil("ShiftDigitalEventSeries", R"({"offset":-15})");
        auto const * ws_neg = std::get_if<WindowStencil>(&shift_neg);
        REQUIRE(ws_neg != nullptr);
        CHECK(ws_neg->in_clock_ticks);
        CHECK(ws_neg->past_extent == 0);
        CHECK(ws_neg->future_extent == 15);

        CHECK(std::holds_alternative<PointwiseCoupling>(
                catalog.resolveStencil("NormalizeDigitalEventSeriesRelative", R"({"alignment_time":0})")));

        auto const norm_pos = catalog.resolveStencil(
                "NormalizeDigitalEventSeriesRelative", R"({"alignment_time":40})");
        auto const * wn_pos = std::get_if<WindowStencil>(&norm_pos);
        REQUIRE(wn_pos != nullptr);
        CHECK(wn_pos->in_clock_ticks);
        CHECK(wn_pos->past_extent == 0);
        CHECK(wn_pos->future_extent == 40);

        auto const norm_neg = catalog.resolveStencil(
                "NormalizeDigitalEventSeriesRelative", R"({"alignment_time":-12})");
        auto const * wn_neg = std::get_if<WindowStencil>(&norm_neg);
        REQUIRE(wn_neg != nullptr);
        CHECK(wn_neg->in_clock_ticks);
        CHECK(wn_neg->past_extent == 12);
        CHECK(wn_neg->future_extent == 0);
    }

    // 6. Every element & container transform registered in ElementRegistry resolves cleanly
    auto const & elem_reg = ElementRegistry::instance();
    REQUIRE_FALSE(elem_reg.getAllTransformNames().empty());
    for (auto const & name: elem_reg.getAllTransformNames()) {
        CouplingStencil const s = catalog.resolveStencil(name, "{}");
        CHECK(s.index() < 4U);
    }

    auto const container_names = elem_reg.getAllContainerTransformNames();
    REQUIRE_FALSE(container_names.empty());
    CHECK(std::ranges::find(container_names, "AnalogEventThreshold") != container_names.end());
    CHECK(std::ranges::find(container_names, "PruneOverlappingIntervals") != container_names.end());
    CHECK(std::ranges::find(container_names, "ShiftDigitalEventSeries") != container_names.end());
    for (auto const & name: container_names) {
        CouplingStencil const s = catalog.resolveStencil(name, "{}");
        CHECK(s.index() < 4U);
    }

    // 7. Custom runtime registration override on local instance
    TransformCouplingCatalog local_catalog;
    local_catalog.registerExtractor("CustomSmooth", [](std::string_view) -> CouplingStencil {
        return WindowStencil::fromSymmetricBoxcar(5);
    });
    CHECK(local_catalog.hasExtractor("CustomSmooth"));
    auto const custom_s = local_catalog.resolveStencil("CustomSmooth");
    REQUIRE(std::holds_alternative<WindowStencil>(custom_s));
    CHECK(std::get<WindowStencil>(custom_s).past_extent == 5);
}

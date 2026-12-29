/**
 * @file IntervalMetric.test.cpp
 * @brief Catch2 unit tests for `IntervalMetric` (`ClockTicksInterval -> float`)
 */
#include "TransformsV2/algorithms/IntervalMetric/IntervalMetric.hpp"

#include "Entity/Lineage/CouplingStencil.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/algorithms/TickToInterval/TickToInterval.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <any>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

TEST_CASE("IntervalMetric - StartTick, EndTick, DurationTicks, and NaN sentinel safety",
          "[transforms][v2][element][interval_metric]") {
    using Catch::Matchers::WithinAbs;

    SECTION("Standard, negative-start, and zero-width intervals") {
        ClockTicksInterval const iv{ClockTicks{10000}, ClockTicks{90000}};
        CHECK_THAT(
                intervalMetric(iv, IntervalMetricParams{.metric = IntervalScalarMetric::StartTick}),
                WithinAbs(10000.0, 1e-5));
        CHECK_THAT(
                intervalMetric(iv, IntervalMetricParams{.metric = IntervalScalarMetric::EndTick}),
                WithinAbs(90000.0, 1e-5));
        CHECK_THAT(
                intervalMetric(iv, IntervalMetricParams{.metric = IntervalScalarMetric::DurationTicks}),
                WithinAbs(80000.0, 1e-5));

        ClockTicksInterval const signed_iv{ClockTicks{-100}, ClockTicks{250}};
        CHECK_THAT(
                intervalMetric(signed_iv, IntervalMetricParams{.metric = IntervalScalarMetric::StartTick}),
                WithinAbs(-100.0, 1e-5));
        CHECK_THAT(
                intervalMetric(signed_iv, IntervalMetricParams{.metric = IntervalScalarMetric::DurationTicks}),
                WithinAbs(350.0, 1e-5));

        ClockTicksInterval const point_iv{ClockTicks{500}, ClockTicks{500}};
        CHECK_THAT(
                intervalMetric(point_iv, IntervalMetricParams{.metric = IntervalScalarMetric::DurationTicks}),
                WithinAbs(0.0, 1e-5));
    }

    SECTION("Extreme valid 64-bit span computes duration without signed overflow") {
        ClockTicksInterval const wide{
                ClockTicks{std::numeric_limits<std::int64_t>::min() + 1},
                ClockTicks{std::numeric_limits<std::int64_t>::max()}};
        float const dur = intervalMetric(
                wide, IntervalMetricParams{.metric = IntervalScalarMetric::DurationTicks});
        CHECK(std::isfinite(dur));
        CHECK(dur > 0.0f);
    }

    SECTION("Inverted or unresolved sentinel intervals return quiet_NaN") {
        CHECK(std::isnan(intervalMetric(
                unresolvedClockTicksInterval(),
                IntervalMetricParams{.metric = IntervalScalarMetric::DurationTicks})));
        CHECK(std::isnan(intervalMetric(
                ClockTicksInterval{ClockTicks{900}, ClockTicks{100}},
                IntervalMetricParams{.metric = IntervalScalarMetric::StartTick})));
        CHECK(std::isnan(intervalMetric(
                ClockTicksInterval{
                        ClockTicks{std::numeric_limits<std::int64_t>::min()},
                        ClockTicks{0}},
                IntervalMetricParams{.metric = IntervalScalarMetric::EndTick})));
    }
}

TEST_CASE("IntervalMetric - Registry batch execution and JSON pipeline composition",
          "[transforms][v2][element][interval_metric]") {
    auto & reg = ElementRegistry::instance();
    REQUIRE(reg.hasTransform("IntervalMetric"));

    auto const pipe_res = Examples::loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
            { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 150, "post": 450 } },
            { "step_id": "dur",    "transform_name": "IntervalMetric", "parameters": { "metric": "DurationTicks" } }
        ]
    })");
    REQUIRE(pipe_res);
    REQUIRE(pipe_res.value().size() == 3U);

    ComputeContext const ctx;
    BatchVariant current_batch = std::vector<ClockTicksInterval>{
            ClockTicksInterval{ClockTicks{10000}, ClockTicks{90000}},
            ClockTicksInterval{ClockTicks{500}, ClockTicks{100}}};// row 1 inverted -> NaN
    for (std::size_t i = 0; i < pipe_res.value().size(); ++i) {
        auto const & step = pipe_res.value().getStep(i);
        auto const * meta = reg.getMetadata(step.transform_name);
        REQUIRE(meta != nullptr);
        auto step_exec = reg.createTypedExecutor(
                step.transform_name,
                TypeTriple{
                        .input_type = meta->input_type,
                        .output_type = meta->output_type,
                        .params_type = meta->params_type},
                step.params);
        REQUIRE(step_exec.has_value());
        BatchVariant next_batch;
        REQUIRE((*step_exec)->executeBatchErased(step.transform_name, current_batch, next_batch, ctx).has_value());
        current_batch = std::move(next_batch);
    }

    auto const & vals = std::get<std::vector<float>>(current_batch);
    REQUIRE(vals.size() == 2U);
    CHECK(vals[0] == 600.0f);
    CHECK(std::isnan(vals[1]));
}

TEST_CASE("IntervalMetric - JSON parameter validation and CouplingStencil composition",
          "[transforms][v2][element][interval_metric]") {
    auto const parsed = Examples::loadParametersFromJson<IntervalMetricParams>(
            R"({"metric": "StartTick"})");
    REQUIRE(parsed);
    CHECK(parsed.value().metric == IntervalScalarMetric::StartTick);

    CHECK_FALSE(Examples::loadParametersFromJson<IntervalMetricParams>(
            R"({"metric": "UnknownMetric"})"));

    using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
    auto const & catalog = TransformCouplingCatalog::instance();
    REQUIRE(catalog.hasExtractor("IntervalMetric"));

    auto const metric_stencil = catalog.resolveStencil("IntervalMetric", "{}");
    auto const * iv = std::get_if<IntervalWindowCoupling>(&metric_stencil);
    REQUIRE(iv != nullptr);
    CHECK(iv->pre_offset_ticks == ClockTicks{0});
    CHECK(iv->post_offset_ticks == ClockTicks{0});

    // Composing an upstream IntervalWindowCoupling with IntervalMetric preserves IntervalWindowCoupling
    auto const upstream = IntervalWindowCoupling{
            .pre_offset_ticks = ClockTicks{300},
            .post_offset_ticks = ClockTicks{30300}};
    auto const composed = composeCouplingStencils(upstream, metric_stencil);
    auto const * comp_iv = std::get_if<IntervalWindowCoupling>(&composed);
    REQUIRE(comp_iv != nullptr);
    CHECK(comp_iv->pre_offset_ticks == ClockTicks{300});
    CHECK(comp_iv->post_offset_ticks == ClockTicks{30300});
}

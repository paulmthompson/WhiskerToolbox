/**
 * @file TickToInterval.test.cpp
 * @brief Catch2 unit tests for `TickToInterval` (`ClockTicks -> ClockTicksInterval`)
 */
#include "TransformsV2/algorithms/TickToInterval/TickToInterval.hpp"

#include "Entity/Lineage/CouplingStencil.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <any>
#include <cstdint>
#include <limits>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

TEST_CASE("TickToInterval - Symmetric, asymmetric, overflow-clamped, and inverted windows",
          "[transforms][v2][element][tick_to_interval]") {
    ClockTicks const t{10000};

    SECTION("Symmetric, zero-width, and one-sided asymmetric windows") {
        CHECK(tickToInterval(t, TickToIntervalParams{.pre = ClockTicks{300}, .post = ClockTicks{300}}) ==
              ClockTicksInterval{ClockTicks{9700}, ClockTicks{10300}});

        CHECK(tickToInterval(t, TickToIntervalParams{}) ==
              ClockTicksInterval{ClockTicks{10000}, ClockTicks{10000}});

        // Purely future window [t + 100, t + 500] via pre = -100, post = 500
        CHECK(tickToInterval(t, TickToIntervalParams{.pre = ClockTicks{-100}, .post = ClockTicks{500}}) ==
              ClockTicksInterval{ClockTicks{10100}, ClockTicks{10500}});

        // Purely past window [t - 500, t - 100] via pre = 500, post = -100
        CHECK(tickToInterval(t, TickToIntervalParams{.pre = ClockTicks{500}, .post = ClockTicks{-100}}) ==
              ClockTicksInterval{ClockTicks{9500}, ClockTicks{9900}});
    }

    SECTION("Endpoint arithmetic clamps cleanly without signed int64_t overflow") {
        constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
        constexpr std::int64_t kMinValid = std::numeric_limits<std::int64_t>::min() + 1;

        CHECK(tickToInterval(
                      ClockTicks{kMax - 50},
                      TickToIntervalParams{.pre = ClockTicks{100}, .post = ClockTicks{500}}) ==
              ClockTicksInterval{ClockTicks{kMax - 150}, ClockTicks{kMax}});

        CHECK(tickToInterval(
                      ClockTicks{kMinValid + 50},
                      TickToIntervalParams{.pre = ClockTicks{500}, .post = ClockTicks{100}}) ==
              ClockTicksInterval{ClockTicks{kMinValid}, ClockTicks{kMinValid + 150}});

        // Negative span at int64_t::max() still returns inverted sentinel rather than clamping both to kMax
        auto const inv_at_max = tickToInterval(
                ClockTicks{kMax},
                TickToIntervalParams{.pre = ClockTicks{-500}, .post = ClockTicks{100}});
        CHECK(inv_at_max.start > inv_at_max.end);
    }

    SECTION("Unresolved sentinel tick or negative window span returns inverted sentinel") {
        auto const from_unresolved = tickToInterval(
                unresolvedIntervalTick(),
                TickToIntervalParams{.pre = ClockTicks{300}, .post = ClockTicks{300}});
        CHECK(from_unresolved == unresolvedClockTicksInterval());
        CHECK(from_unresolved.start > from_unresolved.end);

        auto const neg_span = tickToInterval(
                t,
                TickToIntervalParams{.pre = ClockTicks{-200}, .post = ClockTicks{100}});
        CHECK(neg_span == unresolvedClockTicksInterval());
        CHECK(neg_span.start > neg_span.end);
    }
}

TEST_CASE("TickToInterval - Registry batch execution and IntervalToTick pipeline composition",
          "[transforms][v2][element][tick_to_interval]") {
    auto & reg = ElementRegistry::instance();
    REQUIRE(reg.hasTransform("TickToInterval"));

    // Out-of-order and duplicate ticks stay in exact row order without interval sorting/merging
    BatchVariant const in_ticks = std::vector<ClockTicks>{
            ClockTicks{120000},
            ClockTicks{70000},
            ClockTicks{70000}};

    auto exec = reg.createTypedExecutor(
            "TickToInterval",
            TypeTriple{
                    .input_type = typeid(ClockTicks),
                    .output_type = typeid(ClockTicksInterval),
                    .params_type = typeid(TickToIntervalParams)},
            std::any{TickToIntervalParams{.pre = ClockTicks{300}, .post = ClockTicks{300}}});
    REQUIRE(exec.has_value());
    REQUIRE(*exec != nullptr);

    BatchVariant out_batch;
    ComputeContext const ctx;
    auto const res = (*exec)->executeBatchErased("TickToInterval", in_ticks, out_batch, ctx);
    REQUIRE(res.has_value());

    auto const & windows = std::get<std::vector<ClockTicksInterval>>(out_batch);
    REQUIRE(windows.size() == 3U);
    CHECK(windows[0] == ClockTicksInterval{ClockTicks{119700}, ClockTicks{120300}});
    CHECK(windows[1] == ClockTicksInterval{ClockTicks{69700}, ClockTicks{70300}});
    CHECK(windows[2] == ClockTicksInterval{ClockTicks{69700}, ClockTicks{70300}});

    // Multi-step JSON pipeline: IntervalToTick(End, +30000) -> TickToInterval(pre=300, post=300)
    auto const pipe_res = Examples::loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 30000 } },
            { "step_id": "window", "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
    })");
    REQUIRE(pipe_res);
    REQUIRE(pipe_res.value().size() == 2U);

    BatchVariant current_batch = std::vector<ClockTicksInterval>{
            ClockTicksInterval{ClockTicks{10000}, ClockTicks{90000}},
            ClockTicksInterval{ClockTicks{20000}, ClockTicks{40000}}};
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
    auto const & out_windows = std::get<std::vector<ClockTicksInterval>>(current_batch);
    REQUIRE(out_windows.size() == 2U);
    CHECK(out_windows[0] == ClockTicksInterval{ClockTicks{119700}, ClockTicks{120300}});
    CHECK(out_windows[1] == ClockTicksInterval{ClockTicks{69700}, ClockTicks{70300}});
}

TEST_CASE("TickToInterval - JSON deserialization, schema annotation, and CouplingStencil",
          "[transforms][v2][element][tick_to_interval]") {
    auto const parsed = Examples::loadParametersFromJson<TickToIntervalParams>(
            R"({"pre": 150, "post": 450})");
    REQUIRE(parsed);
    CHECK(parsed.value().pre == ClockTicks{150});
    CHECK(parsed.value().post == ClockTicks{450});

    auto const * schema = ElementRegistry::instance().getParameterSchema("TickToInterval");
    REQUIRE(schema != nullptr);
    auto const * pre_fd = schema->field("pre");
    auto const * post_fd = schema->field("post");
    REQUIRE(pre_fd != nullptr);
    REQUIRE(post_fd != nullptr);
    CHECK(pre_fd->type_name == "int");
    CHECK(post_fd->type_name == "int");

    using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
    using Neuralyzer::Entity::Lineage::PointwiseCoupling;
    using Neuralyzer::Entity::Lineage::WindowStencil;

    auto const & catalog = TransformCouplingCatalog::instance();
    REQUIRE(catalog.hasExtractor("TickToInterval"));

    CHECK(std::holds_alternative<PointwiseCoupling>(
            catalog.resolveStencil("TickToInterval", R"({"pre":0,"post":0})")));

    auto const sym = catalog.resolveStencil("TickToInterval", R"({"pre":300,"post":300})");
    auto const * ws = std::get_if<WindowStencil>(&sym);
    REQUIRE(ws != nullptr);
    CHECK(ws->in_clock_ticks);
    CHECK(ws->past_extent == 300);
    CHECK(ws->future_extent == 300);

    // Purely future window [t + 100, t + 500] -> past_extent = 0, future_extent = 500
    auto const fut_only = catalog.resolveStencil("TickToInterval", R"({"pre":-100,"post":500})");
    auto const * ws_fut = std::get_if<WindowStencil>(&fut_only);
    REQUIRE(ws_fut != nullptr);
    CHECK(ws_fut->in_clock_ticks);
    CHECK(ws_fut->past_extent == 0);
    CHECK(ws_fut->future_extent == 500);

    // Composed IntervalToTick(End, +30000) + TickToInterval(300, 300) -> IntervalWindowCoupling{300, 30300}
    auto const iv_stencil = catalog.resolveStencil("IntervalToTick", R"({"anchor":"End","offset":30000})");
    auto const composed = composeCouplingStencils(iv_stencil, sym);
    auto const * comp_iv = std::get_if<IntervalWindowCoupling>(&composed);
    REQUIRE(comp_iv != nullptr);
    CHECK(comp_iv->pre_offset_ticks == ClockTicks{300});
    CHECK(comp_iv->post_offset_ticks == ClockTicks{30300});
}

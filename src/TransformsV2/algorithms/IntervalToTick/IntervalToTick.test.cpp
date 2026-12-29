/**
 * @file IntervalToTick.test.cpp
 * @brief Catch2 unit tests for `IntervalToTick` (`ClockTicksInterval -> ClockTicks`)
 */
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"

#include "Entity/Lineage/CouplingStencil.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/io/ParameterIO.hpp"

#include <catch2/catch_test_macros.hpp>

#include <any>
#include <cstdint>
#include <limits>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

TEST_CASE("IntervalToTick - Anchor extraction, signed offsets, and overflow safety",
          "[transforms][v2][element][interval_to_tick]") {
    ClockTicksInterval const iv{ClockTicks{10000}, ClockTicks{90000}};

    SECTION("Start, End, and Center anchors with positive and negative offsets") {
        CHECK(intervalToTick(iv, IntervalToTickParams{.anchor = IntervalAnchor::Start}) ==
              ClockTicks{10000});
        CHECK(intervalToTick(
                      iv,
                      IntervalToTickParams{.anchor = IntervalAnchor::Start, .offset = ClockTicks{-300}}) ==
              ClockTicks{9700});
        CHECK(intervalToTick(
                      iv,
                      IntervalToTickParams{.anchor = IntervalAnchor::End, .offset = ClockTicks{30000}}) ==
              ClockTicks{120000});
        CHECK(intervalToTick(iv, IntervalToTickParams{.anchor = IntervalAnchor::Center}) ==
              ClockTicks{50000});
    }

    SECTION("Odd-duration intervals and large int64_t midpoints do not overflow") {
        ClockTicksInterval const odd{ClockTicks{0}, ClockTicks{101}};
        CHECK(intervalToTick(odd, IntervalToTickParams{.anchor = IntervalAnchor::Center}) ==
              ClockTicks{50});

        constexpr std::int64_t kLarge = std::numeric_limits<std::int64_t>::max() - 100;
        ClockTicksInterval const high{ClockTicks{kLarge}, ClockTicks{kLarge + 80}};
        CHECK(intervalToTick(high, IntervalToTickParams{.anchor = IntervalAnchor::Center}) ==
              ClockTicks{kLarge + 40});
        CHECK(intervalToTick(
                      high,
                      IntervalToTickParams{.anchor = IntervalAnchor::End, .offset = ClockTicks{500}}) ==
              ClockTicks{std::numeric_limits<std::int64_t>::max()});
    }

    SECTION("Inverted intervals return sentinel unresolvedIntervalTick()") {
        ClockTicksInterval const inverted{ClockTicks{500}, ClockTicks{100}};
        CHECK(intervalToTick(inverted, IntervalToTickParams{}) == unresolvedIntervalTick());
    }
}

TEST_CASE("IntervalToTick - Registry batch execution preserves row order and duplicates",
          "[transforms][v2][element][interval_to_tick]") {
    auto & reg = ElementRegistry::instance();
    REQUIRE(reg.hasTransform("IntervalToTick"));

    // Overlapping trials whose End anchors are out-of-order (90000 then 40000) and duplicate (40000 twice)
    BatchVariant const in_batch = std::vector<ClockTicksInterval>{
            ClockTicksInterval{ClockTicks{10000}, ClockTicks{90000}},
            ClockTicksInterval{ClockTicks{20000}, ClockTicks{40000}},
            ClockTicksInterval{ClockTicks{25000}, ClockTicks{40000}}};

    auto exec = reg.createTypedExecutor(
            "IntervalToTick",
            TypeTriple{
                    .input_type = typeid(ClockTicksInterval),
                    .output_type = typeid(ClockTicks),
                    .params_type = typeid(IntervalToTickParams)},
            std::any{IntervalToTickParams{.anchor = IntervalAnchor::End, .offset = ClockTicks{30000}}});
    REQUIRE(exec.has_value());
    REQUIRE(*exec != nullptr);

    BatchVariant out_batch;
    ComputeContext const ctx;
    auto const res = (*exec)->executeBatchErased("IntervalToTick", in_batch, out_batch, ctx);
    REQUIRE(res.has_value());

    auto const & ticks = std::get<std::vector<ClockTicks>>(out_batch);
    REQUIRE(ticks.size() == 3U);
    CHECK(ticks[0] == ClockTicks{120000});
    CHECK(ticks[1] == ClockTicks{70000});
    CHECK(ticks[2] == ClockTicks{70000});
}

TEST_CASE("IntervalToTick - JSON deserialization, schema annotation, and CouplingStencil",
          "[transforms][v2][element][interval_to_tick]") {
    auto const parsed = Examples::loadParametersFromJson<IntervalToTickParams>(
            R"({"anchor": "End", "offset": 30000})");
    REQUIRE(parsed);
    CHECK(parsed.value().anchor == IntervalAnchor::End);
    CHECK(parsed.value().offset == ClockTicks{30000});

    CHECK_FALSE(Examples::loadParametersFromJson<IntervalToTickParams>(
            R"({"anchor": "Middle", "offset": 0})"));

    auto const * schema = ElementRegistry::instance().getParameterSchema("IntervalToTick");
    REQUIRE(schema != nullptr);
    auto const * offset_fd = schema->field("offset");
    REQUIRE(offset_fd != nullptr);
    CHECK(offset_fd->type_name == "int");

    using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
    auto const & catalog = TransformCouplingCatalog::instance();
    REQUIRE(catalog.hasExtractor("IntervalToTick"));

    auto const fwd = catalog.resolveStencil("IntervalToTick", R"({"anchor":"End","offset":30000})");
    auto const * fwd_iv = std::get_if<IntervalWindowCoupling>(&fwd);
    REQUIRE(fwd_iv != nullptr);
    CHECK(fwd_iv->pre_offset_ticks == ClockTicks{0});
    CHECK(fwd_iv->post_offset_ticks == ClockTicks{30000});

    auto const bwd = catalog.resolveStencil("IntervalToTick", R"({"anchor":"Start","offset":-500})");
    auto const * bwd_iv = std::get_if<IntervalWindowCoupling>(&bwd);
    REQUIRE(bwd_iv != nullptr);
    CHECK(bwd_iv->pre_offset_ticks == ClockTicks{500});
    CHECK(bwd_iv->post_offset_ticks == ClockTicks{0});
}

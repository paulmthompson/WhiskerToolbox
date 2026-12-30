/**
 * @file SampleAtTick.test.cpp
 * @brief Catch2 unit tests for `SampleAtTick` (`ClockTicks -> float`)
 */
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/lines.hpp"
#include "DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Lines/Line_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

TEST_CASE("SampleAtTick - Strictly causal preceding AnalogTimeSeries lookup and bounds safety",
          "[transforms][v2][element][sample_at_tick]") {
    DataManager dm;
    auto const lfp_tf = std::make_shared<TimeFrame>(std::vector<int>{100, 1000, 2000, 3000});
    REQUIRE(dm.setTime(TimeKey("lfp_clk"), lfp_tf, true));

    // Dense samples at ticks {100, 1000, 2000, 3000} -> values {10, 20, 30, 40}
    auto lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{10.0f, 20.0f, 30.0f, 40.0f}, 4U);
    dm.setData<AnalogTimeSeries>("lfp", lfp, TimeKey("lfp_clk"));

    // Sparse samples only at frame 0 (tick 100 -> 100.0f) and frame 3 (tick 3000 -> 400.0f)
    auto sparse_lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<std::pair<TimeFrameIndex, float>>{
                    {TimeFrameIndex{0}, 100.0f},
                    {TimeFrameIndex{3}, 400.0f}});
    dm.setData<AnalogTimeSeries>("sparse_lfp", sparse_lfp, TimeKey("lfp_clk"));

    ComputeContext ctx;
    ctx.payload_provider = &dm;
    ctx.entity_registry = dm.getEntityRegistry();

    SECTION("Exact matches and sub-sample queries return strictly preceding sample (never future nearest-neighbor)") {
        SampleAtTickParams const p{.source_key = "lfp"};
        CHECK(sampleAtTick(ClockTicks{100}, p, ctx) == 10.0f);
        // Tick 999 is 1 tick before 1000 (much closer to 1000 than 100), yet strictly causal returns 10.0f!
        CHECK(sampleAtTick(ClockTicks{999}, p, ctx) == 10.0f);
        CHECK(sampleAtTick(ClockTicks{1000}, p, ctx) == 20.0f);
        CHECK(sampleAtTick(ClockTicks{1999}, p, ctx) == 20.0f);
        CHECK(sampleAtTick(ClockTicks{3000}, p, ctx) == 40.0f);

        // Signed offset shifts query timestamp before causal lookup
        CHECK(sampleAtTick(
                      ClockTicks{1000},
                      SampleAtTickParams{.source_key = "lfp", .offset = ClockTicks{-1}},
                      ctx) == 10.0f);
        CHECK(sampleAtTick(
                      ClockTicks{1000},
                      SampleAtTickParams{.source_key = "lfp", .offset = ClockTicks{1000}},
                      ctx) == 30.0f);
    }

    SECTION("Sparse TimeIndexStorage searches actual stored samples rather than unpopulated clock frames") {
        SampleAtTickParams const sp{.source_key = "sparse_lfp"};
        // Frame 2 on lfp_clk is tick 2000, but sparse_lfp has no sample at frame 1 or 2 -> preceding is frame 0 (100.0f)
        CHECK(sampleAtTick(ClockTicks{2500}, sp, ctx) == 100.0f);
        CHECK(sampleAtTick(ClockTicks{3000}, sp, ctx) == 400.0f);
    }

    SECTION("Out-of-bounds (< first_tick or > last_tick), unresolved sentinel, and missing target return quiet_NaN") {
        SampleAtTickParams const p{.source_key = "lfp"};
        CHECK(std::isnan(sampleAtTick(ClockTicks{99}, p, ctx)));
        CHECK(std::isnan(sampleAtTick(ClockTicks{3001}, p, ctx)));
        CHECK(std::isnan(sampleAtTick(unresolvedIntervalTick(), p, ctx)));
        CHECK(std::isnan(sampleAtTick(
                ClockTicks{1000}, SampleAtTickParams{.source_key = "missing"}, ctx)));
    }

    SECTION("resolved_source_id survives RenameData and reads OverlayPayloadProvider revisions") {
        auto hosted_lfp = dm.getData<AnalogTimeSeries>("lfp");
        EntityId const lfp_id = hosted_lfp->containerId();
        SampleAtTickParams const bound{
                .source_key = "lfp",
                .resolved_source_id = lfp_id.id,
                .offset = ClockTicks{0}};

        REQUIRE(dm.getEntityRegistry()->renameContainer(lfp_id, "renamed_lfp", NotifyObservers::No));
        CHECK(sampleAtTick(ClockTicks{1500}, bound, ctx) == 20.0f);

        auto overlay_lfp = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{11.0f, 22.0f, 33.0f, 44.0f}, 4U);
        overlay_lfp->setTimeFrame(lfp_tf);
        OverlayPayloadProvider overlay(&dm);
        overlay.putPayload(
                VersionedEntityId{.id = lfp_id, .version = hosted_lfp->version() + 1U},
                DataTypeVariant{overlay_lfp});

        ComputeContext overlay_ctx;
        overlay_ctx.payload_provider = &overlay;
        CHECK(sampleAtTick(ClockTicks{1500}, bound, overlay_ctx) == 22.0f);
    }
}

TEST_CASE("SampleAtTick - Multi-clock EntityTimestamp -> SampleAtTick batch pipeline",
          "[transforms][v2][element][sample_at_tick]") {
    DataManager dm;
    auto const camera_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000});
    auto const ephys_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 400, 800, 1200, 1600, 2000, 2400});
    REQUIRE(dm.setTime(TimeKey("camera_clk"), camera_tf, true));
    REQUIRE(dm.setTime(TimeKey("ephys_clk"), ephys_tf, true));

    dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera_clk"));
    auto hosted_lines = dm.getData<LineData>("whiskers");
    hosted_lines->addAtTime(ClockTicks{1000}, Line2D{{0.0f, 0.0f}, {1.0f, 1.0f}}, NotifyObservers::No);
    hosted_lines->addAtTime(ClockTicks{2000}, Line2D{{2.0f, 2.0f}, {3.0f, 3.0f}}, NotifyObservers::No);
    hosted_lines->addAtTime(ClockTicks{3000}, Line2D{{4.0f, 4.0f}, {5.0f, 5.0f}}, NotifyObservers::No);
    EntityId const e_1000 = *hosted_lines->getEntityIdsAtTime(ClockTicks{1000}).begin();
    EntityId const e_2000 = *hosted_lines->getEntityIdsAtTime(ClockTicks{2000}).begin();
    EntityId const e_3000 = *hosted_lines->getEntityIdsAtTime(ClockTicks{3000}).begin();

    auto lfp = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{0.0f, 4.0f, 8.0f, 12.0f, 16.0f, 20.0f, 24.0f}, 7U);
    dm.setData<AnalogTimeSeries>("lfp", lfp, TimeKey("ephys_clk"));

    auto & reg = ElementRegistry::instance();
    REQUIRE(reg.hasTransform("SampleAtTick"));

    auto const pipe_res = Examples::loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "ts",     "transform_name": "EntityTimestamp", "parameters": { "offset": 0 } },
            { "step_id": "sample", "transform_name": "SampleAtTick",    "parameters": { "source_key": "lfp", "offset": 0 } }
        ]
    })");
    REQUIRE(pipe_res);

    ComputeContext ctx;
    ctx.payload_provider = &dm;
    ctx.entity_registry = dm.getEntityRegistry();

    BatchVariant current_batch = std::vector<EntityId>{e_1000, e_2000, e_3000};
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
    REQUIRE(vals.size() == 3U);
    CHECK(vals[0] == 8.0f);    // tick 1000 -> preceding on ephys_clk is tick 800 (8.0f, NOT future 1200!)
    CHECK(vals[1] == 20.0f);   // tick 2000 -> exact match on ephys_clk is tick 2000 (20.0f)
    CHECK(std::isnan(vals[2]));// tick 3000 > last_tick (2400) -> NaN
}

TEST_CASE("SampleAtTick - JSON deserialization, schema annotation, and CouplingStencil",
          "[transforms][v2][element][sample_at_tick]") {
    auto const parsed = Examples::loadParametersFromJson<SampleAtTickParams>(
            R"({"source_key": "lfp", "offset": -150})");
    REQUIRE(parsed);
    CHECK(parsed.value().source_key == "lfp");
    CHECK(parsed.value().resolved_source_id == 0U);
    CHECK(parsed.value().offset == ClockTicks{-150});

    auto const * schema = ElementRegistry::instance().getParameterSchema("SampleAtTick");
    REQUIRE(schema != nullptr);
    auto const * offset_fd = schema->field("offset");
    auto const * resolved_fd = schema->field("resolved_source_id");
    REQUIRE(offset_fd != nullptr);
    REQUIRE(resolved_fd != nullptr);
    CHECK(offset_fd->type_name == "int");
    CHECK(resolved_fd->is_hidden);
    CHECK(resolved_fd->is_advanced);

    using Neuralyzer::Entity::Lineage::PointwiseCoupling;
    using Neuralyzer::Entity::Lineage::WindowStencil;
    auto const & catalog = TransformCouplingCatalog::instance();
    REQUIRE(catalog.hasExtractor("SampleAtTick"));

    CHECK(std::holds_alternative<PointwiseCoupling>(
            catalog.resolveStencil("SampleAtTick", R"({"source_key":"lfp","offset":0})")));

    auto const fwd = catalog.resolveStencil("SampleAtTick", R"({"source_key":"lfp","offset":250})");
    auto const * ws_fwd = std::get_if<WindowStencil>(&fwd);
    REQUIRE(ws_fwd != nullptr);
    CHECK(ws_fwd->in_clock_ticks);
    CHECK(ws_fwd->past_extent == 0);
    CHECK(ws_fwd->future_extent == 250);

    auto const bwd = catalog.resolveStencil("SampleAtTick", R"({"source_key":"lfp","offset":-150})");
    auto const * ws_bwd = std::get_if<WindowStencil>(&bwd);
    REQUIRE(ws_bwd != nullptr);
    CHECK(ws_bwd->in_clock_ticks);
    CHECK(ws_bwd->past_extent == 150);
    CHECK(ws_bwd->future_extent == 0);
}

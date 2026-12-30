/**
 * @file EntityTimestamp.test.cpp
 * @brief Catch2 unit tests for `EntityTimestamp` (`EntityId -> ClockTicks`)
 */
#include "TransformsV2/algorithms/EntityTimestamp/EntityTimestamp.hpp"

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

TEST_CASE("EntityTimestamp - Resolves spatial and digital entities to physical ClockTicks across clocks and overlays",
          "[transforms][v2][element][entity_timestamp]") {
    DataManager dm;
    auto const camera_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000, 4000});
    auto const ephys_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 250, 500, 1250});
    REQUIRE(dm.setTime(TimeKey("camera_clk"), camera_tf, true));
    REQUIRE(dm.setTime(TimeKey("ephys_clk"), ephys_tf, true));

    dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera_clk"));
    auto hosted_lines = dm.getData<LineData>("whiskers");
    REQUIRE(hosted_lines != nullptr);
    hosted_lines->addAtTime(ClockTicks{2000}, Line2D{{1.0f, 1.0f}, {5.0f, 5.0f}}, NotifyObservers::No);
    EntityId const line_id = *hosted_lines->getEntityIdsAtTime(ClockTicks{2000}).begin();

    dm.setData<MaskData>("masks", std::make_shared<MaskData>(), TimeKey("camera_clk"));
    auto hosted_masks = dm.getData<MaskData>("masks");
    hosted_masks->addAtTime(ClockTicks{3000}, Mask2D{{Point2D<uint32_t>{2U, 3U}}}, NotifyObservers::No);
    EntityId const mask_id = *hosted_masks->getEntityIdsAtTime(ClockTicks{3000}).begin();

    dm.setData<PointData>("keypoints", std::make_shared<PointData>(), TimeKey("camera_clk"));
    auto hosted_pts = dm.getData<PointData>("keypoints");
    hosted_pts->addAtTime(ClockTicks{1000}, Point2D<float>{4.0f, 8.0f}, NotifyObservers::No);
    EntityId const point_id = *hosted_pts->getEntityIdsAtTime(ClockTicks{1000}).begin();

    auto events = std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{TimeFrameIndex{4}});
    dm.setData<DigitalEventSeries>("stim", events, TimeKey("ephys_clk"));
    EntityId const event_id = dm.getData<DigitalEventSeries>("stim")->view()[0].id();

    auto intervals = std::make_shared<DigitalIntervalSeries>(
            std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{3}}});
    dm.setData<DigitalIntervalSeries>("trials", intervals, TimeKey("camera_clk"));
    EntityId const interval_id = dm.getData<DigitalIntervalSeries>("trials")->view()[0].id();

    ComputeContext ctx;
    ctx.payload_provider = &dm;
    ctx.entity_registry = dm.getEntityRegistry();

    SECTION("Live Line, Mask, Point, Event, and Interval entities resolve with signed offsets") {
        CHECK(entityTimestamp(line_id, EntityTimestampParams{}, ctx) == ClockTicks{2000});
        CHECK(entityTimestamp(line_id, EntityTimestampParams{.offset = ClockTicks{350}}, ctx) ==
              ClockTicks{2350});
        CHECK(entityTimestamp(line_id, EntityTimestampParams{.offset = ClockTicks{-500}}, ctx) ==
              ClockTicks{1500});
        CHECK(entityTimestamp(mask_id, EntityTimestampParams{}, ctx) == ClockTicks{3000});
        CHECK(entityTimestamp(point_id, EntityTimestampParams{}, ctx) == ClockTicks{1000});
        CHECK(entityTimestamp(event_id, EntityTimestampParams{}, ctx) == ClockTicks{1250});
        CHECK(entityTimestamp(interval_id, EntityTimestampParams{}, ctx) == ClockTicks{1000});
    }

    SECTION("OverlayPayloadProvider clock perturbation is reflected without mutating DataManager") {
        EntityId const camera_clock_id = dm.resolveTimeKey(TimeKey("camera_clk"));
        REQUIRE(camera_clock_id.isValid());

        OverlayPayloadProvider overlay(&dm);
        overlay.putClock(
                camera_clock_id,
                std::make_shared<TimeFrame>(std::vector<int>{0, 1050, 2075, 3100, 4125}));

        ComputeContext overlay_ctx;
        overlay_ctx.payload_provider = &overlay;
        CHECK(entityTimestamp(line_id, EntityTimestampParams{}, overlay_ctx) == ClockTicks{2075});
        CHECK(entityTimestamp(line_id, EntityTimestampParams{}, ctx) == ClockTicks{2000});
    }

    SECTION("Null provider, null/unknown IDs, container/clock IDs, and tombstoned entities return unresolved sentinel") {
        ComputeContext const empty_ctx;
        CHECK(entityTimestamp(line_id, EntityTimestampParams{}, empty_ctx) ==
              unresolvedIntervalTick());
        CHECK(entityTimestamp(EntityId{0}, EntityTimestampParams{}, ctx) ==
              unresolvedIntervalTick());
        CHECK(entityTimestamp(EntityId{999999}, EntityTimestampParams{}, ctx) ==
              unresolvedIntervalTick());
        CHECK(entityTimestamp(hosted_lines->containerId(), EntityTimestampParams{}, ctx) ==
              unresolvedIntervalTick());
        CHECK(entityTimestamp(dm.resolveTimeKey(TimeKey("camera_clk")), EntityTimestampParams{}, ctx) ==
              unresolvedIntervalTick());

        REQUIRE(hosted_lines->clearByEntityIdsWithReceipt({line_id}, NotifyObservers::No).removed_count == 1U);
        CHECK(entityTimestamp(line_id, EntityTimestampParams{}, ctx) == unresolvedIntervalTick());
    }
}

TEST_CASE("EntityTimestamp - BatchVariant execution and JSON pipeline composition to float",
          "[transforms][v2][element][entity_timestamp]") {
    DataManager dm;
    REQUIRE(dm.setTime(
            TimeKey("camera_clk"),
            std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000}),
            true));

    dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera_clk"));
    auto hosted_lines = dm.getData<LineData>("whiskers");
    hosted_lines->addAtTime(ClockTicks{1000}, Line2D{{0.0f, 0.0f}, {1.0f, 1.0f}}, NotifyObservers::No);
    hosted_lines->addAtTime(ClockTicks{3000}, Line2D{{2.0f, 2.0f}, {3.0f, 3.0f}}, NotifyObservers::No);
    EntityId const e1 = *hosted_lines->getEntityIdsAtTime(ClockTicks{1000}).begin();
    EntityId const e3 = *hosted_lines->getEntityIdsAtTime(ClockTicks{3000}).begin();

    auto & reg = ElementRegistry::instance();
    REQUIRE(reg.hasTransform("EntityTimestamp"));

    // 3-step pipeline: EntityTimestamp(+200) -> TickToInterval(pre=100, post=400) -> IntervalMetric(StartTick)
    auto const pipe_res = Examples::loadPipelineFromJson(R"({
        "steps": [
            { "step_id": "ts",  "transform_name": "EntityTimestamp", "parameters": { "offset": 200 } },
            { "step_id": "win", "transform_name": "TickToInterval",  "parameters": { "pre": 100, "post": 400 } },
            { "step_id": "st",  "transform_name": "IntervalMetric",  "parameters": { "metric": "StartTick" } }
        ]
    })");
    REQUIRE(pipe_res);
    REQUIRE(pipe_res.value().size() == 3U);

    ComputeContext ctx;
    ctx.payload_provider = &dm;

    BatchVariant current_batch = std::vector<EntityId>{e3, EntityId{0}, e1};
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

    auto const & starts = std::get<std::vector<float>>(current_batch);
    REQUIRE(starts.size() == 3U);
    // e3 (3000) + 200 - 100 = 3100; EntityId{0} -> NaN; e1 (1000) + 200 - 100 = 1100
    CHECK(starts[0] == 3100.0f);
    CHECK(std::isnan(starts[1]));
    CHECK(starts[2] == 1100.0f);
}

TEST_CASE("EntityTimestamp - JSON deserialization, schema annotation, and CouplingStencil",
          "[transforms][v2][element][entity_timestamp]") {
    auto const parsed = Examples::loadParametersFromJson<EntityTimestampParams>(
            R"({"offset": -250})");
    REQUIRE(parsed);
    CHECK(parsed.value().offset == ClockTicks{-250});

    auto const * schema = ElementRegistry::instance().getParameterSchema("EntityTimestamp");
    REQUIRE(schema != nullptr);
    auto const * offset_fd = schema->field("offset");
    REQUIRE(offset_fd != nullptr);
    CHECK(offset_fd->type_name == "int");

    using Neuralyzer::Entity::Lineage::PointwiseCoupling;
    using Neuralyzer::Entity::Lineage::WindowStencil;
    auto const & catalog = TransformCouplingCatalog::instance();
    REQUIRE(catalog.hasExtractor("EntityTimestamp"));

    CHECK(std::holds_alternative<PointwiseCoupling>(
            catalog.resolveStencil("EntityTimestamp", R"({"offset":0})")));

    auto const fwd = catalog.resolveStencil("EntityTimestamp", R"({"offset":5000})");
    auto const * ws_fwd = std::get_if<WindowStencil>(&fwd);
    REQUIRE(ws_fwd != nullptr);
    CHECK(ws_fwd->in_clock_ticks);
    CHECK(ws_fwd->past_extent == 0);
    CHECK(ws_fwd->future_extent == 5000);

    auto const bwd = catalog.resolveStencil("EntityTimestamp", R"({"offset":-400})");
    auto const * ws_bwd = std::get_if<WindowStencil>(&bwd);
    REQUIRE(ws_bwd != nullptr);
    CHECK(ws_bwd->in_clock_ticks);
    CHECK(ws_bwd->past_extent == 400);
    CHECK(ws_bwd->future_extent == 0);
}

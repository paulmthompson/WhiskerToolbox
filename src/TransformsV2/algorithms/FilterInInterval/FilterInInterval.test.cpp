/**
 * @file FilterInInterval.test.cpp
 * @brief Catch2 unit tests for `FilterInInterval` (`ClockTicksInterval -> DataTypeVariant`)
 */
#include "TransformsV2/algorithms/FilterInInterval/FilterInInterval.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DataManager/IPayloadProvider.hpp"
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
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/algorithms/TickToInterval/TickToInterval.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/ParameterIO.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <variant>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

TEST_CASE("FilterInInterval - Zero-copy slicing across all 7 ClockTicksViewableContainer types",
          "[transforms][v2][filter_in_interval]") {
    DataManager dm;
    auto const camera_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000, 4000});
    auto const ephys_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 500, 1000, 1500, 2000, 2500, 3000});
    REQUIRE(dm.setTime(TimeKey("camera_clk"), camera_tf, true));
    REQUIRE(dm.setTime(TimeKey("ephys_clk"), ephys_tf, true));

    // 1. AnalogTimeSeries on ephys_clk (7 samples at 0..3000 step 500)
    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{0.0f, 5.0f, 10.0f, 15.0f, 20.0f, 25.0f, 30.0f}, 7U);
    dm.setData<AnalogTimeSeries>("analog", analog, TimeKey("ephys_clk"));

    // 2. RaggedAnalogTimeSeries on camera_clk
    dm.setData<RaggedAnalogTimeSeries>("ragged_analog", std::make_shared<RaggedAnalogTimeSeries>(), TimeKey("camera_clk"));
    auto hosted_ragged = dm.getData<RaggedAnalogTimeSeries>("ragged_analog");
    hosted_ragged->addAtTime(ClockTicks{1000}, 11.0f, NotifyObservers::No);
    hosted_ragged->addAtTime(ClockTicks{2000}, 22.0f, NotifyObservers::No);
    hosted_ragged->addAtTime(ClockTicks{3000}, 33.0f, NotifyObservers::No);

    // 3. DigitalEventSeries on ephys_clk (events at 500, 1000, 2000, 3000)
    auto events = std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
            TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{4}, TimeFrameIndex{6}});
    dm.setData<DigitalEventSeries>("spikes", events, TimeKey("ephys_clk"));

    // 4. DigitalIntervalSeries on camera_clk ([1000, 2000] and [3000, 4000])
    auto intervals = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{2}},
            TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{4}}});
    dm.setData<DigitalIntervalSeries>("epochs", intervals, TimeKey("camera_clk"));

    // 5. PointData on camera_clk
    dm.setData<PointData>("pts", std::make_shared<PointData>(), TimeKey("camera_clk"));
    auto hosted_pts = dm.getData<PointData>("pts");
    hosted_pts->addAtTime(ClockTicks{1000}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    hosted_pts->addAtTime(ClockTicks{3000}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);

    // 6. LineData on camera_clk
    dm.setData<LineData>("lines", std::make_shared<LineData>(), TimeKey("camera_clk"));
    auto hosted_lines = dm.getData<LineData>("lines");
    hosted_lines->addAtTime(ClockTicks{1000}, Line2D{{0.0f, 0.0f}, {1.0f, 1.0f}}, NotifyObservers::No);
    hosted_lines->addAtTime(ClockTicks{2000}, Line2D{{2.0f, 2.0f}, {3.0f, 3.0f}}, NotifyObservers::No);
    hosted_lines->addAtTime(ClockTicks{4000}, Line2D{{4.0f, 4.0f}, {5.0f, 5.0f}}, NotifyObservers::No);

    // 7. MaskData on camera_clk
    dm.setData<MaskData>("masks", std::make_shared<MaskData>(), TimeKey("camera_clk"));
    auto hosted_masks = dm.getData<MaskData>("masks");
    hosted_masks->addAtTime(ClockTicks{2000}, Mask2D{{Point2D<uint32_t>{1U, 1U}}}, NotifyObservers::No);
    hosted_masks->addAtTime(ClockTicks{4000}, Mask2D{{Point2D<uint32_t>{2U, 2U}}}, NotifyObservers::No);

    ComputeContext ctx;
    ctx.payload_provider = &dm;
    ctx.entity_registry = dm.getEntityRegistry();

    ClockTicksInterval const win{ClockTicks{1000}, ClockTicks{2500}};

    SECTION("All 7 viewable container types return typed zero-copy sub-views over [1000, 2500]") {
        auto const v_analog = filterInInterval(win, FilterInIntervalParams{.source_key = "analog"}, ctx);
        auto const p_analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&v_analog);
        REQUIRE(p_analog != nullptr);
        REQUIRE(*p_analog != nullptr);
        CHECK((*p_analog)->getNumSamples() == 4U);// 1000, 1500, 2000, 2500

        auto const v_ragged = filterInInterval(win, FilterInIntervalParams{.source_key = "ragged_analog"}, ctx);
        auto const p_ragged = std::get_if<std::shared_ptr<RaggedAnalogTimeSeries>>(&v_ragged);
        REQUIRE(p_ragged != nullptr);
        REQUIRE(*p_ragged != nullptr);
        CHECK((*p_ragged)->getTotalEntryCount() == 2U);// 1000, 2000

        auto const v_spikes = filterInInterval(win, FilterInIntervalParams{.source_key = "spikes"}, ctx);
        auto const p_spikes = std::get_if<std::shared_ptr<DigitalEventSeries>>(&v_spikes);
        REQUIRE(p_spikes != nullptr);
        REQUIRE(*p_spikes != nullptr);
        CHECK((*p_spikes)->size() == 2U);// 1000, 2000

        auto const v_epochs = filterInInterval(win, FilterInIntervalParams{.source_key = "epochs"}, ctx);
        auto const p_epochs = std::get_if<std::shared_ptr<DigitalIntervalSeries>>(&v_epochs);
        REQUIRE(p_epochs != nullptr);
        REQUIRE(*p_epochs != nullptr);
        CHECK((*p_epochs)->size() == 1U);// [1000, 2000]

        auto const v_pts = filterInInterval(win, FilterInIntervalParams{.source_key = "pts"}, ctx);
        auto const p_pts = std::get_if<std::shared_ptr<PointData>>(&v_pts);
        REQUIRE(p_pts != nullptr);
        REQUIRE(*p_pts != nullptr);
        CHECK((*p_pts)->getTotalEntryCount() == 1U);// 1000

        auto const v_lines = filterInInterval(win, FilterInIntervalParams{.source_key = "lines"}, ctx);
        auto const p_lines = std::get_if<std::shared_ptr<LineData>>(&v_lines);
        REQUIRE(p_lines != nullptr);
        REQUIRE(*p_lines != nullptr);
        CHECK((*p_lines)->getTotalEntryCount() == 2U);// 1000, 2000

        auto const v_masks = filterInInterval(win, FilterInIntervalParams{.source_key = "masks"}, ctx);
        auto const p_masks = std::get_if<std::shared_ptr<MaskData>>(&v_masks);
        REQUIRE(p_masks != nullptr);
        REQUIRE(*p_masks != nullptr);
        CHECK((*p_masks)->getTotalEntryCount() == 1U);// 2000
    }

    SECTION("half_open excludes boundary events at window.end so contiguous bins never double-count") {
        // Spikes sit at 500, 1000, 2000, 3000. Contiguous bins [500, 1000) and [1000, 2000):
        auto const bin0 = filterInInterval(
                ClockTicksInterval{ClockTicks{500}, ClockTicks{1000}},
                FilterInIntervalParams{.source_key = "spikes", .half_open = true},
                ctx);
        auto const bin1 = filterInInterval(
                ClockTicksInterval{ClockTicks{1000}, ClockTicks{2000}},
                FilterInIntervalParams{.source_key = "spikes", .half_open = true},
                ctx);
        auto const & s0 = std::get<std::shared_ptr<DigitalEventSeries>>(bin0);
        auto const & s1 = std::get<std::shared_ptr<DigitalEventSeries>>(bin1);
        REQUIRE(s0 != nullptr);
        REQUIRE(s1 != nullptr);
        CHECK(s0->size() == 1U);// only 500 (1000 excluded)
        CHECK(s1->size() == 1U);// only 1000 (2000 excluded)

        // Zero-width half-open bin [1000, 1000) is empty even though an event sits at 1000
        auto const empty_half_open = filterInInterval(
                ClockTicksInterval{ClockTicks{1000}, ClockTicks{1000}},
                FilterInIntervalParams{.source_key = "spikes", .half_open = true},
                ctx);
        auto const & s_empty = std::get<std::shared_ptr<DigitalEventSeries>>(empty_half_open);
        REQUIRE(s_empty != nullptr);
        CHECK(s_empty->size() == 0U);
    }

    SECTION("resolved_source_id survives RenameData and reads OverlayPayloadProvider revisions") {
        auto hosted_spikes = dm.getData<DigitalEventSeries>("spikes");
        EntityId const spikes_id = hosted_spikes->containerId();
        REQUIRE(spikes_id.isValid());

        FilterInIntervalParams const bound_params{
                .source_key = "spikes",
                .resolved_source_id = spikes_id.id,
                .half_open = false};

        // Rename container in EntityRegistry; resolved_source_id continues to locate it
        REQUIRE(dm.getEntityRegistry()->renameContainer(
                spikes_id, "renamed_spikes", NotifyObservers::No));
        auto const after_rename = ElementRegistry::instance().execute<ClockTicksInterval, DataTypeVariant, FilterInIntervalParams>(
                "FilterInInterval", win, bound_params, ctx);
        REQUIRE(after_rename.has_value());
        auto const & renamed_view = std::get<std::shared_ptr<DigitalEventSeries>>(*after_rename);
        REQUIRE(renamed_view != nullptr);
        CHECK(renamed_view->size() == 2U);

        // OverlayPayloadProvider replacement payload with 3 events inside [1000, 2500]
        auto overlay_events = std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                TimeFrameIndex{2}, TimeFrameIndex{3}, TimeFrameIndex{4}});// 1000, 1500, 2000
        overlay_events->setTimeFrame(ephys_tf);
        OverlayPayloadProvider overlay(&dm);
        overlay.putPayload(
                VersionedEntityId{.id = spikes_id, .version = hosted_spikes->version() + 1U},
                DataTypeVariant{overlay_events});

        ComputeContext overlay_ctx;
        overlay_ctx.payload_provider = &overlay;
        auto const from_overlay = filterInInterval(win, bound_params, overlay_ctx);
        auto const & overlay_view = std::get<std::shared_ptr<DigitalEventSeries>>(from_overlay);
        REQUIRE(overlay_view != nullptr);
        CHECK(overlay_view->size() == 3U);
    }

    SECTION("Inverted sentinel window returns empty typed view; missing or non-viewable source returns null variant") {
        auto const inv_res = filterInInterval(
                unresolvedClockTicksInterval(),
                FilterInIntervalParams{.source_key = "spikes"},
                ctx);
        auto const & inv_view = std::get<std::shared_ptr<DigitalEventSeries>>(inv_res);
        REQUIRE(inv_view != nullptr);
        CHECK(inv_view->size() == 0U);

        auto const missing_res = filterInInterval(
                win, FilterInIntervalParams{.source_key = "does_not_exist"}, ctx);
        std::visit([](auto const & ptr) { CHECK(ptr == nullptr); }, missing_res);

        dm.setData<TensorData>(
                "mat",
                std::make_shared<TensorData>(TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f}, 2U, 2U, {"a", "b"})),
                TimeKey("camera_clk"));
        auto const non_viewable = filterInInterval(
                win, FilterInIntervalParams{.source_key = "mat"}, ctx);
        std::visit([](auto const & ptr) { CHECK(ptr == nullptr); }, non_viewable);
    }
}

TEST_CASE("FilterInInterval - JSON deserialization, schema annotation, and CouplingStencil",
          "[transforms][v2][filter_in_interval]") {
    auto const parsed = Examples::loadParametersFromJson<FilterInIntervalParams>(
            R"({"source_key": "spikes", "half_open": true})");
    REQUIRE(parsed);
    CHECK(parsed.value().source_key == "spikes");
    CHECK(parsed.value().resolved_source_id == 0U);
    CHECK(parsed.value().half_open);

    auto const * schema = ElementRegistry::instance().getParameterSchema("FilterInInterval");
    REQUIRE(schema != nullptr);
    auto const * resolved_fd = schema->field("resolved_source_id");
    REQUIRE(resolved_fd != nullptr);
    CHECK(resolved_fd->is_hidden);
    CHECK(resolved_fd->is_advanced);

    using Neuralyzer::Entity::Lineage::IntervalWindowCoupling;
    auto const & catalog = TransformCouplingCatalog::instance();
    REQUIRE(catalog.hasExtractor("FilterInInterval"));

    auto const slice_stencil = catalog.resolveStencil(
            "FilterInInterval", R"({"source_key":"spikes","half_open":true})");
    auto const * iv = std::get_if<IntervalWindowCoupling>(&slice_stencil);
    REQUIRE(iv != nullptr);
    CHECK(iv->pre_offset_ticks == ClockTicks{0});
    CHECK(iv->post_offset_ticks == ClockTicks{0});

    // Composes cleanly after IntervalToTick(End, +30000) -> TickToInterval(300, 300)
    auto const s1 = catalog.resolveStencil("IntervalToTick", R"({"anchor":"End","offset":30000})");
    auto const s2 = catalog.resolveStencil("TickToInterval", R"({"pre":300,"post":300})");
    auto const composed = composeCouplingStencils(composeCouplingStencils(s1, s2), slice_stencil);
    auto const * comp_iv = std::get_if<IntervalWindowCoupling>(&composed);
    REQUIRE(comp_iv != nullptr);
    CHECK(comp_iv->pre_offset_ticks == ClockTicks{300});
    CHECK(comp_iv->post_offset_ticks == ClockTicks{30300});
}

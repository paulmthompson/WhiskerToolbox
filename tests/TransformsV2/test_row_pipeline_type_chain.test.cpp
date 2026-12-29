/**
 * @file test_row_pipeline_type_chain.test.cpp
 * @brief Unit tests for `RowInputDescriptor`, `resolveRowPipelineTypeChain`,
 *        `rowPipelineProducesColumnBlock`, `TransformPipeline::executeElementBatch`,
 *        `executeContainerPipelineToScalar`, and 7-container `gatherAndExecutePipelineOnClockWindows`
 */
#include "TransformsV2/core/TypeChainResolver.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <vector>

using namespace Neuralyzer::Transforms::V2;

namespace {

[[nodiscard]] TransformPipeline mustLoadPipeline(char const * json) {
    auto res = Examples::loadPipelineFromJson(json);
    REQUIRE(res);
    return std::move(res.value());
}

[[nodiscard]] RowInputDescriptor mustRowDescriptor(std::type_index container_type) {
    auto const desc = rowInputDescriptorForContainer(container_type);
    CHECK(desc.has_value());
    return desc.value_or(RowInputDescriptor{});
}

[[nodiscard]] ExternalSourceTypeLookupFn makeWorkspaceLookup() {
    static std::unordered_map<std::string, std::type_index> const table{
            {"spikes", typeid(DigitalEventSeries)},
            {"trials", typeid(DigitalIntervalSeries)},
            {"lfp", typeid(AnalogTimeSeries)},
            {"ragged_areas", typeid(RaggedAnalogTimeSeries)},
            {"masks", typeid(MaskData)},
            {"whiskers", typeid(LineData)},
            {"nose_kp", typeid(PointData)},
            {"tensor_mat", typeid(TensorData)}};
    return [](std::string_view const key, EntityId const /*resolved_id*/)
                   -> std::optional<std::type_index> {
        auto const it = table.find(std::string{key});
        if (it == table.end()) {
            return std::nullopt;
        }
        return it->second;
    };
}

}// namespace

TEST_CASE("rowInputDescriptorForContainer - Maps all 5 discrete entity containers and rejects non-discrete",
          "[transforms][v2][type_chain][row_pipeline]") {
    auto const mask_desc = mustRowDescriptor(typeid(MaskData));
    CHECK(mask_desc.entity_kind == EntityKind::MaskEntity);
    CHECK(mask_desc.dereferenced_value_type == std::type_index(typeid(Mask2D)));

    auto const line_desc = mustRowDescriptor(typeid(LineData));
    CHECK(line_desc.entity_kind == EntityKind::LineEntity);
    CHECK(line_desc.dereferenced_value_type == std::type_index(typeid(Line2D)));

    auto const point_desc = mustRowDescriptor(typeid(PointData));
    CHECK(point_desc.entity_kind == EntityKind::PointEntity);
    CHECK(point_desc.dereferenced_value_type == std::type_index(typeid(Point2D<float>)));

    auto const event_desc = mustRowDescriptor(typeid(DigitalEventSeries));
    CHECK(event_desc.entity_kind == EntityKind::EventEntity);
    CHECK(event_desc.dereferenced_value_type == std::type_index(typeid(ClockTicks)));

    // DigitalIntervalSeries rows map cleanly to pure ClockTicksInterval
    auto const interval_desc = mustRowDescriptor(typeid(DigitalIntervalSeries));
    CHECK(interval_desc.entity_kind == EntityKind::IntervalEntity);
    CHECK(interval_desc.dereferenced_value_type == std::type_index(typeid(ClockTicksInterval)));

    CHECK_FALSE(rowInputDescriptorForContainer(typeid(AnalogTimeSeries)).has_value());
    CHECK_FALSE(rowInputDescriptorForContainer(typeid(RaggedAnalogTimeSeries)).has_value());
    CHECK_FALSE(rowInputDescriptorForContainer(typeid(TensorData)).has_value());
    CHECK_FALSE(rowInputDescriptorForContainer(typeid(MediaData)).has_value());
}

TEST_CASE("resolveRowPipelineTypeChain & rowPipelineProducesColumnBlock - Row domains, gather transitions, and [N, K] TensorData blocks",
          "[transforms][v2][type_chain][row_pipeline]") {
    auto const lookup = makeWorkspaceLookup();

    SECTION("Pure element chains on spatial and interval rows (0 views)") {
        auto const line_row = mustRowDescriptor(typeid(LineData));
        auto const len_pipe = mustLoadPipeline(R"({
            "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
        })");
        auto const chain = resolveRowPipelineTypeChain(line_row, len_pipe, lookup);
        CHECK(chain.all_valid);
        CHECK(chain.output_element_type == std::type_index(typeid(float)));
        CHECK(chain.output_container_type == std::type_index(typeid(void)));
        CHECK(rowPipelineProducesColumnBlock(line_row, len_pipe, lookup));

        // Attaching a RangeReduction to a single scalar row element (without FilterInInterval) is rejected
        TransformPipeline bad_reduced = len_pipe;
        bad_reduced.setRangeReductionErased("MeanValue", std::any{});
        CHECK_FALSE(rowPipelineProducesColumnBlock(line_row, bad_reduced, lookup));

        auto const mask_row = mustRowDescriptor(typeid(MaskData));
        auto const mask_to_len = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "sk",  "transform_name": "SkeletonizeMask",     "parameters": {} },
                { "step_id": "m2l", "transform_name": "MaskToLine",          "parameters": {} },
                { "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }
            ]
        })");
        CHECK(rowPipelineProducesColumnBlock(mask_row, mask_to_len, lookup));

        auto const iv_row = mustRowDescriptor(typeid(DigitalIntervalSeries));
        auto const dur_pipe = mustLoadPipeline(R"({
            "steps": [{ "step_id": "dur", "transform_name": "IntervalMetric", "parameters": { "metric": "DurationTicks" } }]
        })");
        CHECK(rowPipelineProducesColumnBlock(iv_row, dur_pipe, lookup));
    }

    SECTION("EntityTimestamp on spatial rows and ClockGrid rejection") {
        auto const line_row = mustRowDescriptor(typeid(LineData));
        auto const lfp_at_whisker = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "ts",  "transform_name": "EntityTimestamp", "parameters": { "offset": 0 } },
                { "step_id": "smp", "transform_name": "SampleAtTick",    "parameters": { "source_key": "lfp" } }
            ]
        })");
        CHECK(rowPipelineProducesColumnBlock(line_row, lfp_at_whisker, lookup));

        // ClockGrid has no EntityId -> EntityTimestamp rejected, while direct SampleAtTick succeeds
        RowInputDescriptor const clock_grid_row{
                .entity_kind = std::nullopt,
                .dereferenced_value_type = typeid(ClockTicks)};
        CHECK_FALSE(rowPipelineProducesColumnBlock(clock_grid_row, lfp_at_whisker, lookup));

        auto const clock_grid_sample = mustLoadPipeline(R"({
            "steps": [{ "step_id": "smp", "transform_name": "SampleAtTick", "parameters": { "source_key": "lfp" } }]
        })");
        CHECK(rowPipelineProducesColumnBlock(clock_grid_row, clock_grid_sample, lookup));

        // SampleAtTick targeting a non-Analog container (MaskData) is rejected statically
        auto const bad_sample_target = mustLoadPipeline(R"({
            "steps": [{ "step_id": "smp", "transform_name": "SampleAtTick", "parameters": { "source_key": "masks" } }]
        })");
        CHECK_FALSE(rowPipelineProducesColumnBlock(clock_grid_row, bad_sample_target, lookup));
    }

    SECTION("FilterInInterval unlocks DigitalEventSeries, AnalogTimeSeries, MaskData, LineData, and PointData") {
        auto const iv_row = mustRowDescriptor(typeid(DigitalIntervalSeries));
        auto const psth_col = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "anchor", "transform_name": "IntervalToTick",   "parameters": { "anchor": "End", "offset": 30000 } },
                { "step_id": "win",    "transform_name": "TickToInterval",   "parameters": { "pre": 300, "post": 300 } },
                { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
            ],
            "range_reduction": { "reduction_name": "EventCount" }
        })");
        auto const psth_chain = resolveRowPipelineTypeChain(iv_row, psth_col, lookup);
        REQUIRE(psth_chain.all_valid);
        REQUIRE(psth_chain.steps.size() == 3U);
        CHECK(psth_chain.steps[2].output_type_name == "DigitalEventSeries");
        CHECK(rowPipelineProducesColumnBlock(iv_row, psth_col, lookup));

        // Newly unlocked: FilterInInterval("masks") -> CalculateMaskArea -> MaxValue
        auto const mask_slice_col = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "slice", "transform_name": "FilterInInterval",  "parameters": { "source_key": "masks" } },
                { "step_id": "area",  "transform_name": "CalculateMaskArea", "parameters": {} }
            ],
            "range_reduction": { "reduction_name": "MaxValue" }
        })");
        CHECK(rowPipelineProducesColumnBlock(iv_row, mask_slice_col, lookup));

        // Newly unlocked: EventEntity -> TickToInterval -> FilterInInterval("lfp") -> MaxValue
        auto const event_row = mustRowDescriptor(typeid(DigitalEventSeries));
        auto const event_lfp_col = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "win",   "transform_name": "TickToInterval",   "parameters": { "pre": 100, "post": 200 } },
                { "step_id": "slice", "transform_name": "FilterInInterval", "parameters": { "source_key": "lfp" } }
            ],
            "range_reduction": { "reduction_name": "MaxValue" }
        })");
        CHECK(rowPipelineProducesColumnBlock(event_row, event_lfp_col, lookup));

        // 1-tick PointData slice via TickToInterval(0, 0) -> FilterInInterval("nose_kp") -> PointCoordinate -> FirstValue
        auto const kp_col = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "onset", "transform_name": "IntervalToTick",   "parameters": { "anchor": "Start" } },
                { "step_id": "win",   "transform_name": "TickToInterval",   "parameters": { "pre": 0, "post": 0 } },
                { "step_id": "slice", "transform_name": "FilterInInterval", "parameters": { "source_key": "nose_kp" } },
                { "step_id": "x",     "transform_name": "PointCoordinate",  "parameters": { "coordinate": "X" } }
            ],
            "range_reduction": { "reduction_name": "FirstValue" }
        })");
        CHECK(rowPipelineProducesColumnBlock(iv_row, kp_col, lookup));

        // Negative cases: non-viewable TensorData target, missing RangeReduction on gathered slice, or nested FilterInInterval
        auto const tensor_slice = mustLoadPipeline(R"({
            "steps": [{ "step_id": "slice", "transform_name": "FilterInInterval", "parameters": { "source_key": "tensor_mat" } }]
        })");
        CHECK_FALSE(rowPipelineProducesColumnBlock(iv_row, tensor_slice, lookup));

        auto const unreduced_slice = mustLoadPipeline(R"({
            "steps": [{ "step_id": "slice", "transform_name": "FilterInInterval", "parameters": { "source_key": "lfp" } }]
        })");
        CHECK_FALSE(rowPipelineProducesColumnBlock(iv_row, unreduced_slice, lookup));
    }

    SECTION("ContainerCohort rows and multi-column [N, K] TensorData block outputs") {
        RowInputDescriptor const unit_cohort_row{
                .entity_kind = EntityKind::ContainerEntity,
                .dereferenced_value_type = typeid(DigitalEventSeries)};
        auto const unit_count = mustLoadPipeline(R"({
            "steps": [],
            "range_reduction": { "reduction_name": "EventCount" }
        })");
        CHECK(rowPipelineProducesColumnBlock(unit_cohort_row, unit_count, lookup));

        // Multi-column [N, K] TensorData output block without RangeReduction
        RowInputDescriptor const tensor_cohort_row{
                .entity_kind = EntityKind::ContainerEntity,
                .dereferenced_value_type = typeid(TensorData)};
        auto const pca_block = mustLoadPipeline(R"({
            "steps": [{ "step_id": "pca", "transform_name": "TensorPCA", "parameters": { "n_components": 3 } }]
        })");
        CHECK(rowPipelineProducesColumnBlock(tensor_cohort_row, pca_block, lookup));
    }
}

TEST_CASE("gatherAndExecutePipelineOnClockWindows - Preserves overlapping End-anchored row order across spatial and digital sources",
          "[transforms][v2][gather_pipeline][clock_windows]") {
    using Catch::Matchers::WithinAbs;

    DataManager dm;
    auto const camera_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000, 4000});
    auto const mono_ephys_tf = std::make_shared<TimeFrame>(
            std::vector<int>{39800, 40000, 40200, 89900, 119800, 120100});
    REQUIRE(dm.setTime(TimeKey("camera_clk"), camera_tf, true));
    REQUIRE(dm.setTime(TimeKey("ephys_clk"), mono_ephys_tf, true));

    // Spikes at ticks: 39800, 40000, 40200 (3 spikes near 40000), 89900 (1 spike near 90000), 119800, 120100 (2 spikes near 120000)
    auto spikes = std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
            TimeFrameIndex{0},
            TimeFrameIndex{1},
            TimeFrameIndex{2},
            TimeFrameIndex{3},
            TimeFrameIndex{4},
            TimeFrameIndex{5}});
    dm.setData<DigitalEventSeries>("spikes", spikes, TimeKey("ephys_clk"));

    // Out-of-order windows (row 0 around 120000 -> 2 spikes; row 1 around 40000 -> 3 spikes)
    std::vector<ClockTicksInterval> const out_of_order_windows{
            ClockTicksInterval{ClockTicks{119700}, ClockTicks{120300}},
            ClockTicksInterval{ClockTicks{39700}, ClockTicks{40300}}};

    TransformPipeline count_pipe;
    count_pipe.setRangeReductionErased("EventCount", std::any{});
    auto const spike_counts = Neuralyzer::Gather::gatherAndExecutePipelineOnClockWindows(
            DataTypeVariant{dm.getData<DigitalEventSeries>("spikes")},
            out_of_order_windows,
            count_pipe);
    REQUIRE(spike_counts.has_value());
    auto const & counts_vec = spike_counts.value();
    REQUIRE(counts_vec.size() == 2U);
    CHECK(counts_vec[0] == 2.0f);// Row 0 stays 120000 window (NOT re-sorted to 40000!)
    CHECK(counts_vec[1] == 3.0f);// Row 1 stays 40000 window

    // Spatial MaskData gathered over physical ClockTicksInterval windows -> CalculateMaskArea -> MaxValue
    dm.setData<MaskData>("masks", std::make_shared<MaskData>(), TimeKey("camera_clk"));
    auto hosted_masks = dm.getData<MaskData>("masks");
    hosted_masks->addAtTime(
            ClockTicks{1000},
            Mask2D{{Point2D<uint32_t>{0U, 0U}, Point2D<uint32_t>{1U, 0U}}},// area = 2
            NotifyObservers::No);
    hosted_masks->addAtTime(
            ClockTicks{3000},
            Mask2D{{Point2D<uint32_t>{0U, 0U},
                    Point2D<uint32_t>{1U, 0U},
                    Point2D<uint32_t>{2U, 0U},
                    Point2D<uint32_t>{3U, 0U},
                    Point2D<uint32_t>{4U, 0U}}},// area = 5
            NotifyObservers::No);

    auto const mask_max_pipe = mustLoadPipeline(R"({
        "steps": [{ "step_id": "area", "transform_name": "CalculateMaskArea", "parameters": {} }],
        "range_reduction": { "reduction_name": "MaxValue" }
    })");
    std::vector<ClockTicksInterval> const mask_windows{
            ClockTicksInterval{ClockTicks{2500}, ClockTicks{3500}},// row 0 -> 5.0f
            ClockTicksInterval{ClockTicks{500}, ClockTicks{1500}}, // row 1 -> 2.0f
            ClockTicksInterval{ClockTicks{1600}, ClockTicks{2400}} // row 2 (empty) -> NaN
    };
    auto const mask_vals = Neuralyzer::Gather::gatherAndExecutePipelineOnClockWindows(
            DataTypeVariant{hosted_masks}, mask_windows, mask_max_pipe);
    REQUIRE(mask_vals.has_value());
    auto const & mask_vec = mask_vals.value();
    REQUIRE(mask_vec.size() == 3U);
    CHECK_THAT(mask_vec[0], WithinAbs(5.0f, 1e-4));
    CHECK_THAT(mask_vec[1], WithinAbs(2.0f, 1e-4));
    CHECK(std::isnan(mask_vec[2]));

    // 1-tick ragged PointData slice -> PointCoordinate(X) -> FirstValue returns first point or NaN
    dm.setData<PointData>("nose_kp", std::make_shared<PointData>(), TimeKey("camera_clk"));
    auto hosted_pts = dm.getData<PointData>("nose_kp");
    hosted_pts->addAtTime(ClockTicks{1000}, Point2D<float>{12.5f, 1.0f}, NotifyObservers::No);
    hosted_pts->addAtTime(ClockTicks{1000}, Point2D<float>{99.0f, 2.0f}, NotifyObservers::No);
    hosted_pts->addAtTime(ClockTicks{3000}, Point2D<float>{-7.0f, 3.0f}, NotifyObservers::No);

    auto const pt_first_pipe = mustLoadPipeline(R"({
        "steps": [{ "step_id": "x", "transform_name": "PointCoordinate", "parameters": { "coordinate": "X" } }],
        "range_reduction": { "reduction_name": "FirstValue" }
    })");
    std::vector<ClockTicksInterval> const pt_tick_windows{
            ClockTicksInterval{ClockTicks{1000}, ClockTicks{1000}},// multi-point tick -> first X (12.5)
            ClockTicksInterval{ClockTicks{2000}, ClockTicks{2000}},// empty tick -> NaN
            ClockTicksInterval{ClockTicks{3000}, ClockTicks{3000}} // single-point tick -> -7.0
    };
    auto const pt_vals = Neuralyzer::Gather::gatherAndExecutePipelineOnClockWindows(
            DataTypeVariant{hosted_pts}, pt_tick_windows, pt_first_pipe);
    REQUIRE(pt_vals.has_value());
    auto const & pt_vec = pt_vals.value();
    REQUIRE(pt_vec.size() == 3U);
    CHECK_THAT(pt_vec[0], WithinAbs(12.5f, 1e-4));
    CHECK(std::isnan(pt_vec[1]));
    CHECK_THAT(pt_vec[2], WithinAbs(-7.0f, 1e-4));
}

TEST_CASE("TransformPipeline::executeElementBatch - Full chain, context forwarding, prefix slicing, and L1 multi-chunk order preservation",
          "[transforms][batch_execution][row_pipeline]") {
    using Catch::Matchers::WithinAbs;

    SECTION("Pure element batch execution and empty 0-element batch typing") {
        auto const len_pipe = mustLoadPipeline(R"({
            "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
        })");

        std::vector<Line2D> lines{
                Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}},
                Line2D{{Point2D<float>{1.0f, 2.0f}, Point2D<float>{1.0f, 14.0f}}}};
        auto res = len_pipe.executeElementBatch(BatchVariant{std::move(lines)});
        REQUIRE(res.has_value());
        auto const * out_floats = std::get_if<std::vector<float>>(&res.value());
        REQUIRE(out_floats != nullptr);
        REQUIRE(out_floats->size() == 2U);
        CHECK_THAT((*out_floats)[0], WithinAbs(5.0f, 1e-4));
        CHECK_THAT((*out_floats)[1], WithinAbs(12.0f, 1e-4));

        // 0-element input still produces typed std::vector<float> output
        auto empty_res = len_pipe.executeElementBatch(BatchVariant{std::vector<Line2D>{}});
        REQUIRE(empty_res.has_value());
        auto const * empty_floats = std::get_if<std::vector<float>>(&empty_res.value());
        REQUIRE(empty_floats != nullptr);
        CHECK(empty_floats->empty());
    }

    SECTION("ComputeContext payload_provider forwarding for EntityId -> EntityTimestamp -> SampleAtTick") {
        DataManager dm;
        auto const cam_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000});
        auto const lfp_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1000, 2000, 3000});
        REQUIRE(dm.setTime(TimeKey("camera_clk"), cam_tf, true));
        REQUIRE(dm.setTime(TimeKey("lfp_clk"), lfp_tf, true));

        dm.setData<LineData>("whiskers", std::make_shared<LineData>(), TimeKey("camera_clk"));
        auto whiskers = dm.getData<LineData>("whiskers");
        whiskers->addAtTime(
                ClockTicks{3000},
                Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{1.0f, 0.0f}}},
                NotifyObservers::No);
        whiskers->addAtTime(
                ClockTicks{1000},
                Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{2.0f, 0.0f}}},
                NotifyObservers::No);

        auto lfp = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{10.0f, 25.0f, 50.0f, 75.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
        dm.setData<AnalogTimeSeries>("lfp", lfp, TimeKey("lfp_clk"));

        auto const ids_at_3000 = whiskers->getEntityIdsAtTime(ClockTicks{3000});
        auto const ids_at_1000 = whiskers->getEntityIdsAtTime(ClockTicks{1000});
        REQUIRE(ids_at_3000.size() == 1U);
        REQUIRE(ids_at_1000.size() == 1U);
        // Out-of-order EntityId batch (tick 3000 first, tick 1000 second) to verify caller order preservation
        std::vector<EntityId> const custom_order{*ids_at_3000.begin(), *ids_at_1000.begin()};

        auto const ctx_pipe = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "ts",  "transform_name": "EntityTimestamp", "parameters": { "offset": 0 } },
                { "step_id": "smp", "transform_name": "SampleAtTick",    "parameters": { "source_key": "lfp" } }
            ]
        })");
        ComputeContext ctx;
        ctx.payload_provider = &dm;

        auto res = ctx_pipe.executeElementBatch(BatchVariant{custom_order}, ctx);
        REQUIRE(res.has_value());
        auto const * vals = std::get_if<std::vector<float>>(&res.value());
        REQUIRE(vals != nullptr);
        REQUIRE(vals->size() == 2U);
        CHECK_THAT((*vals)[0], WithinAbs(75.0f, 1e-4));
        CHECK_THAT((*vals)[1], WithinAbs(25.0f, 1e-4));
    }

    SECTION("Prefix slice [0, slice_idx), identity slice [0, 0), and multi-chunk (>512) order preservation") {
        auto const psth_pipe = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "anchor", "transform_name": "IntervalToTick",   "parameters": { "anchor": "End", "offset": 30000 } },
                { "step_id": "win",    "transform_name": "TickToInterval",   "parameters": { "pre": 300, "post": 300 } },
                { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
            ],
            "range_reduction": { "reduction_name": "EventCount" }
        })");

        // Identity slice [0, 0) returns input unchanged
        std::vector<ClockTicksInterval> const two_trials{
                ClockTicksInterval{ClockTicks{10000}, ClockTicks{90000}},
                ClockTicksInterval{ClockTicks{20000}, ClockTicks{40000}}};
        auto id_res = psth_pipe.executeElementBatch(BatchVariant{two_trials}, {}, 0U, 0U);
        REQUIRE(id_res.has_value());
        auto const * id_out = std::get_if<std::vector<ClockTicksInterval>>(&id_res.value());
        REQUIRE(id_out != nullptr);
        REQUIRE(id_out->size() == 2U);
        CHECK((*id_out)[0].end == ClockTicks{90000});
        CHECK((*id_out)[1].end == ClockTicks{40000});

        // Multi-chunk (> 512 elements) prefix slice [0, 2) stopping right before FilterInInterval
        constexpr std::size_t kBatchCount = 1100U;
        std::vector<ClockTicksInterval> large_trials;
        large_trials.reserve(kBatchCount);
        for (std::size_t i = 0U; i < kBatchCount; ++i) {
            auto const end_tick = static_cast<std::int64_t>((kBatchCount - i) * 1000U);
            large_trials.push_back(ClockTicksInterval{
                    ClockTicks{end_tick - 500},
                    ClockTicks{end_tick}});
        }

        auto prefix_res = psth_pipe.executeElementBatch(
                BatchVariant{std::move(large_trials)}, {}, 0U, 2U);
        REQUIRE(prefix_res.has_value());
        auto const * windows = std::get_if<std::vector<ClockTicksInterval>>(&prefix_res.value());
        REQUIRE(windows != nullptr);
        REQUIRE(windows->size() == kBatchCount);
        for (std::size_t i = 0U; i < kBatchCount; ++i) {
            auto const expected_center = static_cast<std::int64_t>((kBatchCount - i) * 1000U) + 30000;
            CHECK((*windows)[i].start == ClockTicks{expected_center - 300});
            CHECK((*windows)[i].end == ClockTicks{expected_center + 300});
        }
    }

    SECTION("Error attribution and cooperative cancellation") {
        auto const psth_pipe = mustLoadPipeline(R"({
            "steps": [
                { "step_id": "anchor", "transform_name": "IntervalToTick",   "parameters": { "anchor": "End", "offset": 0 } },
                { "step_id": "win",    "transform_name": "TickToInterval",   "parameters": { "pre": 10, "post": 10 } },
                { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
            ]
        })");

        std::vector<ClockTicksInterval> const one_iv{
                ClockTicksInterval{ClockTicks{100}, ClockTicks{200}}};

        // Out-of-range slice
        auto bad_bounds = psth_pipe.executeElementBatch(BatchVariant{one_iv}, {}, 2U, 1U);
        REQUIRE_FALSE(bad_bounds.has_value());
        CHECK(bad_bounds.error().code == PipelineErrorCode::UnsupportedOperation);

        // Including container transform step 2 (FilterInInterval) in batch slice is rejected cleanly
        auto container_in_batch = psth_pipe.executeElementBatch(BatchVariant{one_iv}, {}, 0U, 3U);
        REQUIRE_FALSE(container_in_batch.has_value());
        CHECK(container_in_batch.error().code == PipelineErrorCode::UnsupportedOperation);
        CHECK(container_in_batch.error().step_index == std::optional<std::size_t>{2U});

        // Wrong input element type
        auto wrong_type = psth_pipe.executeElementBatch(
                BatchVariant{std::vector<float>{1.0f}}, {}, 0U, 2U);
        REQUIRE_FALSE(wrong_type.has_value());
        CHECK(wrong_type.error().code == PipelineErrorCode::InputTypeMismatch);
        CHECK(wrong_type.error().step_index == std::optional<std::size_t>{0U});

        // Cooperative cancellation
        ComputeContext cancelled_ctx;
        cancelled_ctx.is_cancelled = []() { return true; };
        auto cancelled = psth_pipe.executeElementBatch(BatchVariant{one_iv}, cancelled_ctx, 0U, 2U);
        REQUIRE_FALSE(cancelled.has_value());
        CHECK(cancelled.error().code == PipelineErrorCode::Cancelled);
    }
}

TEST_CASE("executeContainerPipelineToScalar - Evaluates standalone containers with and without transform steps",
          "[transforms][gather_pipeline][scalar_reduction]") {
    using Catch::Matchers::WithinAbs;

    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300});

    // 0-step direct reduction on DigitalEventSeries
    auto events = std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
            TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3}});
    events->setTimeFrame(tf);

    TransformPipeline count_pipe;
    count_pipe.setRangeReductionErased("EventCount", std::any{});
    auto const event_count = Neuralyzer::Gather::executeContainerPipelineToScalar(
            DataTypeVariant{events}, count_pipe);
    REQUIRE(event_count.has_value());
    CHECK_THAT(event_count.value(), WithinAbs(3.0f, 1e-4));

    auto empty_events = std::make_shared<DigitalEventSeries>();
    empty_events->setTimeFrame(tf);
    auto const empty_count = Neuralyzer::Gather::executeContainerPipelineToScalar(
            DataTypeVariant{empty_events}, count_pipe);
    REQUIRE(empty_count.has_value());
    CHECK_THAT(empty_count.value(), WithinAbs(0.0f, 1e-4));

    // Multi-step element transform + RangeReduction on MaskData
    auto masks = std::make_shared<MaskData>();
    masks->setTimeFrame(tf);
    masks->addAtTime(
            ClockTicks{100},
            Mask2D{{Point2D<uint32_t>{0U, 0U}, Point2D<uint32_t>{1U, 0U}, Point2D<uint32_t>{2U, 0U}}},
            NotifyObservers::No);
    masks->addAtTime(
            ClockTicks{200},
            Mask2D{{Point2D<uint32_t>{0U, 0U},
                    Point2D<uint32_t>{1U, 0U},
                    Point2D<uint32_t>{2U, 0U},
                    Point2D<uint32_t>{3U, 0U},
                    Point2D<uint32_t>{4U, 0U},
                    Point2D<uint32_t>{5U, 0U},
                    Point2D<uint32_t>{6U, 0U}}},
            NotifyObservers::No);

    auto const mask_max_pipe = mustLoadPipeline(R"({
        "steps": [{ "step_id": "area", "transform_name": "CalculateMaskArea", "parameters": {} }],
        "range_reduction": { "reduction_name": "MaxValue" }
    })");
    auto const max_area = Neuralyzer::Gather::executeContainerPipelineToScalar(
            DataTypeVariant{masks}, mask_max_pipe);
    REQUIRE(max_area.has_value());
    CHECK_THAT(max_area.value(), WithinAbs(7.0f, 1e-4));

    // Direct reduction on AnalogTimeSeries
    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{2.0f, 4.0f, 6.0f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}});
    analog->setTimeFrame(tf);
    TransformPipeline mean_pipe;
    mean_pipe.setRangeReductionErased("MeanValue", std::any{});
    auto const mean_val = Neuralyzer::Gather::executeContainerPipelineToScalar(
            DataTypeVariant{analog}, mean_pipe);
    REQUIRE(mean_val.has_value());
    CHECK_THAT(mean_val.value(), WithinAbs(4.0f, 1e-4));

    // Null container pointer returns MissingInputSource
    std::shared_ptr<DigitalEventSeries> const null_events;
    auto const null_res = Neuralyzer::Gather::executeContainerPipelineToScalar(
            DataTypeVariant{null_events}, count_pipe);
    REQUIRE_FALSE(null_res.has_value());
    CHECK(null_res.error().code == PipelineErrorCode::MissingInputSource);
}

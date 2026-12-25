/**
 * @file test_transform_lineage_integration.test.cpp
 * @brief Integration tests verifying TransformsV2 pipeline execution composed with
 *        EntityRegistry OpNode provenance mappings and IPayloadProvider root EntityId resolution
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "AnalogTimeSeries/utils/AnalogMomentsTag.hpp"
#include "DataManager.hpp"
#include "DerivedPropertyCache.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TransformsV2/algorithms/AnalogDifference/AnalogDifference.hpp"
#include "TransformsV2/algorithms/LineMinPointDist/LineMinPointDist.hpp"
#include "TransformsV2/algorithms/MaskArea/MaskArea.hpp"
#include "TransformsV2/algorithms/MaskToLine/MaskToLine.hpp"
#include "TransformsV2/algorithms/PointCoordinate/PointCoordinate.hpp"
#include "TransformsV2/algorithms/PointCoordinateReduction/PointCoordinateReduction.hpp"
#include "TransformsV2/algorithms/SumReduction/SumReduction.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/ElementRegistryRegistration.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace Neuralyzer::Entity::Lineage;
using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;
using Catch::Matchers::UnorderedEquals;

namespace {

std::shared_ptr<MaskData> createTestMaskData(std::shared_ptr<TimeFrame> const & time_frame) {
    auto mask_data = std::make_shared<MaskData>();
    mask_data->setTimeFrame(time_frame);

    {
        Mask2D const mask({Point2D<uint32_t>{0, 0},
                           Point2D<uint32_t>{0, 1},
                           Point2D<uint32_t>{1, 0},
                           Point2D<uint32_t>{1, 1}});
        mask_data->addAtTime(TimeFrameIndex(0), mask, NotifyObservers::No);
    }
    {
        Mask2D const mask1({Point2D<uint32_t>{0, 0}, Point2D<uint32_t>{1, 0}});
        Mask2D const mask2(
                {Point2D<uint32_t>{0, 0}, Point2D<uint32_t>{0, 1}, Point2D<uint32_t>{0, 2}});
        mask_data->addAtTime(TimeFrameIndex(1), mask1, NotifyObservers::No);
        mask_data->addAtTime(TimeFrameIndex(1), mask2, NotifyObservers::No);
    }
    {
        Mask2D const mask({Point2D<uint32_t>{0, 0},
                           Point2D<uint32_t>{0, 1},
                           Point2D<uint32_t>{1, 0},
                           Point2D<uint32_t>{1, 1},
                           Point2D<uint32_t>{2, 0}});
        mask_data->addAtTime(TimeFrameIndex(2), mask, NotifyObservers::No);
    }
    return mask_data;
}

std::shared_ptr<MaskData> createMultipleMasksPerTimeData(
        std::shared_ptr<TimeFrame> const & time_frame) {
    auto mask_data = std::make_shared<MaskData>();
    mask_data->setTimeFrame(time_frame);

    // T0: 3 masks (areas 2, 4, 3)
    mask_data->addAtTime(
            TimeFrameIndex(0),
            Mask2D({Point2D<uint32_t>{0, 0}, Point2D<uint32_t>{0, 1}}),
            NotifyObservers::No);
    mask_data->addAtTime(
            TimeFrameIndex(0),
            Mask2D({Point2D<uint32_t>{1, 0},
                    Point2D<uint32_t>{1, 1},
                    Point2D<uint32_t>{2, 0},
                    Point2D<uint32_t>{2, 1}}),
            NotifyObservers::No);
    mask_data->addAtTime(
            TimeFrameIndex(0),
            Mask2D({Point2D<uint32_t>{3, 0},
                    Point2D<uint32_t>{3, 1},
                    Point2D<uint32_t>{3, 2}}),
            NotifyObservers::No);

    // T1: 2 masks (areas 5, 1)
    mask_data->addAtTime(
            TimeFrameIndex(1),
            Mask2D({Point2D<uint32_t>{0, 0},
                    Point2D<uint32_t>{0, 1},
                    Point2D<uint32_t>{0, 2},
                    Point2D<uint32_t>{1, 0},
                    Point2D<uint32_t>{1, 1}}),
            NotifyObservers::No);
    mask_data->addAtTime(
            TimeFrameIndex(1),
            Mask2D({Point2D<uint32_t>{2, 0}}),
            NotifyObservers::No);

    // T2: 4 masks (areas 1, 2, 3, 4)
    mask_data->addAtTime(
            TimeFrameIndex(2),
            Mask2D({Point2D<uint32_t>{0, 0}}),
            NotifyObservers::No);
    mask_data->addAtTime(
            TimeFrameIndex(2),
            Mask2D({Point2D<uint32_t>{1, 0}, Point2D<uint32_t>{1, 1}}),
            NotifyObservers::No);
    mask_data->addAtTime(
            TimeFrameIndex(2),
            Mask2D({Point2D<uint32_t>{2, 0},
                    Point2D<uint32_t>{2, 1},
                    Point2D<uint32_t>{2, 2}}),
            NotifyObservers::No);
    mask_data->addAtTime(
            TimeFrameIndex(2),
            Mask2D({Point2D<uint32_t>{3, 0},
                    Point2D<uint32_t>{3, 1},
                    Point2D<uint32_t>{3, 2},
                    Point2D<uint32_t>{3, 3}}),
            NotifyObservers::No);

    // T3: 1 mask (area 6)
    mask_data->addAtTime(
            TimeFrameIndex(3),
            Mask2D({Point2D<uint32_t>{0, 0},
                    Point2D<uint32_t>{0, 1},
                    Point2D<uint32_t>{0, 2},
                    Point2D<uint32_t>{1, 0},
                    Point2D<uint32_t>{1, 1},
                    Point2D<uint32_t>{1, 2}}),
            NotifyObservers::No);

    return mask_data;
}

std::vector<RleFrameBoundary> collectRaggedTimeRle(RaggedAnalogTimeSeries const & ragged) {
    std::vector<std::pair<TimeFrameIndex, std::uint32_t>> counts;
    for (TimeFrameIndex const t: ragged.getTimeIndices()) {
        counts.emplace_back(t, static_cast<std::uint32_t>(ragged.getCountAtTime(t)));
    }
    return TimeGroupedMapping::encodeFrameCountsRle(counts);
}

}// namespace

TEST_CASE("Transform Lineage Integration - MaskArea 1:1 OpNode & Root Entity Resolution",
          "[lineage][transforms][integration]") {
    DataManager dm;
    auto time_frame = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40});
    auto mask_data = createTestMaskData(time_frame);
    dm.setData<MaskData>("masks", mask_data, TimeKey("time"));

    auto const mask_ids_t0 = mask_data->getEntityIdsAtTime(TimeFrameIndex(0));
    auto const mask_ids_t1 = mask_data->getEntityIdsAtTime(TimeFrameIndex(1));
    auto const mask_ids_t2 = mask_data->getEntityIdsAtTime(TimeFrameIndex(2));
    REQUIRE(mask_ids_t0.size() == 1);
    REQUIRE(mask_ids_t1.size() == 2);
    REQUIRE(mask_ids_t2.size() == 1);

    MaskAreaParams const params;
    auto pipeline = TransformPipeline().addStep("CalculateMaskArea", params);
    auto result_variant = pipeline.execute<MaskData>(*mask_data);
    REQUIRE(result_variant.has_value());
    auto areas = std::get<std::shared_ptr<RaggedAnalogTimeSeries>>(*result_variant);
    dm.setData<RaggedAnalogTimeSeries>("mask_areas", areas, TimeKey("time"));

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const areas_cid = dm.resolveDataKey("mask_areas");
    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {areas_cid, 0U},
                            .mapping = AffineBijection1To1{.element_count = areas->getTotalEntryCount()}}},
                    .steps = {StepRecipe{.operation_name = "CalculateMaskArea", .params_json = "{}"}}}) !=
            0U);

    CHECK(dm.resolveTimeElementToRootIds({areas_cid, 0U}, TimeFrameIndex(0), 0U) ==
          std::vector<EntityId>{mask_ids_t0[0]});
    CHECK(dm.resolveTimeElementToRootIds({areas_cid, 0U}, TimeFrameIndex(1), 0U) ==
          std::vector<EntityId>{mask_ids_t1[0]});
    CHECK(dm.resolveTimeElementToRootIds({areas_cid, 0U}, TimeFrameIndex(1), 1U) ==
          std::vector<EntityId>{mask_ids_t1[1]});
    CHECK(dm.resolveTimeElementToRootIds({areas_cid, 0U}, TimeFrameIndex(2), 0U) ==
          std::vector<EntityId>{mask_ids_t2[0]});
}

TEST_CASE("Transform Lineage Integration - Multi-Hop MaskArea -> SumReduction Pipeline",
          "[lineage][transforms][integration][pipeline]") {
    DataManager dm;
    auto time_frame = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
    auto mask_data = createMultipleMasksPerTimeData(time_frame);
    dm.setData<MaskData>("masks", mask_data, TimeKey("time"));

    auto const ids_t0 = mask_data->getEntityIdsAtTime(TimeFrameIndex(0));
    auto const ids_t1 = mask_data->getEntityIdsAtTime(TimeFrameIndex(1));
    auto const ids_t2 = mask_data->getEntityIdsAtTime(TimeFrameIndex(2));
    auto const ids_t3 = mask_data->getEntityIdsAtTime(TimeFrameIndex(3));
    REQUIRE(ids_t0.size() == 3);
    REQUIRE(ids_t1.size() == 2);
    REQUIRE(ids_t2.size() == 4);
    REQUIRE(ids_t3.size() == 1);

    MaskAreaParams const area_params;
    auto areas_variant =
            TransformPipeline().addStep("CalculateMaskArea", area_params).execute<MaskData>(*mask_data);
    REQUIRE(areas_variant.has_value());
    auto areas = std::get<std::shared_ptr<RaggedAnalogTimeSeries>>(*areas_variant);
    dm.setData<RaggedAnalogTimeSeries>("mask_areas", areas, TimeKey("time"));

    SumReductionParams const sum_params;
    auto sums_variant = TransformPipeline()
                                .addStep("SumReduction", sum_params)
                                .execute<RaggedAnalogTimeSeries>(*areas);
    REQUIRE(sums_variant.has_value());
    auto totals = std::get<std::shared_ptr<AnalogTimeSeries>>(*sums_variant);
    dm.setData<AnalogTimeSeries>("total_areas", totals, TimeKey("time"));

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const areas_cid = dm.resolveDataKey("mask_areas");
    EntityId const totals_cid = dm.resolveDataKey("total_areas");

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {areas_cid, 0U},
                            .mapping = AffineBijection1To1{.element_count = areas->getTotalEntryCount()}}},
                    .steps = {StepRecipe{.operation_name = "CalculateMaskArea", .params_json = "{}"}}}) !=
            0U);

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {areas_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {totals_cid, 0U},
                            .mapping = TimeGroupedMapping{
                                    .kind = TimeGroupKind::AllToOneByTime,
                                    .retained_src_frame_rle = collectRaggedTimeRle(*areas)}}},
                    .steps = {StepRecipe{.operation_name = "SumReduction", .params_json = "{}"}}}) != 0U);

    auto const total_data = totals->getAnalogTimeSeries();
    REQUIRE(total_data.size() == 4);
    CHECK(total_data[0] == 9.0f);
    CHECK(total_data[1] == 6.0f);
    CHECK(total_data[2] == 10.0f);
    CHECK(total_data[3] == 6.0f);

    CHECK_THAT(dm.resolveTimeElementToRootIds({totals_cid, 0U}, TimeFrameIndex(0)),
               UnorderedEquals(std::vector<EntityId>{ids_t0[0], ids_t0[1], ids_t0[2]}));
    CHECK_THAT(dm.resolveTimeElementToRootIds({totals_cid, 0U}, TimeFrameIndex(1)),
               UnorderedEquals(std::vector<EntityId>{ids_t1[0], ids_t1[1]}));
    CHECK_THAT(dm.resolveTimeElementToRootIds({totals_cid, 0U}, TimeFrameIndex(2)),
               UnorderedEquals(std::vector<EntityId>{ids_t2[0], ids_t2[1], ids_t2[2], ids_t2[3]}));
    CHECK(dm.resolveTimeElementToRootIds({totals_cid, 0U}, TimeFrameIndex(3)) ==
          std::vector<EntityId>{ids_t3[0]});

    // Intermediate resolution also resolves cleanly to specific root mask EntityIds
    for (std::size_t i = 0U; i < 4U; ++i) {
        CHECK(dm.resolveTimeElementToRootIds({areas_cid, 0U}, TimeFrameIndex(2), i) ==
              std::vector<EntityId>{ids_t2[i]});
    }
}

TEST_CASE("TransformsV2 - TypedParamExecutor caches bound callable with zero per-element registry lookups",
          "[transforms][v2][batch][provenance]") {
    using Catch::Matchers::WithinAbs;

    MaskAreaParams params;
    params.scale_factor = 2.5f;

    // 1. Direct construction with an unregistered TypedTransform
    TypedTransform<Mask2D, float, MaskAreaParams> const unregistered_fn(
            [](Mask2D const & m, MaskAreaParams const & p) -> float {
                return static_cast<float>(m.size()) * p.scale_factor.value();
            });
    TypedParamExecutor<Mask2D, float, MaskAreaParams> const direct_exec(unregistered_fn, params);
    REQUIRE(direct_exec.hasBoundCallable());

    std::vector<Mask2D> masks;
    masks.reserve(1024U);
    for (std::size_t i = 0U; i < 1024U; ++i) {
        std::vector<Point2D<uint32_t>> pts;
        std::size_t const n_px = (i % 7U) + 1U;
        pts.reserve(n_px);
        for (std::size_t p = 0U; p < n_px; ++p) {
            pts.emplace_back(static_cast<uint32_t>(p), 0U);
        }
        masks.emplace_back(std::move(pts));
    }

    std::vector<float> out_areas(masks.size(), -1.0f);
    direct_exec.executeBatch(std::span<Mask2D const>(masks), std::span<float>(out_areas));
    for (std::size_t i = 0U; i < masks.size(); ++i) {
        float const expected = static_cast<float>((i % 7U) + 1U) * 2.5f;
        REQUIRE_THAT(out_areas[i], WithinAbs(expected, 1e-5));
    }

    // Passing a non-existent registry name succeeds because bound_fn_ is cached
    auto const single_res =
            direct_exec.execute("NotInElementRegistry", ElementVariant{masks[3]});
    REQUIRE(single_res.has_value());
    CHECK_THAT(std::get<float>(*single_res), WithinAbs(10.0, 1e-5));

    // 2. Named registry factory pre-binds bound_fn_ once at construction
    auto const & registry = ElementRegistry::instance();
    auto reg_exec = registry.createTypedExecutor(
            "CalculateMaskArea",
            TypeTriple{.input_type = typeid(Mask2D), .output_type = typeid(float), .params_type = typeid(MaskAreaParams)},
            std::any{params});
    REQUIRE(reg_exec.has_value());
    REQUIRE(*reg_exec != nullptr);

    BatchVariant const in_batch = masks;
    BatchVariant out_batch;
    REQUIRE((*reg_exec)->executeBatchErased("BogusNameNeverLookedUpPerElement", in_batch, out_batch).has_value());
    auto const * batch_floats = std::get_if<std::vector<float>>(&out_batch);
    REQUIRE(batch_floats != nullptr);
    if (batch_floats != nullptr) {
        REQUIRE(batch_floats->size() == 1024U);
        CHECK_THAT((*batch_floats)[0], WithinAbs(2.5, 1e-5));
        CHECK_THAT((*batch_floats)[6], WithinAbs(17.5, 1e-5));
    }
}

TEST_CASE("TransformsV2 - Unbound pipeline execution acquires zero EntityRegistry locks and bulk-finalizes SoA outputs",
          "[transforms][v2][batch][provenance]") {
    DataManager dm;
    auto tf = std::make_shared<TimeFrame>(std::vector<int>(1600, 0));
    dm.setTime(TimeKey("time"), tf);

    auto masks = std::make_shared<MaskData>();
    masks->setTimeFrame(tf);
    for (int t = 0; t < 1500; ++t) {
        masks->addAtTime(
                TimeFrameIndex(t),
                Mask2D({Point2D<uint32_t>{0, 0},
                        Point2D<uint32_t>{1, 0},
                        Point2D<uint32_t>{2, 0}}),
                NotifyObservers::No);
    }
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto * reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);
    std::size_t const slots_before = reg->slotCount();
    std::size_t const ops_before = reg->opNodeCount();
    std::uint64_t const locks_before = reg->mutexLockCount();

    // Execute multi-chunk (> 2 * 512) pipeline returning an unbound LineData container
    TransformPipeline pipeline;
    pipeline.addStep("MaskToLine", MaskToLineParams{});
    auto const unbound_out = executePipeline(DataTypeVariant{masks}, pipeline);
    REQUIRE(unbound_out.has_value());
    auto const & out_lines = std::get<std::shared_ptr<LineData>>(*unbound_out);
    REQUIRE(out_lines != nullptr);
    CHECK_FALSE(out_lines->containerIdentity().isBound());
    CHECK(out_lines->getTotalEntryCount() == 1500U);
    // Bulk SoA finalize() constructs at initial edit_version == 1 without 1500 addAtTime version bumps
    CHECK(out_lines->version() == 1U);

    // Worker-replay guarantee: 0 EntityRegistry locks, 0 new slots, 0 OpNodes
    CHECK(reg->mutexLockCount() == locks_before);
    CHECK(reg->slotCount() == slots_before);
    CHECK(reg->opNodeCount() == ops_before);
}

TEST_CASE("TransformsV2 - DataManagerPipelineExecutor auto-commits OpNodes across temporary hops, survivor bitmasks, and binary slots",
          "[lineage][transforms][integration][provenance]") {
    DataManager dm;
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
    dm.setTime(TimeKey("time"), tf);

    // Frame 0: empty mask (dropped by MaskToLine) + valid 3-pixel mask (survives)
    // Frame 1: valid 4-pixel mask (survives)
    // Frame 2: empty mask (dropped by MaskToLine) + valid 2-pixel mask (survives)
    auto masks = std::make_shared<MaskData>();
    masks->setTimeFrame(tf);
    (void) masks->addAtTime(TimeFrameIndex(0), Mask2D{}, NotifyObservers::No);
    (void) masks->addAtTime(
            TimeFrameIndex(0),
            Mask2D({Point2D<uint32_t>{0, 0}, Point2D<uint32_t>{1, 0}, Point2D<uint32_t>{2, 0}}),
            NotifyObservers::No);
    (void) masks->addAtTime(
            TimeFrameIndex(1),
            Mask2D({Point2D<uint32_t>{0, 0},
                    Point2D<uint32_t>{1, 0},
                    Point2D<uint32_t>{2, 0},
                    Point2D<uint32_t>{3, 0}}),
            NotifyObservers::No);
    (void) masks->addAtTime(TimeFrameIndex(2), Mask2D{}, NotifyObservers::No);
    (void) masks->addAtTime(
            TimeFrameIndex(2),
            Mask2D({Point2D<uint32_t>{0, 0}, Point2D<uint32_t>{0, 1}}),
            NotifyObservers::No);
    dm.setData<MaskData>("masks", masks, TimeKey("time"));

    auto const ids_t0 = masks->getEntityIdsAtTime(TimeFrameIndex(0));
    auto const ids_t1 = masks->getEntityIdsAtTime(TimeFrameIndex(1));
    auto const ids_t2 = masks->getEntityIdsAtTime(TimeFrameIndex(2));
    REQUIRE(ids_t0.size() == 2U);
    REQUIRE(ids_t1.size() == 1U);
    REQUIRE(ids_t2.size() == 2U);
    EntityId const survived_mask_0 = ids_t0[1];
    EntityId const survived_mask_1 = ids_t1[0];
    EntityId const survived_mask_2 = ids_t2[1];

    // Sparse pole points only on frames 0 and 2 (frame 1 has no point -> skipped in binary zip!)
    auto pole_pts = std::make_shared<PointData>();
    pole_pts->setTimeFrame(tf);
    pole_pts->addAtTime(TimeFrameIndex(0), Point2D<float>{0.0f, 0.0f}, NotifyObservers::No);
    pole_pts->addAtTime(TimeFrameIndex(2), Point2D<float>{0.0f, 0.0f}, NotifyObservers::No);
    dm.setData<PointData>("pole_pts", pole_pts, TimeKey("time"));

    // Step 1: MaskToLine -> "lines" (BitmaskSurvivor1To1: 3 survivors out of 5 masks)
    // Step 2: CalculateLineMinPointDistance("lines", ["pole_pts"]) -> unbound temp "dist_tmp"
    // Step 3: SumReduction("dist_tmp") -> "frame_dist_sums" (fuses unbound "dist_tmp" into bound OpNode!)
    nlohmann::json const config = {
            {"steps",
             nlohmann::json::array({
                     {{"step_id", "s1"},
                      {"transform_name", "MaskToLine"},
                      {"input_key", "masks"},
                      {"output_key", "lines"},
                      {"parameters", nlohmann::json::object()}},
                     {{"step_id", "dist_tmp"},
                      {"transform_name", "CalculateLineMinPointDistance"},
                      {"input_key", "lines"},
                      {"additional_input_keys", nlohmann::json::array({"pole_pts"})},
                      {"parameters", nlohmann::json::object()}},
                     {{"step_id", "s3"},
                      {"transform_name", "SumReduction"},
                      {"input_key", "dist_tmp"},
                      {"output_key", "frame_dist_sums"},
                      {"parameters", nlohmann::json::object()}},
             })}};

    DataManagerPipelineExecutor executor(&dm);
    REQUIRE(executor.loadFromJson(config));
    V2PipelineResult const res = executor.execute();
    REQUIRE(res.success);

    auto * reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);
    // Unbound "dist_tmp" committed 0 OpNodes; only bound "lines" and "frame_dist_sums" committed OpNodes
    CHECK(reg->opNodeCount() == 2U);

    EntityId const lines_cid = dm.resolveDataKey("lines");
    REQUIRE(lines_cid.isValid());
    CHECK(reg->containerOrigin(lines_cid) == ContainerOrigin::Derived);

    auto const lines = dm.getData<LineData>("lines");
    REQUIRE(lines != nullptr);
    REQUIRE(lines->getTotalEntryCount() == 3U);

    auto const op_lines = reg->findProducerOp(VersionedEntityId{.id = lines_cid, .version = 0U});
    REQUIRE(op_lines.has_value());
    if (op_lines.has_value()) {
        REQUIRE(op_lines->outputs.size() == 1U);
        auto const * bm = std::get_if<BitmaskSurvivor1To1>(&op_lines->outputs[0].mapping);
        REQUIRE(bm != nullptr);
        if (bm != nullptr) {
            CHECK(bm->sourceCount() == 5U);
            CHECK(bm->survivorCount() == 3U);
        }
    }

    auto const line_t0 = lines->getEntityIdsAtTime(TimeFrameIndex(0));
    auto const line_t1 = lines->getEntityIdsAtTime(TimeFrameIndex(1));
    auto const line_t2 = lines->getEntityIdsAtTime(TimeFrameIndex(2));
    REQUIRE(line_t0.size() == 1U);
    REQUIRE(line_t1.size() == 1U);
    REQUIRE(line_t2.size() == 1U);
    CHECK(dm.resolveEntityToRootIds(line_t0[0]) == std::vector<EntityId>{survived_mask_0});
    CHECK(dm.resolveEntityToRootIds(line_t1[0]) == std::vector<EntityId>{survived_mask_1});
    CHECK(dm.resolveEntityToRootIds(line_t2[0]) == std::vector<EntityId>{survived_mask_2});

    // Fused OpNode for "frame_dist_sums" contains both CalculateLineMinPointDistance and SumReduction
    EntityId const sums_cid = dm.resolveDataKey("frame_dist_sums");
    REQUIRE(sums_cid.isValid());
    auto const op_sums = reg->findProducerOp(VersionedEntityId{.id = sums_cid, .version = 0U});
    REQUIRE(op_sums.has_value());
    if (op_sums.has_value()) {
        REQUIRE(op_sums->steps.size() == 2U);
        CHECK(op_sums->steps[0].operation_name == "CalculateLineMinPointDistance");
        CHECK(op_sums->steps[1].operation_name == "SumReduction");
        REQUIRE(op_sums->inputs.size() == 2U);
        CHECK(op_sums->inputs[0].source.id == lines_cid);
        CHECK(op_sums->inputs[0].input_slot_idx == 0U);
        CHECK(op_sums->inputs[1].source.id == dm.resolveDataKey("pole_pts"));
        CHECK(op_sums->inputs[1].input_slot_idx == 1U);
        CHECK(op_sums->outputs[0].mapping_input_slot == 0U);
    }

    // Resolving time elements of frame_dist_sums maps through lines (slot 0) back to surviving root masks!
    CHECK(dm.resolveTimeElementToRootIds({sums_cid, 0U}, TimeFrameIndex(0), 0U) ==
          std::vector<EntityId>{survived_mask_0});
    CHECK(dm.resolveTimeElementToRootIds({sums_cid, 0U}, TimeFrameIndex(2), 0U) ==
          std::vector<EntityId>{survived_mask_2});
}

TEST_CASE("TransformsV2 Lineage - composeSequentialMappings composes chained BitmaskSurvivor1To1",
          "[TransformsV2][Lineage][Mapping]") {
    using namespace Neuralyzer::Entity::Lineage;
    using Neuralyzer::Transforms::V2::composeSequentialMappings;

    // Step 1 keeps source indices {0, 2, 4, 6, 7} out of 8 (5 survivors)
    std::vector<std::size_t> const s1{0U, 2U, 4U, 6U, 7U};
    auto const bm1 = BitmaskSurvivor1To1::fromSurvivorIndices(8U, s1);

    // Step 2 keeps intermediate indices {1, 3, 4} out of 5 -> root indices {2, 6, 7}
    std::vector<std::size_t> const s2{1U, 3U, 4U};
    auto const bm2 = BitmaskSurvivor1To1::fromSurvivorIndices(5U, s2);

    MappingDescriptor const composed = composeSequentialMappings(bm1, bm2);
    auto const * cbm = std::get_if<BitmaskSurvivor1To1>(&composed);
    REQUIRE(cbm != nullptr);
    CHECK(cbm->sourceCount() == 8U);
    CHECK(cbm->survivorCount() == 3U);
    CHECK(cbm->mapDstToSrc(0U) == std::optional<std::size_t>{2U});
    CHECK(cbm->mapDstToSrc(1U) == std::optional<std::size_t>{6U});
    CHECK(cbm->mapDstToSrc(2U) == std::optional<std::size_t>{7U});
    CHECK_FALSE(cbm->mapDstToSrc(3U).has_value());
    CHECK(cbm->mapSrcToDst(2U) == std::optional<std::size_t>{0U});
    CHECK(cbm->mapSrcToDst(6U) == std::optional<std::size_t>{1U});
    CHECK(cbm->mapSrcToDst(7U) == std::optional<std::size_t>{2U});
    CHECK_FALSE(cbm->mapSrcToDst(0U).has_value());
    CHECK_FALSE(cbm->mapSrcToDst(4U).has_value());

    // Empty second-stage survivor set still composes cleanly to an empty BitmaskSurvivor1To1
    auto const bm2_empty = BitmaskSurvivor1To1::fromSurvivorIndices(5U, {});
    MappingDescriptor const composed_empty = composeSequentialMappings(bm1, bm2_empty);
    auto const * cbm_empty = std::get_if<BitmaskSurvivor1To1>(&composed_empty);
    REQUIRE(cbm_empty != nullptr);
    CHECK(cbm_empty->sourceCount() == 8U);
    CHECK(cbm_empty->survivorCount() == 0U);

    // Mismatched intermediate cardinality safely falls back to TimeGroupedMapping
    auto const bm2_bad = BitmaskSurvivor1To1::fromSurvivorIndices(99U, {});
    MappingDescriptor const fallback = composeSequentialMappings(bm1, bm2_bad);
    CHECK(std::holds_alternative<TimeGroupedMapping>(fallback));
}

TEST_CASE("TransformsV2 Lineage - Unsorted ragged container to AnalogTimeSeries preserves chronological provenance",
          "[TransformsV2][Lineage][UnsortedRagged]") {
    DataManager dm;
    std::vector<int> times(32);
    for (int i = 0; i < 32; ++i) {
        times[static_cast<std::size_t>(i)] = i;
    }
    auto tf = std::make_shared<TimeFrame>(times);
    dm.setTime(TimeKey("time"), tf);

    // Build PointData with out-of-order timestamp blocks (1 point per frame):
    // flat order: idx 0 -> t=12, idx 1 -> t=3, idx 2 -> t=25, idx 3 -> t=8, idx 4 -> t=2
    // chronological AnalogTimeSeries order:
    //   dst 0 (t=2)  <- src 4
    //   dst 1 (t=3)  <- src 1
    //   dst 2 (t=8)  <- src 3
    //   dst 3 (t=12) <- src 0
    //   dst 4 (t=25) <- src 2
    auto pts_single = std::make_shared<PointData>();
    pts_single->setTimeFrame(tf);
    pts_single->addAtTime(TimeFrameIndex(12), Point2D<float>{120.0f, 1.0f}, NotifyObservers::No);
    pts_single->addAtTime(TimeFrameIndex(3), Point2D<float>{30.0f, 2.0f}, NotifyObservers::No);
    pts_single->addAtTime(TimeFrameIndex(25), Point2D<float>{250.0f, 3.0f}, NotifyObservers::No);
    pts_single->addAtTime(TimeFrameIndex(8), Point2D<float>{80.0f, 4.0f}, NotifyObservers::No);
    pts_single->addAtTime(TimeFrameIndex(2), Point2D<float>{20.0f, 5.0f}, NotifyObservers::No);
    dm.setData<PointData>("pts_single", pts_single, TimeKey("time"));

    auto const eid_t12 = pts_single->getEntityIdsAtTime(TimeFrameIndex(12));
    auto const eid_t3 = pts_single->getEntityIdsAtTime(TimeFrameIndex(3));
    auto const eid_t25 = pts_single->getEntityIdsAtTime(TimeFrameIndex(25));
    auto const eid_t8 = pts_single->getEntityIdsAtTime(TimeFrameIndex(8));
    auto const eid_t2 = pts_single->getEntityIdsAtTime(TimeFrameIndex(2));
    REQUIRE(eid_t12.size() == 1U);
    REQUIRE(eid_t3.size() == 1U);
    REQUIRE(eid_t25.size() == 1U);
    REQUIRE(eid_t8.size() == 1U);
    REQUIRE(eid_t2.size() == 1U);

    SECTION("Container transform PointCoordinateReduction via DataManagerPipelineExecutor") {
        nlohmann::json const config = {
                {"steps",
                 nlohmann::json::array({
                         {{"step_id", "s1"},
                          {"transform_name", "PointCoordinateReduction"},
                          {"input_key", "pts_single"},
                          {"output_key", "pts_x_reduced"},
                          {"parameters", nlohmann::json::object()}},
                 })}};

        DataManagerPipelineExecutor executor(&dm);
        REQUIRE(executor.loadFromJson(config));
        V2PipelineResult const res = executor.execute();
        REQUIRE(res.success);

        auto const out = dm.getData<AnalogTimeSeries>("pts_x_reduced");
        REQUIRE(out != nullptr);
        REQUIRE(out->getNumSamples() == 5U);
        CHECK(out->getTimeStorage()->getTimeFrameIndexAt(0) == TimeFrameIndex(2));
        CHECK(out->getTimeStorage()->getTimeFrameIndexAt(1) == TimeFrameIndex(3));
        CHECK(out->getTimeStorage()->getTimeFrameIndexAt(2) == TimeFrameIndex(8));
        CHECK(out->getTimeStorage()->getTimeFrameIndexAt(3) == TimeFrameIndex(12));
        CHECK(out->getTimeStorage()->getTimeFrameIndexAt(4) == TimeFrameIndex(25));

        EntityId const out_cid = dm.resolveDataKey("pts_x_reduced");
        REQUIRE(out_cid.isValid());
        auto * reg = dm.getEntityRegistry();
        REQUIRE(reg != nullptr);
        auto const op_opt = reg->findProducerOp(VersionedEntityId{.id = out_cid, .version = 0U});
        REQUIRE(op_opt.has_value());
        if (op_opt.has_value()) {
            REQUIRE(op_opt->outputs.size() == 1U);
            CHECK(std::holds_alternative<PiecewiseRunMap>(op_opt->outputs[0].mapping));
        }

        // Each chronological frame resolves back to the exact point EntityId at that timestamp
        CHECK(dm.resolveTimeElementToRootIds({out_cid, 0U}, TimeFrameIndex(2), 0U) ==
              std::vector<EntityId>{eid_t2[0]});
        CHECK(dm.resolveTimeElementToRootIds({out_cid, 0U}, TimeFrameIndex(3), 0U) ==
              std::vector<EntityId>{eid_t3[0]});
        CHECK(dm.resolveTimeElementToRootIds({out_cid, 0U}, TimeFrameIndex(8), 0U) ==
              std::vector<EntityId>{eid_t8[0]});
        CHECK(dm.resolveTimeElementToRootIds({out_cid, 0U}, TimeFrameIndex(12), 0U) ==
              std::vector<EntityId>{eid_t12[0]});
        CHECK(dm.resolveTimeElementToRootIds({out_cid, 0U}, TimeFrameIndex(25), 0U) ==
              std::vector<EntityId>{eid_t25[0]});
    }

    SECTION("Multi-point unsorted PointData -> PointCoordinate -> SumReduction -> AnalogDifference") {
        // Unsorted multi-point blocks:
        //   flat [0, 1] -> t=12 (x = 120, 121)
        //   flat [2]    -> t=3  (x = 30)
        //   flat [3, 4, 5] -> t=25 (x = 250, 251, 252)
        //   flat [6]    -> t=8  (x = 80)
        auto pts_multi = std::make_shared<PointData>();
        pts_multi->setTimeFrame(tf);
        pts_multi->addAtTime(TimeFrameIndex(12), Point2D<float>{120.0f, 0.0f}, NotifyObservers::No);
        pts_multi->addAtTime(TimeFrameIndex(12), Point2D<float>{121.0f, 0.0f}, NotifyObservers::No);
        pts_multi->addAtTime(TimeFrameIndex(3), Point2D<float>{30.0f, 0.0f}, NotifyObservers::No);
        pts_multi->addAtTime(TimeFrameIndex(25), Point2D<float>{250.0f, 0.0f}, NotifyObservers::No);
        pts_multi->addAtTime(TimeFrameIndex(25), Point2D<float>{251.0f, 0.0f}, NotifyObservers::No);
        pts_multi->addAtTime(TimeFrameIndex(25), Point2D<float>{252.0f, 0.0f}, NotifyObservers::No);
        pts_multi->addAtTime(TimeFrameIndex(8), Point2D<float>{80.0f, 0.0f}, NotifyObservers::No);
        dm.setData<PointData>("pts_multi", pts_multi, TimeKey("time"));

        auto const m_t12 = pts_multi->getEntityIdsAtTime(TimeFrameIndex(12));
        auto const m_t3 = pts_multi->getEntityIdsAtTime(TimeFrameIndex(3));
        auto const m_t25 = pts_multi->getEntityIdsAtTime(TimeFrameIndex(25));
        auto const m_t8 = pts_multi->getEntityIdsAtTime(TimeFrameIndex(8));
        REQUIRE(m_t12.size() == 2U);
        REQUIRE(m_t3.size() == 1U);
        REQUIRE(m_t25.size() == 3U);
        REQUIRE(m_t8.size() == 1U);

        // Execute 3-step pipeline directly with provenance capture
        AnalogDifferenceParams diff_params;
        diff_params.edge_policy = DifferenceEdgePolicy::Zero;
        TransformPipeline pipeline;
        pipeline.addStep("PointCoordinate", PointCoordinateParams{})
                .addStep("SumReduction", SumReductionParams{})
                .addStep("AnalogDifference", diff_params);

        PipelineExecutionProvenance prov;
        auto const out_var =
                executePipelineWithProvenance(DataTypeVariant{pts_multi}, pipeline, prov);
        REQUIRE(out_var.has_value());
        auto const out_analog = std::get<std::shared_ptr<AnalogTimeSeries>>(*out_var);
        REQUIRE(out_analog != nullptr);
        REQUIRE(out_analog->getNumSamples() == 4U);

        // Provenance mapping must be a PiecewiseRunMap mapping chronological dst -> exact src flat indices
        REQUIRE(std::holds_alternative<PiecewiseRunMap>(prov.mapping));
        std::vector<std::size_t> src_indices;
        REQUIRE(tryMapDstToSrcIndices(prov.mapping, 0U, src_indices));
        CHECK(src_indices == std::vector<std::size_t>{2U});// t=3
        REQUIRE(tryMapDstToSrcIndices(prov.mapping, 1U, src_indices));
        CHECK(src_indices == std::vector<std::size_t>{6U});// t=8
        REQUIRE(tryMapDstToSrcIndices(prov.mapping, 2U, src_indices));
        CHECK(src_indices == std::vector<std::size_t>{0U, 1U});// t=12
        REQUIRE(tryMapDstToSrcIndices(prov.mapping, 3U, src_indices));
        CHECK(src_indices == std::vector<std::size_t>{3U, 4U, 5U});// t=25

        // Also verify fused temporary step composition through DataManagerPipelineExecutor
        nlohmann::json const config = {
                {"steps",
                 nlohmann::json::array({
                         {{"step_id", "coord_tmp"},
                          {"transform_name", "PointCoordinate"},
                          {"input_key", "pts_multi"},
                          {"parameters", nlohmann::json::object()}},
                         {{"step_id", "sum_out"},
                          {"transform_name", "SumReduction"},
                          {"input_key", "coord_tmp"},
                          {"output_key", "pts_multi_sum"},
                          {"parameters", nlohmann::json::object()}},
                 })}};

        DataManagerPipelineExecutor executor(&dm);
        REQUIRE(executor.loadFromJson(config));
        V2PipelineResult const res = executor.execute();
        REQUIRE(res.success);

        EntityId const sum_cid = dm.resolveDataKey("pts_multi_sum");
        REQUIRE(sum_cid.isValid());
        CHECK_THAT(
                dm.resolveTimeElementToRootIds({sum_cid, 0U}, TimeFrameIndex(3), 0U),
                UnorderedEquals(std::vector<EntityId>{m_t3[0]}));
        CHECK_THAT(
                dm.resolveTimeElementToRootIds({sum_cid, 0U}, TimeFrameIndex(8), 0U),
                UnorderedEquals(std::vector<EntityId>{m_t8[0]}));
        CHECK_THAT(
                dm.resolveTimeElementToRootIds({sum_cid, 0U}, TimeFrameIndex(12), 0U),
                UnorderedEquals(std::vector<EntityId>{m_t12[0], m_t12[1]}));
        CHECK_THAT(
                dm.resolveTimeElementToRootIds({sum_cid, 0U}, TimeFrameIndex(25), 0U),
                UnorderedEquals(std::vector<EntityId>{m_t25[0], m_t25[1], m_t25[2]}));
    }
}

TEST_CASE("DataManagerPipelineExecutor injects DerivedPropertyCache into ComputeContext",
          "[TransformsV2][DataManagerIntegration][DerivedPropertyCache]") {
    using namespace Neuralyzer;

    static constexpr char const * kProbeTransformName = "TestPropertyCacheProbeAnalogTransform";
    static DerivedPropertyCache const * observed_cache = nullptr;

    auto & registry = ElementRegistry::instance();
    if (!registry.hasTransform(kProbeTransformName)) {
        ContainerTransformMetadata meta;
        meta.name = kProbeTransformName;
        meta.input_container_type = typeid(AnalogTimeSeries);
        meta.output_container_type = typeid(AnalogTimeSeries);
        meta.params_type = typeid(NoParams);
        registry.registerContainerTransform<AnalogTimeSeries, AnalogTimeSeries, NoParams>(
                kProbeTransformName,
                [](AnalogTimeSeries const & input,
                   NoParams const & /*params*/,
                   ComputeContext const & ctx) -> std::shared_ptr<AnalogTimeSeries> {
                    observed_cache = ctx.property_cache;
                    auto const moments = queryProperty<AnalogMomentsTag>(ctx.property_cache, input);
                    std::vector<float> centered;
                    centered.reserve(input.getNumSamples());
                    for (float const v: input.getAnalogTimeSeries()) {
                        centered.push_back(v - static_cast<float>(moments->mean));
                    }
                    return std::make_shared<AnalogTimeSeries>(std::move(centered), input.getNumSamples());
                },
                meta);
    }

    observed_cache = nullptr;

    DataManager dm;
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3});
    REQUIRE(dm.setTime(TimeKey("cam"), tf));

    auto sig = std::make_shared<AnalogTimeSeries>(std::vector<float>{10.f, 20.f, 30.f, 40.f}, 4U);
    dm.setData<AnalogTimeSeries>("probe_in", sig, TimeKey("cam"));
    REQUIRE(dm.propertyCache().entryCount() == 0U);

    nlohmann::json const config = {
            {"steps",
             nlohmann::json::array({{{"step_id", "probe_step"},
                                     {"transform_name", kProbeTransformName},
                                     {"input_key", "probe_in"},
                                     {"output_key", "probe_out"},
                                     {"parameters", nlohmann::json::object()}}})}};

    DataManagerPipelineExecutor executor(&dm);
    REQUIRE(executor.loadFromJson(config));
    V2PipelineResult const res = executor.execute();
    REQUIRE(res.success);

    // Executor injected dm.propertyCache() into ComputeContext and populated the cache entry
    CHECK(observed_cache == &dm.propertyCache());
    CHECK(dm.propertyCache().entryCount() == 1U);

    auto out_sig = dm.getData<AnalogTimeSeries>("probe_out");
    REQUIRE(out_sig != nullptr);
    REQUIRE(out_sig->getNumSamples() == 4U);
    CHECK(out_sig->getAnalogTimeSeries()[0] == -15.f);
    CHECK(out_sig->getAnalogTimeSeries()[3] == 15.f);
}

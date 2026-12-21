/**
 * @file test_transform_lineage_integration.test.cpp
 * @brief Integration tests verifying TransformsV2 pipeline execution composed with
 *        EntityRegistry OpNode provenance mappings and IPayloadProvider root EntityId resolution
 */
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Masks/Mask_Data.hpp"
#include "TransformsV2/algorithms/MaskArea/MaskArea.hpp"
#include "TransformsV2/algorithms/SumReduction/SumReduction.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include <cstddef>
#include <memory>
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
    auto areas = std::get<std::shared_ptr<RaggedAnalogTimeSeries>>(result_variant);
    dm.setData<RaggedAnalogTimeSeries>("mask_areas", areas, TimeKey("time"));

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const areas_cid = dm.resolveDataKey("mask_areas");
    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .role = OpInputRole::PrimarySignal}},
                    .outputs = {OpOutputEdge{
                            .target = {areas_cid, 0U},
                            .mapping = AffineBijection1To1{.element_count = areas->getTotalValueCount()}}},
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
    auto areas = std::get<std::shared_ptr<RaggedAnalogTimeSeries>>(areas_variant);
    dm.setData<RaggedAnalogTimeSeries>("mask_areas", areas, TimeKey("time"));

    SumReductionParams const sum_params;
    auto sums_variant = TransformPipeline()
                                .addStep("SumReduction", sum_params)
                                .execute<RaggedAnalogTimeSeries>(*areas);
    auto totals = std::get<std::shared_ptr<AnalogTimeSeries>>(sums_variant);
    dm.setData<AnalogTimeSeries>("total_areas", totals, TimeKey("time"));

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const areas_cid = dm.resolveDataKey("mask_areas");
    EntityId const totals_cid = dm.resolveDataKey("total_areas");

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .role = OpInputRole::PrimarySignal}},
                    .outputs = {OpOutputEdge{
                            .target = {areas_cid, 0U},
                            .mapping = AffineBijection1To1{.element_count = areas->getTotalValueCount()}}},
                    .steps = {StepRecipe{.operation_name = "CalculateMaskArea", .params_json = "{}"}}}) !=
            0U);

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {areas_cid, 0U}, .role = OpInputRole::PrimarySignal}},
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

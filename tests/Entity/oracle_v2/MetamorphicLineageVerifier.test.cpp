/**
 * @file MetamorphicLineageVerifier.test.cpp
 * @brief Deterministic unit and fault-injection tests for counterfactual metamorphic lineage
 *        verification (`Laws M1 & M2`) over `TransformsV2` provenance edges.
 */
#include "oracle_v2/MetamorphicLineageVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/masks.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/algorithms/AnalogDifference/AnalogDifference.hpp"
#include "TransformsV2/algorithms/ImputeShortGaps/ImputeShortGaps.hpp"
#include "TransformsV2/algorithms/LineSubsegment/LineSubsegment.hpp"
#include "TransformsV2/algorithms/MaskToLine/MaskToLine.hpp"
#include "TransformsV2/algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.hpp"
#include "TransformsV2/algorithms/Temporal/NormalizeTime.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;
using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::Lineage::OpNode;
using Neuralyzer::Entity::Lineage::OpOutputEdge;
using Neuralyzer::Entity::Lineage::PointwiseCoupling;
using Neuralyzer::Entity::Lineage::StepRecipe;
using Neuralyzer::Entity::Lineage::WindowStencil;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshotInto;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::verifyPipelineMetamorphicLineage;
using Neuralyzer::Transforms::V2::commitHostedPipelineOpNode;
using Neuralyzer::Transforms::V2::executePipelineWithProvenance;
using Neuralyzer::Transforms::V2::PipelineExecutionProvenance;
using Neuralyzer::Transforms::V2::ShiftDigitalEventSeriesParams;
using Neuralyzer::Transforms::V2::snapshotHostedContainerVersion;
using Neuralyzer::Transforms::V2::TransformPipeline;
using Neuralyzer::Transforms::V2::Examples::AnalogDifferenceParams;
using Neuralyzer::Transforms::V2::Examples::DifferenceMethod;
using Neuralyzer::Transforms::V2::Examples::LineSubsegmentParams;
using Neuralyzer::Transforms::V2::Examples::MaskToLineParams;
using Neuralyzer::Transforms::V2::Examples::PruneOverlappingIntervalsParams;

[[nodiscard]] std::shared_ptr<TimeFrame> makeStrideClock(
        std::size_t const count,// NOLINT(bugprone-easily-swappable-parameters)
        int const stride) {
    std::vector<int> ticks(count);
    for (std::size_t i = 0U; i < count; ++i) {
        ticks[i] = static_cast<int>(i) * stride;
    }
    return std::make_shared<TimeFrame>(std::move(ticks));
}

[[nodiscard]] Mask2D makeHorizontalBarMask(uint32_t const y_row, uint32_t const x_start) {
    std::vector<Point2D<uint32_t>> pts;
    for (uint32_t dy = 0U; dy < 3U; ++dy) {
        for (uint32_t dx = 0U; dx < 8U; ++dx) {
            pts.emplace_back(x_start + dx, y_row + dy);
        }
    }
    return Mask2D(std::move(pts));
}

struct DerivedPipelineTarget {
    std::string src_key;
    std::string dst_key;
};

[[nodiscard]] EntityId executeAndStoreDerived(
        DataManager & dm,
        DerivedPipelineTarget const & target,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_prov) {
    auto const src_var = dm.getDataVariant(target.src_key);
    REQUIRE(src_var.has_value());
    if (!src_var.has_value()) {
        return EntityId{0};
    }
    DataTypeVariant const out_var =
            executePipelineWithProvenance(*src_var, pipeline, out_prov);
    auto const write_res = dm.writeData(
            target.dst_key,
            out_var,
            TimeKey("time"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(write_res.status == ContainerWriteStatus::Success);
    std::vector<OpInputEdge> const in_edges{OpInputEdge{
            .source = snapshotHostedContainerVersion(dm, target.src_key),
            .kind = OpInputKind::DataContainer,
            .input_slot_idx = 0U}};
    REQUIRE(commitHostedPipelineOpNode(dm, target.dst_key, in_edges, out_prov, 0U) != 0U);
    return write_res.container_id;
}

}// namespace

TEST_CASE("ShadowOracle Metamorphic - 1-bit shift in BitmaskSurvivor1To1 fails Laws M1 and M2",
          "[Entity][ShadowOracle][TransformsV2][Metamorphic]") {
    DataManager dm;
    commands::CommandGuard const guard;
    auto tf = makeStrideClock(20U, 10);
    dm.removeTime(TimeKey("time"));
    dm.setTime(TimeKey("time"), tf);

    auto masks = std::make_shared<MaskData>();
    masks->setTimeFrame(tf);
    masks->addAtTime(TimeFrameIndex{0}, makeHorizontalBarMask(4U, 2U), NotifyObservers::No);
    masks->addAtTime(TimeFrameIndex{1}, Mask2D{}, NotifyObservers::No);
    masks->addAtTime(TimeFrameIndex{2}, makeHorizontalBarMask(12U, 4U), NotifyObservers::No);
    masks->addAtTime(TimeFrameIndex{3}, Mask2D{}, NotifyObservers::No);
    masks->addAtTime(TimeFrameIndex{4}, makeHorizontalBarMask(20U, 6U), NotifyObservers::No);

    auto const src_write = dm.writeData("masks", masks, TimeKey("time"), ContainerWriteOptions{});
    REQUIRE(src_write.status == ContainerWriteStatus::Success);
    EntityId const src_cid = src_write.container_id;

    TransformPipeline pipeline;
    pipeline.addStep("MaskToLine", MaskToLineParams{});

    PipelineExecutionProvenance prov;
    EntityId const dst_cid = executeAndStoreDerived(
            dm, DerivedPipelineTarget{.src_key = "masks", .dst_key = "lines"}, pipeline, prov);
    auto const * bm = std::get_if<BitmaskSurvivor1To1>(&prov.mapping);
    REQUIRE(bm != nullptr);
    REQUIRE(bm->sourceCount() == 5U);
    REQUIRE(bm->survivorCount() == 3U);

    // 1. Exact provenance passes Laws M1 & M2 with zero DataManager / EntityRegistry mutations
    IdentitySnapshot before_snap;
    IdentitySnapshot after_snap;
    captureIdentitySnapshotInto(dm, before_snap);
    std::size_t const slots_before = dm.entityRegistry()->slotCount();

    std::mt19937_64 rng(0xB17F00DULL);// NOLINT(cert-msc51-cpp)
    auto const clean = verifyPipelineMetamorphicLineage(dm, pipeline, src_cid, dst_cid, rng, 8U);
    INFO(clean.formatReport());
    REQUIRE(clean.ok);
    CHECK(clean.law_m1_checks == 3U);
    CHECK(clean.law_m2_checks == 3U);

    captureIdentitySnapshotInto(dm, after_snap);
    CHECK(dm.entityRegistry()->slotCount() == slots_before);
    CHECK(before_snap == after_snap);

    // 2. Deliberately shift BitmaskSurvivor1To1 ({0,2,4} -> {0,1,2}) -> must fail Laws M1 & M2
    auto const masks_var = dm.getDataVariant("masks");
    REQUIRE(masks_var.has_value());
    if (!masks_var.has_value()) {
        return;
    }
    PipelineExecutionProvenance bad_prov;
    DataTypeVariant const bad_var = executePipelineWithProvenance(*masks_var, pipeline, bad_prov);
    auto const bad_write = dm.writeData(
            "lines_shifted_bm",
            bad_var,
            TimeKey("time"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(bad_write.status == ContainerWriteStatus::Success);

    OpNode corrupt_op;
    corrupt_op.inputs.push_back(OpInputEdge{
            .source = snapshotHostedContainerVersion(dm, "masks"),
            .kind = OpInputKind::DataContainer,
            .input_slot_idx = 0U});
    std::vector<std::size_t> const shifted{0U, 1U, 2U};
    corrupt_op.outputs.push_back(OpOutputEdge{
            .target = dm.entityRegistry()->versionedId(bad_write.container_id),
            .mapping = BitmaskSurvivor1To1::fromSurvivorIndices(5U, shifted),
            .stencil = PointwiseCoupling{},
            .mapping_input_slot = 0U});
    corrupt_op.steps = prov.steps;
    auto const corrupt_op_id = dm.getEntityRegistry()->commitOpNode(std::move(corrupt_op));
    REQUIRE(corrupt_op_id != 0U);

    auto const corrupt =
            verifyPipelineMetamorphicLineage(dm, pipeline, src_cid, bad_write.container_id, rng, 8U);
    INFO(corrupt.formatReport());
    REQUIRE_FALSE(corrupt.ok);
    CHECK_FALSE(corrupt.violations.empty());
}

TEST_CASE("ShadowOracle Metamorphic - Shrinking WindowStencil radius by 1 sample fails Laws M1 and M2",
          "[Entity][ShadowOracle][TransformsV2][Metamorphic]") {
    DataManager dm;
    commands::CommandGuard const guard;
    auto tf = makeStrideClock(20U, 10);
    dm.removeTime(TimeKey("time"));
    dm.setTime(TimeKey("time"), tf);

    std::vector<float> vals;
    std::vector<TimeFrameIndex> times;
    vals.reserve(20U);
    times.reserve(20U);
    for (std::size_t i = 0U; i < 20U; ++i) {
        vals.push_back(static_cast<float>(i * i) * 0.25f);
        times.emplace_back(static_cast<std::int64_t>(i));
    }
    auto analog = std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));
    analog->setTimeFrame(tf);

    auto const src_write = dm.writeData("sig", analog, TimeKey("time"), ContainerWriteOptions{});
    REQUIRE(src_write.status == ContainerWriteStatus::Success);

    AnalogDifferenceParams params;
    params.window = 2;
    params.method = DifferenceMethod::Central;
    TransformPipeline pipeline;
    pipeline.addStep("AnalogDifference", params);

    PipelineExecutionProvenance prov;
    EntityId const dst_cid = executeAndStoreDerived(
            dm, DerivedPipelineTarget{.src_key = "sig", .dst_key = "sig_diff"}, pipeline, prov);
    auto const * ws = std::get_if<WindowStencil>(&prov.stencil);
    REQUIRE(ws != nullptr);
    REQUIRE(ws->past_extent == 2);
    REQUIRE(ws->future_extent == 2);

    std::mt19937_64 rng(0x57E4C11ULL);// NOLINT(cert-msc51-cpp)
    auto const clean =
            verifyPipelineMetamorphicLineage(dm, pipeline, src_write.container_id, dst_cid, rng, 16U);
    INFO(clean.formatReport());
    REQUIRE(clean.ok);
    CHECK(clean.law_m1_checks > 0U);
    CHECK(clean.law_m2_checks > 0U);

    // Shrink WindowStencil radius from 2 -> 1 sample -> must fail Laws M1 & M2
    auto const sig_var = dm.getDataVariant("sig");
    REQUIRE(sig_var.has_value());
    if (!sig_var.has_value()) {
        return;
    }
    PipelineExecutionProvenance bad_prov;
    DataTypeVariant const bad_var = executePipelineWithProvenance(*sig_var, pipeline, bad_prov);
    auto const bad_write = dm.writeData(
            "sig_diff_shrunk",
            bad_var,
            TimeKey("time"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(bad_write.status == ContainerWriteStatus::Success);

    OpNode shrunk_op;
    shrunk_op.inputs.push_back(OpInputEdge{
            .source = snapshotHostedContainerVersion(dm, "sig"),
            .kind = OpInputKind::DataContainer,
            .input_slot_idx = 0U});
    shrunk_op.outputs.push_back(OpOutputEdge{
            .target = dm.entityRegistry()->versionedId(bad_write.container_id),
            .mapping = prov.mapping,
            .stencil = WindowStencil{
                    .past_extent = 1,
                    .future_extent = 1,
                    .in_clock_ticks = false,
                    .noise_variance_gain = 0.5,
                    .second_moment_h2 = 0.0},
            .mapping_input_slot = 0U});
    shrunk_op.steps = prov.steps;
    auto const shrunk_op_id = dm.getEntityRegistry()->commitOpNode(std::move(shrunk_op));
    REQUIRE(shrunk_op_id != 0U);

    auto const shrunk = verifyPipelineMetamorphicLineage(
            dm, pipeline, src_write.container_id, bad_write.container_id, rng, 16U);
    INFO(shrunk.formatReport());
    REQUIRE_FALSE(shrunk.ok);
    CHECK_FALSE(shrunk.violations.empty());
}

TEST_CASE("ShadowOracle Metamorphic - Multi-step MaskToLine -> ExtractLineSubsegment, GlobalMomentCoupling, and ClockTicks shift",
          "[Entity][ShadowOracle][TransformsV2][Metamorphic]") {
    DataManager dm;
    commands::CommandGuard const guard;
    auto tf = makeStrideClock(30U, 10);
    dm.removeTime(TimeKey("time"));
    dm.setTime(TimeKey("time"), tf);
    std::mt19937_64 rng(0xC0FFEE41ULL);// NOLINT(cert-msc51-cpp)

    // 1. Multi-step fused dropping chain: MaskToLine -> ExtractLineSubsegment
    {
        auto masks = std::make_shared<MaskData>();
        masks->setTimeFrame(tf);
        masks->addAtTime(TimeFrameIndex{0}, makeHorizontalBarMask(4U, 2U), NotifyObservers::No);
        masks->addAtTime(TimeFrameIndex{1}, Mask2D{}, NotifyObservers::No);
        masks->addAtTime(TimeFrameIndex{2}, makeHorizontalBarMask(12U, 4U), NotifyObservers::No);
        masks->addAtTime(TimeFrameIndex{3}, makeHorizontalBarMask(20U, 6U), NotifyObservers::No);

        auto const src_w = dm.writeData("m2", masks, TimeKey("time"), ContainerWriteOptions{});
        REQUIRE(src_w.status == ContainerWriteStatus::Success);

        TransformPipeline pipe;
        pipe.addStep("MaskToLine", MaskToLineParams{});
        pipe.addStep("ExtractLineSubsegment", LineSubsegmentParams{});

        PipelineExecutionProvenance prov;
        EntityId const dst_cid = executeAndStoreDerived(
                dm, DerivedPipelineTarget{.src_key = "m2", .dst_key = "m2_sub"}, pipe, prov);
        auto const report =
                verifyPipelineMetamorphicLineage(dm, pipe, src_w.container_id, dst_cid, rng, 8U);
        INFO(report.formatReport());
        REQUIRE(report.ok);
        CHECK(report.law_m1_checks == 3U);
        CHECK(report.law_m2_checks == 3U);
    }

    // 2. GlobalMomentCoupling (PruneOverlappingIntervals): vacuously coupled without false failures
    {
        auto iv = DigitalIntervalSeries::createOverlapping(
                {TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{5}},
                 TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{7}},
                 TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{14}}},
                tf);
        auto const src_w = dm.writeData("iv_ovl", iv, TimeKey("time"), ContainerWriteOptions{});
        REQUIRE(src_w.status == ContainerWriteStatus::Success);

        TransformPipeline pipe;
        pipe.addStep("PruneOverlappingIntervals", PruneOverlappingIntervalsParams{});

        PipelineExecutionProvenance prov;
        EntityId const dst_cid = executeAndStoreDerived(
                dm, DerivedPipelineTarget{.src_key = "iv_ovl", .dst_key = "iv_pruned"}, pipe, prov);
        auto const report =
                verifyPipelineMetamorphicLineage(dm, pipe, src_w.container_id, dst_cid, rng, 8U);
        INFO(report.formatReport());
        REQUIRE(report.ok);
        CHECK(report.global_coupling_outputs == report.sampled_outputs_checked);
        CHECK(report.law_m1_checks == 0U);
        CHECK(report.law_m2_checks == 0U);
    }

    // 3. ClockTicks WindowStencil (ShiftDigitalEventSeries): exact shift passes, pointwise fails
    {
        auto ev = std::make_shared<DigitalEventSeries>();
        ev->setTimeFrame(tf);
        ev->addEvent(TimeFrameIndex{2});
        ev->addEvent(TimeFrameIndex{8});
        ev->addEvent(TimeFrameIndex{15});
        auto const src_w = dm.writeData("ev_src", ev, TimeKey("time"), ContainerWriteOptions{});
        REQUIRE(src_w.status == ContainerWriteStatus::Success);

        TransformPipeline pipe;
        pipe.addStep("ShiftDigitalEventSeries", ShiftDigitalEventSeriesParams{.offset = 20});

        PipelineExecutionProvenance prov;
        EntityId const dst_cid = executeAndStoreDerived(
                dm, DerivedPipelineTarget{.src_key = "ev_src", .dst_key = "ev_shifted"}, pipe, prov);
        auto const report =
                verifyPipelineMetamorphicLineage(dm, pipe, src_w.container_id, dst_cid, rng, 8U);
        INFO(report.formatReport());
        REQUIRE(report.ok);
        CHECK(report.law_m1_checks == 3U);
        CHECK(report.law_m2_checks == 3U);
    }

    // 4. Densely packed DigitalEventSeries under chained NormalizeDigitalEventSeriesRelative:
    //    order-preserving perturbations must not cross unperturbed ancestors and reorder indices.
    {
        auto ev = std::make_shared<DigitalEventSeries>();
        ev->setTimeFrame(tf);
        for (std::int64_t const frame: {2, 3, 6, 7, 10, 11}) {
            ev->addEvent(TimeFrameIndex{frame});
        }
        auto const src_w = dm.writeData("ev_dense", ev, TimeKey("time"), ContainerWriteOptions{});
        REQUIRE(src_w.status == ContainerWriteStatus::Success);

        TransformPipeline pipe;
        pipe.addStep(
                "NormalizeDigitalEventSeriesRelative",
                Neuralyzer::Transforms::V2::NormalizeTimeParamsV2{
                        .alignment_time = ClockTicks{20}});
        pipe.addStep(
                "NormalizeDigitalEventSeriesRelative",
                Neuralyzer::Transforms::V2::NormalizeTimeParamsV2{
                        .alignment_time = ClockTicks{-10}});

        PipelineExecutionProvenance prov;
        EntityId const dst_cid = executeAndStoreDerived(
                dm, DerivedPipelineTarget{.src_key = "ev_dense", .dst_key = "ev_dense_norm"}, pipe, prov);
        auto const report =
                verifyPipelineMetamorphicLineage(dm, pipe, src_w.container_id, dst_cid, rng, 16U);
        INFO(report.formatReport());
        REQUIRE(report.ok);
        CHECK(report.law_m1_checks == 6U);
        CHECK(report.law_m2_checks == 6U);
    }

    // 5. Chained ImputeShortGaps -> AnalogDifference on sparse gapped analog series:
    //    PiecewiseRunMap provenance + ClockTicks/auto WindowStencil satisfy Laws M1 & M2.
    {
        auto sig = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{0.0f, 1.0f, 3.0f, 4.0f, 5.0f, 12.0f, 13.0f, 15.0f, 16.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{3},
                        TimeFrameIndex{4}, TimeFrameIndex{5}, TimeFrameIndex{12},
                        TimeFrameIndex{13}, TimeFrameIndex{15}, TimeFrameIndex{16}});
        sig->setTimeFrame(tf);
        auto const src_w = dm.writeData("ana_impute_src", sig, TimeKey("time"), ContainerWriteOptions{});
        REQUIRE(src_w.status == ContainerWriteStatus::Success);

        // 5a. Explicit ClockTicks stencils on both steps (in_clock_ticks = true)
        {
            TransformPipeline pipe;
            pipe.addStep(
                    "ImputeShortGaps",
                    Neuralyzer::Transforms::V2::Examples::ImputeShortGapsParams{
                            .method = Neuralyzer::Transforms::V2::Examples::TemporalImputationMethod::Linear,
                            .max_bridge_ticks = 20});
            AnalogDifferenceParams diff_params;
            diff_params.method = DifferenceMethod::Central;
            diff_params.window = 1;
            diff_params.edge_policy = Neuralyzer::Transforms::V2::Examples::DifferenceEdgePolicy::Clamp;
            diff_params.gap_policy.max_gap_ticks = 15;
            pipe.addStep("AnalogDifference", diff_params);

            PipelineExecutionProvenance prov;
            EntityId const dst_cid = executeAndStoreDerived(
                    dm,
                    DerivedPipelineTarget{.src_key = "ana_impute_src", .dst_key = "ana_impute_diff_ticks"},
                    pipe,
                    prov);
            auto const report =
                    verifyPipelineMetamorphicLineage(dm, pipe, src_w.container_id, dst_cid, rng, 16U);
            INFO(report.formatReport());
            REQUIRE(report.ok);
            CHECK(report.law_m1_checks > 0U);
            CHECK(report.law_m2_checks > 0U);
        }

        // 5b. Auto-cadence stencils on both steps (in_clock_ticks = false)
        {
            TransformPipeline pipe;
            pipe.addStep(
                    "ImputeShortGaps",
                    Neuralyzer::Transforms::V2::Examples::ImputeShortGapsParams{
                            .method = Neuralyzer::Transforms::V2::Examples::TemporalImputationMethod::Linear,
                            .max_bridge_ticks = 0});
            pipe.addStep(
                    "AnalogDifference",
                    AnalogDifferenceParams{
                            .method = DifferenceMethod::Central,
                            .window = 1});

            PipelineExecutionProvenance prov;
            EntityId const dst_cid = executeAndStoreDerived(
                    dm,
                    DerivedPipelineTarget{.src_key = "ana_impute_src", .dst_key = "ana_impute_diff_auto"},
                    pipe,
                    prov);
            auto const report =
                    verifyPipelineMetamorphicLineage(dm, pipe, src_w.container_id, dst_cid, rng, 16U);
            INFO(report.formatReport());
            REQUIRE(report.ok);
            CHECK(report.law_m1_checks > 0U);
            CHECK(report.law_m2_checks > 0U);
        }
    }
}

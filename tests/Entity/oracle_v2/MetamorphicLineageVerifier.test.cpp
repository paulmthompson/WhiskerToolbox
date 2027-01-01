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
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/algorithms/AnalogDifference/AnalogDifference.hpp"
#include "TransformsV2/algorithms/EventToInterval/EventToInterval.hpp"
#include "TransformsV2/algorithms/ImputeShortGaps/ImputeShortGaps.hpp"
#include "TransformsV2/algorithms/IntervalMetric/IntervalMetric.hpp"
#include "TransformsV2/algorithms/IntervalToTick/IntervalToTick.hpp"
#include "TransformsV2/algorithms/LineLength/LineLength.hpp"
#include "TransformsV2/algorithms/LineSubsegment/LineSubsegment.hpp"
#include "TransformsV2/algorithms/MaskToLine/MaskToLine.hpp"
#include "TransformsV2/algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.hpp"
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"
#include "TransformsV2/algorithms/Temporal/NormalizeTime.hpp"
#include "TransformsV2/algorithms/TensorCAR/TensorCAR.hpp"
#include "TransformsV2/algorithms/TensorCentralDifference/TensorCentralDifference.hpp"
#include "TransformsV2/algorithms/TensorWhitening/TensorWhitening.hpp"
#include "TransformsV2/algorithms/TickToInterval/TickToInterval.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/ElementRegistryRegistration.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/PipelineDescriptorBuilder.hpp"
#include "TransformsV2/extension/RangeReductionTypes.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "stochastic/TensorDesignFuzzFixtures.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <stdexcept>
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
    auto const out_var =
            executePipelineWithProvenance(*src_var, pipeline, out_prov);
    REQUIRE(out_var.has_value());
    auto const write_res = dm.writeData(
            target.dst_key,
            *out_var,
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

    auto mb = MaskData::builder();
    mb.append(TimeFrameIndex{0}, makeHorizontalBarMask(4U, 2U));
    mb.append(TimeFrameIndex{1}, Mask2D{});
    mb.append(TimeFrameIndex{2}, makeHorizontalBarMask(12U, 4U));
    mb.append(TimeFrameIndex{3}, Mask2D{});
    mb.append(TimeFrameIndex{4}, makeHorizontalBarMask(20U, 6U));
    auto masks = std::move(mb).build(tf);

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
    auto const bad_var = executePipelineWithProvenance(*masks_var, pipeline, bad_prov);
    REQUIRE(bad_var.has_value());
    auto const bad_write = dm.writeData(
            "lines_shifted_bm",
            *bad_var,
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
    auto const bad_var = executePipelineWithProvenance(*sig_var, pipeline, bad_prov);
    REQUIRE(bad_var.has_value());
    auto const bad_write = dm.writeData(
            "sig_diff_shrunk",
            *bad_var,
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
        auto mb = MaskData::builder();
        mb.append(TimeFrameIndex{0}, makeHorizontalBarMask(4U, 2U));
        mb.append(TimeFrameIndex{1}, Mask2D{});
        mb.append(TimeFrameIndex{2}, makeHorizontalBarMask(12U, 4U));
        mb.append(TimeFrameIndex{3}, makeHorizontalBarMask(20U, 6U));
        auto masks = std::move(mb).build(tf);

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
        auto ev = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{2}, TimeFrameIndex{8}, TimeFrameIndex{15}});
        ev->setTimeFrame(tf);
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
        auto ev = std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                TimeFrameIndex{2},
                TimeFrameIndex{3},
                TimeFrameIndex{6},
                TimeFrameIndex{7},
                TimeFrameIndex{10},
                TimeFrameIndex{11}});
        ev->setTimeFrame(tf);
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

namespace {

struct FaultInjectedAnalogParams {
    float scale = 1.0f;
};

bool g_arm_fault_injected_out_of_range = false;

struct ScopedFaultInjectionArm {
    ScopedFaultInjectionArm() noexcept { g_arm_fault_injected_out_of_range = true; }
    ~ScopedFaultInjectionArm() { g_arm_fault_injected_out_of_range = false; }
    ScopedFaultInjectionArm(ScopedFaultInjectionArm const &) = delete;
    ScopedFaultInjectionArm & operator=(ScopedFaultInjectionArm const &) = delete;
};

constexpr char kFaultInjectedTransformName[] = "__OracleTestFaultInjectedOutOfRange__";

void ensureFaultInjectedTransformRegistered() {
    auto & reg = Neuralyzer::Transforms::V2::ElementRegistry::instance();
    if (reg.isContainerTransform(kFaultInjectedTransformName)) {
        return;
    }
    Neuralyzer::Transforms::V2::Examples::registerPipelineStepFactoryFor<FaultInjectedAnalogParams>();
    Neuralyzer::Transforms::V2::ContainerTransformMetadata meta{};
    meta.name = kFaultInjectedTransformName;
    meta.description = "Fault-injection test transform (identity when disarmed)";
    meta.category = "Tests";
    meta.is_expensive = true;
    meta.is_deterministic = true;
    meta.supports_cancellation = false;
    static auto const s_transform_reg =
            Neuralyzer::Transforms::V2::RegisterContainerTransform<
                    AnalogTimeSeries,
                    AnalogTimeSeries,
                    FaultInjectedAnalogParams>(
                    kFaultInjectedTransformName,
                    [](AnalogTimeSeries const & in,
                       FaultInjectedAnalogParams const & p,
                       Neuralyzer::Transforms::V2::ComputeContext const &)
                            -> std::shared_ptr<AnalogTimeSeries> {
                        if (g_arm_fault_injected_out_of_range) {
                            throw std::out_of_range("synthetic out_of_range fault in transform kernel");
                        }
                        auto const vals = in.getAnalogTimeSeries();
                        std::vector<float> out_vals(vals.begin(), vals.end());
                        for (float & v: out_vals) {
                            v *= p.scale;
                        }
                        auto out = std::make_shared<AnalogTimeSeries>(
                                std::move(out_vals), in.getTimeSeries());
                        out->setTimeFrame(in.getTimeFrame());
                        return out;
                    },
                    std::move(meta));
    (void) s_transform_reg;
}

}// namespace

TEST_CASE("ShadowOracle Fault Injection - RunTransformsV2Pipeline and metamorphic replay propagate kernel bugs unswallowed while returning PipelineError on operational rejections",
          "[Entity][ShadowOracle][TransformsV2][FaultInjection]") {
    ensureFaultInjectedTransformRegistered();

    auto dm = std::make_shared<DataManager>();
    auto tf = makeStrideClock(16U, 10);
    {
        commands::CommandGuard const guard;
        dm->removeTime(TimeKey("time"));
        dm->setTime(TimeKey("time"), tf);
        auto sig = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f},
                std::vector<TimeFrameIndex>{
                        TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});
        sig->setTimeFrame(tf);
        REQUIRE(dm->writeData("sig", sig, TimeKey("time"), ContainerWriteOptions{}).ok());
        auto masks_b = MaskData::builder();
        masks_b.append(TimeFrameIndex{0}, makeHorizontalBarMask(2U, 2U));
        auto masks = std::move(masks_b).build(tf);
        REQUIRE(dm->writeData("masks", masks, TimeKey("time"), ContainerWriteOptions{}).ok());
    }

    // 1. Operational errors return structured PipelineError / CommandResult::error with zero exceptions.
    {
        TransformPipeline unknown_pipe;
        unknown_pipe.addStep("__DefinitelyUnknownTransform__", FaultInjectedAnalogParams{});
        auto const sig_var = dm->getDataVariant("sig");
        REQUIRE(sig_var.has_value());
        auto const unknown_res =
                Neuralyzer::Transforms::V2::executePipeline(*sig_var, unknown_pipe);
        REQUIRE_FALSE(unknown_res.has_value());
        CHECK(unknown_res.error().code ==
              Neuralyzer::Transforms::V2::PipelineErrorCode::UnknownTransform);

        TransformPipeline mask_pipe;
        mask_pipe.addStep("MaskToLine", MaskToLineParams{});
        auto const mismatch_res =
                Neuralyzer::Transforms::V2::executePipeline(*sig_var, mask_pipe);
        REQUIRE_FALSE(mismatch_res.has_value());
        CHECK(mismatch_res.error().code ==
              Neuralyzer::Transforms::V2::PipelineErrorCode::InputTypeMismatch);

        std::atomic<bool> cancel_flag{true};
        Neuralyzer::Transforms::V2::ComputeContext cancel_ctx;
        cancel_ctx.is_cancelled = [&cancel_flag]() { return cancel_flag.load(); };
        auto const masks_var = dm->getDataVariant("masks");
        REQUIRE(masks_var.has_value());
        auto const cancel_res =
                Neuralyzer::Transforms::V2::executePipeline(*masks_var, mask_pipe, cancel_ctx);
        REQUIRE_FALSE(cancel_res.has_value());
        CHECK(cancel_res.error().code ==
              Neuralyzer::Transforms::V2::PipelineErrorCode::Cancelled);

        // Chaining NormalizeDigitalEventSeriesRelative -> EventToInterval returns NullContainerOutput
        // without throwing getStoredEvent() std::runtime_error on relative-time DigitalEventSeries.
        auto rel_events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{2}, TimeFrameIndex{5}});
        rel_events->setTimeFrame(tf);
        TransformPipeline rel_to_iv_pipe;
        rel_to_iv_pipe.addStep(
                "NormalizeDigitalEventSeriesRelative",
                Neuralyzer::Transforms::V2::NormalizeTimeParamsV2{.alignment_time = ClockTicks{10}});
        rel_to_iv_pipe.addStep(
                "EventToInterval",
                Neuralyzer::Transforms::V2::Examples::EventToIntervalParams{});
        auto const rel_res = Neuralyzer::Transforms::V2::executePipeline(
                DataTypeVariant{rel_events}, rel_to_iv_pipe);
        REQUIRE_FALSE(rel_res.has_value());
        CHECK(rel_res.error().code ==
              Neuralyzer::Transforms::V2::PipelineErrorCode::NullContainerOutput);
    }

    // 2. When armed, std::out_of_range thrown inside a transform kernel escapes executePipeline,
    //    RunTransformsV2Pipeline::execute(), and verifyPipelineMetamorphicLineage() unswallowed.
    auto const tmp_path =
            std::filesystem::temp_directory_path() / "neuralyzer_fault_injection_pipeline.json";
    {
        std::ofstream out(tmp_path);
        REQUIRE(out.is_open());
        out << R"({"steps":[{"step_id":"fault_step","transform_name":")"
            << kFaultInjectedTransformName
            << R"(","parameters":{"scale":1.0}}]})";
    }

    // Baseline derived output while disarmed so verifyPipelineMetamorphicLineage has a valid OpNode
    TransformPipeline fault_pipe;
    fault_pipe.addStep(kFaultInjectedTransformName, FaultInjectedAnalogParams{.scale = 2.0f});
    EntityId dst_cid{0};
    {
        commands::CommandGuard const guard;
        PipelineExecutionProvenance prov;
        dst_cid = executeAndStoreDerived(
                *dm, DerivedPipelineTarget{.src_key = "sig", .dst_key = "sig_fault_out"}, fault_pipe, prov);
    }
    EntityId const src_cid = dm->resolveDataKey("sig");
    REQUIRE(src_cid.isValid());
    REQUIRE(dst_cid.isValid());

    {
        ScopedFaultInjectionArm const armed;

        auto const sig_var = dm->getDataVariant("sig");
        REQUIRE(sig_var.has_value());
        CHECK_THROWS_AS(
                (void) Neuralyzer::Transforms::V2::executePipeline(*sig_var, fault_pipe),
                std::out_of_range);

        commands::RunTransformsV2Pipeline cmd(commands::RunTransformsV2PipelineParams{
                .input_key = "sig",
                .output_key = "sig_cmd_out",
                .pipeline_path = tmp_path.string(),
                .output_time_key = {}});
        commands::CommandContext cmd_ctx;
        cmd_ctx.data_manager = dm;
        CHECK_THROWS_AS((void) cmd.execute(cmd_ctx), std::out_of_range);

        std::mt19937_64 rng(0xFA017ULL);// NOLINT(cert-msc51-cpp)
        CHECK_THROWS_AS(
                (void) verifyPipelineMetamorphicLineage(*dm, fault_pipe, src_cid, dst_cid, rng, 4U),
                std::out_of_range);
    }

    std::error_code ec;
    (void) std::filesystem::remove(tmp_path, ec);
}

TEST_CASE("ShadowOracle Metamorphic - TensorDesign multi-hop cell lineage, cross-clock windows, and cohorts",
          "[entity][oracle_v2][metamorphic][tensor_design]") {
    using Neuralyzer::Entity::OracleV2::verifyTensorDesignMetamorphicLineage;
    using Neuralyzer::TensorDesign::ColumnSpec;
    using Neuralyzer::TensorDesign::CompiledTensorDesignPlan;
    using Neuralyzer::TensorDesign::DesignSpec;
    using Neuralyzer::TensorDesign::populateDataManager;
    using Neuralyzer::TensorDesign::RowSourceKind;
    using Neuralyzer::Transforms::V2::exportPipelineToDescriptor;
    using Neuralyzer::Transforms::V2::NoReductionParams;

    SECTION("2-hop EventToInterval -> TensorDesign and cross-clock GatherResult windows allocate 0 registry slots") {
        DataManager dm;
        dm.removeTime(TimeKey("time"));
        dm.setTime(TimeKey("time"), makeStrideClock(40U, 10));
        dm.setTime(TimeKey("fast_clk"), makeStrideClock(80U, 5));

        dm.setData(
                "ev_a",
                std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                        TimeFrameIndex{4}, TimeFrameIndex{12}, TimeFrameIndex{24}, TimeFrameIndex{35}}),
                TimeKey("time"));
        dm.setData(
                "ev_fast",
                std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                        TimeFrameIndex{1}, TimeFrameIndex{8}, TimeFrameIndex{25},
                        TimeFrameIndex{48}, TimeFrameIndex{75}}),
                TimeKey("fast_clk"));

        std::vector<float> fast_vals(80, 0.0f);
        std::vector<TimeFrameIndex> fast_tfi;
        for (int i = 0; i < 80; ++i) {
            fast_vals[static_cast<std::size_t>(i)] = static_cast<float>(i) * 2.0f + 1.0f;
            fast_tfi.emplace_back(i);
        }
        dm.setData(
                "ana_fast",
                std::make_shared<AnalogTimeSeries>(std::move(fast_vals), std::move(fast_tfi)),
                TimeKey("fast_clk"));

        // Hop 1: ev_a -> EventToInterval(pre=1, post=2) -> hop_iv
        TransformPipeline e2i_pipe;
        e2i_pipe.addStep(
                "EventToInterval",
                Neuralyzer::Transforms::V2::Examples::EventToIntervalParams{
                        .pre_expansion = TimeFrameIndex{1},
                        .post_expansion = TimeFrameIndex{2}});
        {
            commands::CommandGuard const guard;
            PipelineExecutionProvenance prov;
            REQUIRE(executeAndStoreDerived(
                            dm,
                            DerivedPipelineTarget{.src_key = "ev_a", .dst_key = "hop_iv"},
                            e2i_pipe,
                            prov)
                            .isValid());
        }

        // Hop 2: hop_iv -> TensorDesign (direct IntervalMetric + cross-clock ev_fast & ana_fast gathers)
        TransformPipeline dur_pipe;
        dur_pipe.addStep(
                "IntervalMetric",
                Neuralyzer::Transforms::V2::IntervalMetricParams{
                        .metric = Neuralyzer::Transforms::V2::IntervalScalarMetric::DurationTicks});
        TransformPipeline cnt_pipe;
        cnt_pipe.setRangeReductionErased("EventCount", std::any{NoReductionParams{}});
        TransformPipeline mean_pipe;
        mean_pipe.setRangeReductionErased("MeanValue", std::any{NoReductionParams{}});

        DesignSpec spec;
        spec.tensor_key = "td_2hop_ev";
        spec.output_time_key = "time";
        spec.row_source.kind = RowSourceKind::DataContainer;
        spec.row_source.data_key = "hop_iv";
        ColumnSpec c0;
        c0.name = "dur";
        c0.pipeline = exportPipelineToDescriptor(dur_pipe).value();
        ColumnSpec c1;
        c1.name = "fast_cnt";
        c1.source_key = "ev_fast";
        c1.pipeline = exportPipelineToDescriptor(cnt_pipe).value();
        ColumnSpec c2;
        c2.name = "fast_mean";
        c2.source_key = "ana_fast";
        c2.pipeline = exportPipelineToDescriptor(mean_pipe).value();
        spec.columns = {std::move(c0), std::move(c1), std::move(c2)};
        REQUIRE(populateDataManager(dm, spec));

        IdentitySnapshot before;
        IdentitySnapshot after;
        captureIdentitySnapshotInto(dm, before);

        std::mt19937_64 rng(0x4A201ULL);// NOLINT(cert-msc51-cpp)
        auto const report =
                verifyTensorDesignMetamorphicLineage(dm, dm.resolveDataKey("td_2hop_ev"), rng);
        INFO(report.formatReport());
        CHECK(report.ok);
        CHECK(report.sampled_outputs_checked == 4U);
        CHECK(report.law_m1_checks >= 8U);

        captureIdentitySnapshotInto(dm, after);
        CHECK(before.max_allocated_entity_id == after.max_allocated_entity_id);
        CHECK(before == after);
    }

    SECTION("2-hop MaskToLine -> TensorDesign isolates same-frame sibling masks via resolveElementToRoots") {
        DataManager dm;
        dm.removeTime(TimeKey("time"));
        dm.setTime(TimeKey("time"), makeStrideClock(30U, 10));

        auto mask_builder = MaskData::builder();
        // Two distinct masks on the SAME frame 5, plus masks on frames 12 and 20
        mask_builder.append(TimeFrameIndex{5}, makeHorizontalBarMask(10U, 4U));
        mask_builder.append(TimeFrameIndex{5}, makeHorizontalBarMask(40U, 20U));
        mask_builder.append(TimeFrameIndex{12}, makeHorizontalBarMask(25U, 8U));
        mask_builder.append(TimeFrameIndex{20}, makeHorizontalBarMask(60U, 14U));
        dm.setData("mask_a", std::move(mask_builder).build(dm.getTime(TimeKey("time"))), TimeKey("time"));

        TransformPipeline m2l_pipe;
        m2l_pipe.addStep("MaskToLine", MaskToLineParams{});
        {
            commands::CommandGuard const guard;
            PipelineExecutionProvenance prov;
            REQUIRE(executeAndStoreDerived(
                            dm,
                            DerivedPipelineTarget{.src_key = "mask_a", .dst_key = "hop_line"},
                            m2l_pipe,
                            prov)
                            .isValid());
        }

        TransformPipeline len_pipe;
        len_pipe.addStep("ExtractLineSubsegment", LineSubsegmentParams{});
        len_pipe.addStep("CalculateLineLength");

        DesignSpec spec;
        spec.tensor_key = "td_2hop_mask";
        spec.output_time_key = "time";
        spec.row_source.kind = RowSourceKind::DataContainer;
        spec.row_source.data_key = "hop_line";
        ColumnSpec len_col;
        len_col.name = "sub_len";
        len_col.pipeline = exportPipelineToDescriptor(len_pipe).value();
        spec.columns = {std::move(len_col)};
        REQUIRE(populateDataManager(dm, spec));

        std::mt19937_64 rng(0x4A202ULL);// NOLINT(cert-msc51-cpp)
        auto const report =
                verifyTensorDesignMetamorphicLineage(dm, dm.resolveDataKey("td_2hop_mask"), rng);
        INFO(report.formatReport());
        CHECK(report.ok);
        CHECK(report.law_m1_checks == 4U);
    }

    SECTION("ContainerCohort per-row isolation, GlobalMomentCoupling skip, and under-reported stencil detection") {
        DataManager dm;
        dm.removeTime(TimeKey("time"));
        dm.setTime(TimeKey("time"), makeStrideClock(50U, 10));

        dm.setData(
                "unit_0",
                std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                        TimeFrameIndex{2}, TimeFrameIndex{10}, TimeFrameIndex{20}}),
                TimeKey("time"));
        dm.setData(
                "unit_1",
                std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                        TimeFrameIndex{5}, TimeFrameIndex{15}}),
                TimeKey("time"));
        dm.setData(
                "unit_2",
                std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                        TimeFrameIndex{8}, TimeFrameIndex{18}, TimeFrameIndex{28}, TimeFrameIndex{38}}),
                TimeKey("time"));

        auto & groups = dm.getEntityRegistry()->groupManager();
        GroupId const cohort_gid =
                groups.createContainerCohort("units", DM_DataType::DigitalEvent);
        std::vector<EntityId> const cohort_members = {
                dm.resolveDataKey("unit_0"),
                dm.resolveDataKey("unit_1"),
                dm.resolveDataKey("unit_2")};
        REQUIRE(groups.addEntitiesToGroup(cohort_gid, cohort_members) == 3U);

        TransformPipeline cnt_pipe;
        cnt_pipe.setRangeReductionErased("EventCount", std::any{NoReductionParams{}});

        DesignSpec cohort_spec;
        cohort_spec.tensor_key = "td_cohort";
        cohort_spec.output_time_key = "time";
        cohort_spec.row_source.kind = RowSourceKind::EntityGroup;
        cohort_spec.row_source.group_id = cohort_gid.id;
        ColumnSpec cohort_col;
        cohort_col.name = "spike_count";
        cohort_col.pipeline = exportPipelineToDescriptor(cnt_pipe).value();
        cohort_spec.columns = {std::move(cohort_col)};
        REQUIRE(populateDataManager(dm, cohort_spec));

        std::mt19937_64 rng(0x4A203ULL);// NOLINT(cert-msc51-cpp)
        auto const cohort_report =
                verifyTensorDesignMetamorphicLineage(dm, dm.resolveDataKey("td_cohort"), rng);
        INFO(cohort_report.formatReport());
        CHECK(cohort_report.ok);
        // Each of the 3 rows perturbs the other 2 sibling cohort containers -> 6 M1 checks
        CHECK(cohort_report.law_m1_checks == 6U);

        // 2-hop ContainerCohort -> TensorImputeShortGaps (block transform on cohort tensor) must still
        // treat all elements of unit_j as ancestors of row j while isolating sibling cohort containers.
        TransformPipeline span_pipe;
        span_pipe.setRangeReductionErased("EventTimeSpan", std::any{NoReductionParams{}});
        DesignSpec cohort_span_spec;
        cohort_span_spec.tensor_key = "td_cohort_span";
        cohort_span_spec.output_time_key = "time";
        cohort_span_spec.row_source.kind = RowSourceKind::EntityGroup;
        cohort_span_spec.row_source.group_id = cohort_gid.id;
        ColumnSpec span_col;
        span_col.name = "time_span";
        span_col.pipeline = exportPipelineToDescriptor(span_pipe).value();
        cohort_span_spec.columns = {std::move(span_col)};
        REQUIRE(populateDataManager(dm, cohort_span_spec));

        TransformPipeline impute_pipe;
        impute_pipe.addStep(
                "TensorImputeShortGaps",
                Neuralyzer::Transforms::V2::Examples::ImputeShortGapsParams{});
        DesignSpec hop2_cohort_spec;
        hop2_cohort_spec.tensor_key = "td_cohort_hop2";
        hop2_cohort_spec.output_time_key = "time";
        hop2_cohort_spec.row_source.kind = RowSourceKind::DataContainer;
        hop2_cohort_spec.row_source.data_key = "td_cohort_span";
        ColumnSpec hop2_col;
        hop2_col.name = "imputed";
        hop2_col.pipeline = exportPipelineToDescriptor(impute_pipe).value();
        hop2_cohort_spec.columns = {std::move(hop2_col)};
        REQUIRE(populateDataManager(dm, hop2_cohort_spec));

        auto const hop2_cohort_report =
                verifyTensorDesignMetamorphicLineage(dm, dm.resolveDataKey("td_cohort_hop2"), rng);
        INFO(hop2_cohort_report.formatReport());
        CHECK(hop2_cohort_report.ok);
        CHECK(hop2_cohort_report.law_m1_checks == 6U);

        // GlobalMomentCoupling skip (TensorWhitening over ordinal 2D TensorData)
        dm.setData(
                "ten_src",
                std::make_shared<TensorData>(TensorData::createOrdinal2D(
                        {1.0f, 2.0f, 3.0f, 5.0f, 8.0f, 13.0f, 21.0f, 34.0f},
                        4U,
                        2U,
                        {"c0", "c1"})),
                TimeKey("time"));
        TransformPipeline whiten_pipe;
        whiten_pipe.addStep(
                "TensorWhitening",
                Neuralyzer::Transforms::V2::Examples::TensorWhiteningParams{});
        DesignSpec global_spec;
        global_spec.tensor_key = "td_global";
        global_spec.output_time_key = "time";
        global_spec.row_source.kind = RowSourceKind::DataContainer;
        global_spec.row_source.data_key = "ten_src";
        ColumnSpec whiten_col;
        whiten_col.name = "whitened";
        whiten_col.pipeline = exportPipelineToDescriptor(whiten_pipe).value();
        global_spec.columns = {std::move(whiten_col)};
        REQUIRE(populateDataManager(dm, global_spec));

        auto const global_report =
                verifyTensorDesignMetamorphicLineage(dm, dm.resolveDataKey("td_global"), rng);
        INFO(global_report.formatReport());
        CHECK(global_report.ok);
        CHECK(global_report.global_coupling_outputs == 4U);

        // Negative fault-injection: under-reporting a [-30, +30] window gather as PointwiseCoupling
        // must fail verifyTensorDesignMetamorphicLineage (!report.ok)
        std::vector<float> dense_vals(50, 0.0f);
        std::vector<TimeFrameIndex> dense_tfi;
        for (int i = 0; i < 50; ++i) {
            dense_vals[static_cast<std::size_t>(i)] = static_cast<float>(i + 1);
            dense_tfi.emplace_back(i);
        }
        dm.setData(
                "ana_sig",
                std::make_shared<AnalogTimeSeries>(std::move(dense_vals), std::move(dense_tfi)),
                TimeKey("time"));

        TransformPipeline win_pipe;
        win_pipe.addStep(
                "TickToInterval",
                Neuralyzer::Transforms::V2::TickToIntervalParams{
                        .pre = ClockTicks{30},
                        .post = ClockTicks{30}});
        TransformPipeline sum_pipe;
        sum_pipe.setRangeReductionErased("SumValue", std::any{NoReductionParams{}});

        DesignSpec win_spec;
        win_spec.tensor_key = "td_bad_stencil";
        win_spec.output_time_key = "time";
        win_spec.row_source.kind = RowSourceKind::DataContainer;
        win_spec.row_source.data_key = "unit_0";
        ColumnSpec win_col;
        win_col.name = "win_sum";
        win_col.source_key = "ana_sig";
        win_col.window_pipeline = exportPipelineToDescriptor(win_pipe).value();
        win_col.pipeline = exportPipelineToDescriptor(sum_pipe).value();
        win_spec.columns = {std::move(win_col)};
        REQUIRE(populateDataManager(dm, win_spec));

        // Overwrite OpNode with a forged PointwiseCoupling{} stencil (under-reporting the +-30 window)
        EntityRegistry * const reg = dm.getEntityRegistry();
        EntityId const bad_cid = dm.resolveDataKey("td_bad_stencil");
        auto const orig_op = reg->findProducerOp(reg->versionedId(bad_cid));
        REQUIRE(orig_op.has_value());
        reg->bumpVersion(bad_cid);
        VersionedEntityId const forged_vid = reg->versionedId(bad_cid);
        OpNode forged_op = orig_op.value_or(OpNode{});
        forged_op.outputs[0].target = forged_vid;
        forged_op.outputs[0].stencil = PointwiseCoupling{};
        auto const forged_op_id = reg->commitOpNode(std::move(forged_op));
        REQUIRE(forged_op_id != 0U);

        auto const bad_report = verifyTensorDesignMetamorphicLineage(dm, bad_cid, rng);
        CHECK_FALSE(bad_report.ok);
        CHECK_FALSE(bad_report.violations.empty());
    }

    SECTION("Multi-hop Ordinal TensorDesign over relative-time DigitalEventSeries handles TensorImputeShortGaps and pointwise TensorCAR") {
        DataManager dm;
        commands::CommandGuard const guard;
        auto const clk = makeStrideClock(40U, 10);
        dm.removeTime(TimeKey("time"));
        dm.setTime(TimeKey("time"), clk);

        // Relative-time DigitalEventSeries with EntityId{0} yields RowType::Ordinal on hop 1
        auto const rel_ev = DigitalEventSeries::createFromRelativeClockTicks(
                {ClockTicks{0}, ClockTicks{50}, ClockTicks{120}, ClockTicks{200}, ClockTicks{310}});
        dm.setData("rel_ev", rel_ev, TimeKey("time"));

        std::vector<float> sig_vals;
        std::vector<TimeFrameIndex> sig_times;
        for (int i = 0; i < 40; ++i) {
            sig_times.emplace_back(i);
            sig_vals.push_back((i == 12) ? std::numeric_limits<float>::quiet_NaN()
                                         : static_cast<float>(i) * 1.5f + 2.0f);
        }
        auto const sig = std::make_shared<AnalogTimeSeries>(sig_vals, sig_times);
        sig->setTimeFrame(clk);
        dm.setData("ana_ext", sig, TimeKey("time"));

        DesignSpec hop1_spec;
        hop1_spec.tensor_key = "td_rel_hop1";
        hop1_spec.output_time_key = "time";
        hop1_spec.row_source.kind = RowSourceKind::DataContainer;
        hop1_spec.row_source.data_key = "rel_ev";
        ColumnSpec hop1_c0;
        hop1_c0.name = "c0";
        hop1_c0.source_key = "ana_ext";
        ColumnSpec hop1_c1;
        hop1_c1.name = "c1";
        hop1_c1.source_key = "ana_ext";
        hop1_spec.columns = {std::move(hop1_c0), std::move(hop1_c1)};
        REQUIRE(populateDataManager(dm, hop1_spec));
        REQUIRE(dm.getData<TensorData>("td_rel_hop1")->rowType() == RowType::Ordinal);

        // Hop 2a: TensorImputeShortGaps on Ordinal tensor must promote stencil to GlobalMomentCoupling
        TransformPipeline impute_pipe;
        impute_pipe.addStep(
                "TensorImputeShortGaps",
                Neuralyzer::Transforms::V2::Examples::ImputeShortGapsParams{
                        .method = Neuralyzer::Transforms::V2::Examples::TemporalImputationMethod::ZeroOrderHold,
                        .max_bridge_ticks = 4,
                        .impute_nan_values = true});
        DesignSpec hop2_impute_spec;
        hop2_impute_spec.tensor_key = "td_rel_hop2_impute";
        hop2_impute_spec.output_time_key = "time";
        hop2_impute_spec.row_source.kind = RowSourceKind::DataContainer;
        hop2_impute_spec.row_source.data_key = "td_rel_hop1";
        ColumnSpec impute_col;
        impute_col.name = "imputed";
        impute_col.pipeline = exportPipelineToDescriptor(impute_pipe).value();
        hop2_impute_spec.columns = {std::move(impute_col)};
        REQUIRE(populateDataManager(dm, hop2_impute_spec));

        EntityRegistry const * const reg = dm.getEntityRegistry();
        EntityId const impute_cid = dm.resolveDataKey("td_rel_hop2_impute");
        auto const impute_op = reg->findProducerOp(reg->versionedId(impute_cid));
        REQUIRE(impute_op.has_value());
        if (impute_op.has_value()) {
            REQUIRE_FALSE(impute_op->outputs.empty());
            CHECK(std::holds_alternative<Neuralyzer::Entity::Lineage::GlobalMomentCoupling>(
                    impute_op->outputs[0].stencil));
        }

        std::mt19937_64 rng(0x4A205ULL);// NOLINT(cert-msc51-cpp)
        auto const impute_report = verifyTensorDesignMetamorphicLineage(dm, impute_cid, rng, 5U);
        INFO(impute_report.formatReport());
        CHECK(impute_report.ok);
        CHECK(impute_report.global_coupling_outputs == 5U);

        // Hop 2b: Pointwise TensorCAR on Ordinal tensor walks slot-0 back to rel_ev for row windows
        TransformPipeline car_pipe;
        car_pipe.addStep(
                "TensorCAR",
                Neuralyzer::Transforms::V2::Examples::TensorCARParams{});
        DesignSpec hop2_car_spec;
        hop2_car_spec.tensor_key = "td_rel_hop2_car";
        hop2_car_spec.output_time_key = "time";
        hop2_car_spec.row_source.kind = RowSourceKind::DataContainer;
        hop2_car_spec.row_source.data_key = "td_rel_hop1";
        ColumnSpec car_col;
        car_col.name = "car";
        car_col.pipeline = exportPipelineToDescriptor(car_pipe).value();
        hop2_car_spec.columns = {std::move(car_col)};
        REQUIRE(populateDataManager(dm, hop2_car_spec));

        auto const car_report = verifyTensorDesignMetamorphicLineage(
                dm, dm.resolveDataKey("td_rel_hop2_car"), rng, 5U);
        INFO(car_report.formatReport());
        CHECK(car_report.ok);
        CHECK(car_report.law_m1_checks > 0U);
    }

    SECTION("NormalizeDigitalEventSeriesRelative preserves Law M1/M2 when events exceed a short TimeFrame") {
        DataManager dm;
        dm.removeTime(TimeKey("time"));
        dm.setTime(TimeKey("time"), makeStrideClock(4U, 10));

        dm.setData(
                "ev_short_clk",
                std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                        TimeFrameIndex{1},
                        TimeFrameIndex{2},
                        TimeFrameIndex{13},
                        TimeFrameIndex{15},
                        TimeFrameIndex{22}}),
                TimeKey("time"));

        TransformPipeline norm_pipe;
        norm_pipe.addStep(
                "NormalizeDigitalEventSeriesRelative",
                Neuralyzer::Transforms::V2::NormalizeTimeParamsV2{.alignment_time = ClockTicks{0}});
        {
            commands::CommandGuard const guard;
            PipelineExecutionProvenance prov;
            REQUIRE(executeAndStoreDerived(
                            dm,
                            DerivedPipelineTarget{.src_key = "ev_short_clk", .dst_key = "ev_rel_short"},
                            norm_pipe,
                            prov)
                            .isValid());
        }

        std::mt19937_64 rng(0x4A206ULL);// NOLINT(cert-msc51-cpp)
        auto const report = verifyPipelineMetamorphicLineage(
                dm,
                norm_pipe,
                dm.resolveDataKey("ev_short_clk"),
                dm.resolveDataKey("ev_rel_short"),
                rng,
                8U);
        INFO(report.formatReport());
        CHECK(report.ok);
        CHECK(report.law_m1_checks > 0U);
    }

    SECTION("TensorCentralDifference with max_gap_ticks below boundary clock stride preserves Law M1 past clock end") {
        DataManager dm;
        dm.removeTime(TimeKey("time"));
        auto const short_stride10 = makeStrideClock(40U, 10);
        dm.setTime(TimeKey("time"), short_stride10);

        // 80-row TimeFrameIndex tensor rebound onto 40-frame stride-10 clock (rows 40..79 exceed clock)
        constexpr std::size_t kExtendedRows = 80U;
        constexpr std::size_t kExtendedCols = 2U;
        std::vector<float> flat(kExtendedRows * kExtendedCols, 0.0f);
        for (std::size_t r = 0U; r < kExtendedRows; ++r) {
            flat[r * kExtendedCols] = static_cast<float>(r) * 1.5f + 0.25f;
            flat[r * kExtendedCols + 1U] = static_cast<float>(r * r) * 0.1f;
        }
        auto ts = TimeIndexStorageFactory::createDenseFromZero(kExtendedRows);
        auto td_src = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
                flat,
                kExtendedRows,
                kExtendedCols,
                std::move(ts),
                short_stride10,
                {"f0", "f1"}));
        dm.setData("td_extended", std::move(td_src), TimeKey("time"));

        TransformPipeline cd_pipe;
        cd_pipe.addStep(
                "TensorCentralDifference",
                Neuralyzer::Transforms::V2::Examples::TensorCentralDifferenceParams{
                        .boundary_policy = Neuralyzer::Transforms::V2::Examples::DeltaBoundaryPolicy::Zero,
                        .include_original = true,
                        .scaling = Neuralyzer::Transforms::V2::DerivativeScaling::PerSample,
                        .gap_policy = Neuralyzer::Transforms::V2::SegmentGapPolicy{
                                .respect_gaps = true,
                                .max_gap_ticks = 8,
                                .cadence_multiplier = 3.0}});

        DesignSpec spec;
        spec.tensor_key = "td_cd_extended";
        spec.output_time_key = "time";
        spec.row_source.kind = RowSourceKind::DataContainer;
        spec.row_source.data_key = "td_extended";
        ColumnSpec col;
        col.name = "cd";
        col.source_key = "td_extended";
        col.pipeline = exportPipelineToDescriptor(cd_pipe).value();
        spec.columns = {std::move(col)};
        REQUIRE(populateDataManager(dm, spec));

        std::mt19937_64 rng(0x4A207ULL);// NOLINT(cert-msc51-cpp)
        auto const report = verifyTensorDesignMetamorphicLineage(
                dm, dm.resolveDataKey("td_cd_extended"), rng, 16U);
        INFO(report.formatReport());
        CHECK(report.ok);
        CHECK(report.law_m1_checks > 0U);
    }

    SECTION("Stochastic TensorDesignFuzzFixtures sweep satisfies Law M1 across all row domains") {
        std::mt19937_64 rng(0x4A204ULL);// NOLINT(cert-msc51-cpp)
        std::size_t verified_tables = 0U;
        for (auto const & [json_str, ws_spec]:
             Neuralyzer::TestStochastic::collectTensorDesignJsonSeeds()) {
            DataManager dm;
            Neuralyzer::TestStochastic::populateFuzzTensorDesignWorkspace(dm, ws_spec);
            auto parsed = Neuralyzer::TensorDesign::parseDesignSpecJson(json_str);
            REQUIRE(parsed.has_value());
            if (!populateDataManager(dm, *parsed)) {
                continue;
            }
            EntityId const tid = dm.resolveDataKey(parsed->tensor_key);
            REQUIRE(tid.isValid());
            auto const report = verifyTensorDesignMetamorphicLineage(dm, tid, rng, 8U);
            INFO("spec JSON: " << json_str);
            INFO(report.formatReport());
            REQUIRE(report.ok);
            ++verified_tables;
        }
        CHECK(verified_tables >= 12U);
    }
}

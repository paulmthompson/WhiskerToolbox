/**
 * @file ProvenanceDag.test.cpp
 * @brief Unit tests for ProvenanceDag Merkle hashing, EntityRegistry OpNode arena,
 *        root origin anchors, multi-hop flat-index & ClockTicksWindow resolution, and exporters
 */
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Neuralyzer::Entity::Lineage;

namespace {

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::shared_ptr<TimeFrame> makeUniformClock(int count, int step_ticks) {
    std::vector<int> ticks;
    ticks.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        ticks.push_back(i * step_ticks);
    }
    return std::make_shared<TimeFrame>(ticks);
}

}// namespace

TEST_CASE("ProvenanceDag - OpInputKind round-trip and ConditionFactor encoding",
          "[entity][lineage][provenance]") {
    for (OpInputKind const kind: kAllOpInputKinds) {
        auto const str = opInputKindToString(kind);
        REQUIRE_FALSE(str.empty());
        REQUIRE(opInputKindFromString(str) == kind);
    }
    CHECK_FALSE(opInputKindFromString("NotAKind").has_value());
    CHECK(OpInputEdge{}.kind == OpInputKind::DataContainer);
    CHECK(OpInputEdge{}.input_slot_idx == 0U);

    VersionedEntityId const encoded = encodeConditionFactorEdgeSource(ConditionFactorId{7}, 3U);
    CHECK(encoded.id == EntityId{7});
    CHECK(encoded.version == 3U);
}

TEST_CASE("ProvenanceDag - Acyclic versioned OpNode arena, Mode 2 revisions, and cycle rejection",
          "[entity][lineage][provenance]") {
    EntityRegistry reg;
    EntityId const clk = reg.registerTimeFrame("time");
    EntityId const raw = reg.registerContainer(
            "raw", DM_DataType::Analog, clk, NotifyObservers::No, 1U, ContainerOrigin::LoadedFromFile);
    EntityId const mid = reg.registerContainer(
            "mid", DM_DataType::Analog, clk, NotifyObservers::No, 1U, ContainerOrigin::Derived);

    // Direct self-loop on identical (raw, v=1) -> (raw, v=1) must be rejected
    OpNode const self_loop{
            .inputs = {OpInputEdge{
                    .source = VersionedEntityId{.id = raw, .version = 1U},
                    .kind = OpInputKind::DataContainer}},
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = raw, .version = 1U}}},
            .steps = {StepRecipe{.operation_name = "NoOp", .params_json = "{}"}}};
    CHECK(reg.commitOpNode(self_loop) == 0U);
    CHECK(reg.opNodeCount() == 0U);

    // Valid (raw, v=1) -> (mid, v=1)
    OpNodeId const op1 = reg.commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = VersionedEntityId{.id = raw, .version = 0U},
                    .kind = OpInputKind::DataContainer}},
            .outputs = {OpOutputEdge{
                    .target = VersionedEntityId{.id = mid, .version = 0U},
                    .mapping = AffineBijection1To1{.element_count = 100U},
                    .stencil = PointwiseCoupling{}}},
            .steps = {StepRecipe{.operation_name = "Scale", .params_json = R"({"gain":2.0})"}}});
    REQUIRE(op1 == 1U);
    CHECK(reg.opNodeCount() == 1U);

    auto const stored_op1 = reg.findProducerOp(VersionedEntityId{.id = mid, .version = 0U});
    REQUIRE(stored_op1.has_value());
    if (stored_op1.has_value()) {
        CHECK(stored_op1->op_id == op1);
        CHECK(stored_op1->inputs[0].source == VersionedEntityId{.id = raw, .version = 1U});
        CHECK(stored_op1->outputs[0].target == VersionedEntityId{.id = mid, .version = 1U});
        CHECK(stored_op1->merkle_hash != 0ULL);
    }

    // Two-hop cycle (mid, v=1) -> (raw, v=1) must be rejected
    OpNode const back_edge{
            .inputs = {OpInputEdge{
                    .source = VersionedEntityId{.id = mid, .version = 1U},
                    .kind = OpInputKind::DataContainer}},
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = raw, .version = 1U}}},
            .steps = {StepRecipe{.operation_name = "Cycle", .params_json = "{}"}}};
    CHECK(reg.commitOpNode(back_edge) == 0U);
    CHECK(reg.opNodeCount() == 1U);

    // Valid in-place revision (mid, v=1) -> (mid, v=2) preserves both historical OpNodes
    reg.bumpVersion(mid);
    REQUIRE(reg.editVersion(mid) == 2U);
    OpNodeId const op2 = reg.commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = VersionedEntityId{.id = mid, .version = 1U},
                    .kind = OpInputKind::DataContainer}},
            .outputs = {OpOutputEdge{
                    .target = VersionedEntityId{.id = mid, .version = 2U},
                    .mapping = AffineBijection1To1{.element_count = 100U},
                    .stencil = PointwiseCoupling{}}},
            .steps = {StepRecipe{.operation_name = "Offset", .params_json = R"({"bias":1.0})"}}});
    REQUIRE(op2 == 2U);
    CHECK(reg.opNodeCount() == 2U);
    auto const prod_v1 = reg.findProducerOp(VersionedEntityId{.id = mid, .version = 1U});
    auto const prod_v2 = reg.findProducerOp(VersionedEntityId{.id = mid, .version = 2U});
    REQUIRE(prod_v1.has_value());
    REQUIRE(prod_v2.has_value());
    if (prod_v1.has_value() && prod_v2.has_value()) {
        CHECK(prod_v1->op_id == op1);
        CHECK(prod_v2->op_id == op2);
    }
    CHECK(reg.revisionMerkleHash(VersionedEntityId{.id = mid, .version = 1U}) !=
          reg.revisionMerkleHash(VersionedEntityId{.id = mid, .version = 2U}));
}

TEST_CASE("ProvenanceDag - Single-slot detached preview reuses terminal OpNode with zero arena growth",
          "[entity][lineage][provenance]") {
    EntityRegistry reg;
    EntityId const clk = reg.registerTimeFrame("time");
    EntityId const src = reg.registerContainer("spikes", DM_DataType::DigitalEvent, clk);
    // Unnamed detached preview container (key == "")
    EntityId const preview = reg.registerContainer(
            "", DM_DataType::Tensor, clk, NotifyObservers::No, 1U, ContainerOrigin::Derived);

    OpNodeId first_op_id = 0U;
    std::uint64_t prev_hash = 0ULL;
    for (std::uint32_t drag = 1U; drag <= 60U; ++drag) {
        reg.setEditVersion(preview, drag);
        OpNodeId const op_id = reg.commitOpNode(OpNode{
                .inputs = {OpInputEdge{
                        .source = VersionedEntityId{.id = src, .version = 1U},
                        .kind = OpInputKind::DataContainer}},
                .outputs = {OpOutputEdge{
                        .target = VersionedEntityId{.id = preview, .version = drag}}},
                .steps = {StepRecipe{
                        .operation_name = "GaussianSmooth",
                        .params_json = R"({"sigma":)" + std::to_string(drag) + "}"}}});
        REQUIRE(op_id != 0U);
        if (drag == 1U) {
            first_op_id = op_id;
        } else {
            CHECK(op_id == first_op_id);
            CHECK_FALSE(reg.findProducerOp(
                                   VersionedEntityId{.id = preview, .version = drag - 1U})
                                .has_value());
        }
        std::uint64_t const cur_hash =
                reg.revisionMerkleHash(VersionedEntityId{.id = preview, .version = drag});
        CHECK(cur_hash != prev_hash);
        prev_hash = cur_hash;
    }

    CHECK(reg.opNodeCount() == 1U);
    REQUIRE(reg.findProducerOp(VersionedEntityId{.id = preview, .version = 60U}).has_value());
}

TEST_CASE("ProvenanceDag - Root anchors survive renameContainer and clear on origin transition",
          "[entity][lineage][provenance]") {
    EntityRegistry reg;
    EntityId const clk = reg.registerTimeFrame("time");
    EntityId const loaded = reg.registerContainer("raw_pts", DM_DataType::Points, clk);
    EntityId const synth = reg.registerContainer("sim_wave", DM_DataType::Analog, clk);

    FileOriginRecord const fo{
            .filepath = "/data/session01/pts.csv",
            .format = "csv",
            .data_type = "PointData",
            .load_params_json = R"({"delimiter":","})"};
    reg.setFileOrigin(loaded, fo);
    CHECK(reg.containerOrigin(loaded) == ContainerOrigin::LoadedFromFile);
    REQUIRE(reg.fileOrigin(loaded) == fo);
    std::uint64_t const h_loaded_v1 =
            reg.revisionMerkleHash(VersionedEntityId{.id = loaded, .version = 0U});

    // Rename preserves FileOriginRecord under the same EntityId
    REQUIRE(reg.renameContainer(loaded, "renamed_pts"));
    REQUIRE(reg.fileOrigin(loaded) == fo);

    // Transitioning origin away from LoadedFromFile clears FileOriginRecord automatically
    reg.setContainerOrigin(loaded, ContainerOrigin::ManualInMemory);
    CHECK_FALSE(reg.fileOrigin(loaded).has_value());

    GeneratorRecipeRecord const gr{
            .generator_name = "SineWave",
            .output_type = "AnalogTimeSeries",
            .params_json = R"({"freq":10.0})"};
    reg.setGeneratorRecipe(synth, gr);
    CHECK(reg.containerOrigin(synth) == ContainerOrigin::Synthesized);
    REQUIRE(reg.generatorRecipe(synth) == gr);

    // Upstream edit / anchor difference propagates into downstream Merkle hash
    EntityId const out = reg.registerContainer("derived", DM_DataType::Analog, clk);
    OpNodeId const op_a = reg.commitOpNode(OpNode{
            .inputs = {
                    OpInputEdge{
                            .source = VersionedEntityId{.id = synth, .version = 1U},
                            .kind = OpInputKind::DataContainer},
                    OpInputEdge{
                            .source = encodeConditionFactorEdgeSource(ConditionFactorId{2}, 1U),
                            .kind = OpInputKind::ConditionFactor}},
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = out, .version = 1U}}},
            .steps = {StepRecipe{.operation_name = "ZScore", .params_json = "{}"}}});
    REQUIRE(op_a != 0U);
    std::uint64_t const hash_factor_v1 =
            reg.revisionMerkleHash(VersionedEntityId{.id = out, .version = 1U});

    reg.bumpVersion(out);
    OpNodeId const op_b = reg.commitOpNode(OpNode{
            .inputs = {
                    OpInputEdge{
                            .source = VersionedEntityId{.id = synth, .version = 1U},
                            .kind = OpInputKind::DataContainer},
                    OpInputEdge{
                            .source = encodeConditionFactorEdgeSource(ConditionFactorId{2}, 2U),
                            .kind = OpInputKind::ConditionFactor}},
            .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = out, .version = 2U}}},
            .steps = {StepRecipe{.operation_name = "ZScore", .params_json = "{}"}}});
    REQUIRE(op_b != 0U);
    CHECK(reg.revisionMerkleHash(VersionedEntityId{.id = out, .version = 2U}) != hash_factor_v1);
    CHECK(h_loaded_v1 != hash_factor_v1);

    reg.setContainerOrigin(synth, ContainerOrigin::Derived);
    CHECK_FALSE(reg.generatorRecipe(synth).has_value());
}

TEST_CASE("ProvenanceDag - Multi-hop resolveElementToRoots and cross-clock resolveInfluenceWindow",
          "[entity][lineage][provenance]") {
    EntityRegistry reg;

    // 500 Hz clock (60 ticks/sample) and 100 Hz clock (300 ticks/sample)
    auto const tf_500hz = makeUniformClock(101, 60);
    auto const tf_100hz = makeUniformClock(21, 300);

    EntityId const clk_500 = reg.registerTimeFrame("clk_500");
    EntityId const clk_100 = reg.registerTimeFrame("clk_100");

    EntityId const masks = reg.registerContainer("masks", DM_DataType::Mask, clk_500);
    EntityId const lines = reg.registerContainer("lines", DM_DataType::Line, clk_500);
    EntityId const pole_pts = reg.registerContainer("pole_pts", DM_DataType::Points, clk_500);
    EntityId const areas = reg.registerContainer("areas", DM_DataType::RaggedAnalog, clk_500);
    EntityId const totals = reg.registerContainer("totals", DM_DataType::Analog, clk_100);

    // Hop 1: 5 masks -> 3 surviving lines (indices 1, 3, 4 survive) + 1-sample radius boxcar stencil
    std::array<std::size_t, 3> const survivors{1U, 3U, 4U};
    REQUIRE(reg.commitOpNode(OpNode{
                    .inputs = {
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = masks, .version = 1U},
                                    .kind = OpInputKind::DataContainer},
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = clk_500, .version = 1U},
                                    .kind = OpInputKind::TimeFrameClock}},
                    .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = lines, .version = 1U}, .mapping = BitmaskSurvivor1To1::fromSurvivorIndices(5U, survivors), .stencil = WindowStencil::fromSymmetricBoxcar(1)}},
                    .steps = {StepRecipe{.operation_name = "MaskToLine", .params_json = "{}"}}}) != 0U);

    // Hop 2: binary op (lines [slot 0], pole_pts [slot 1]) -> 3 distances (1:1 mapped only to slot 0)
    REQUIRE(reg.commitOpNode(OpNode{
                    .inputs = {
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = lines, .version = 1U},
                                    .kind = OpInputKind::DataContainer,
                                    .input_slot_idx = 0U},
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = pole_pts, .version = 1U},
                                    .kind = OpInputKind::DataContainer,
                                    .input_slot_idx = 1U}},
                    .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = areas, .version = 1U}, .mapping = AffineBijection1To1{.element_count = 3U}, .stencil = PointwiseCoupling{}, .mapping_input_slot = 0U}},
                    .steps = {StepRecipe{.operation_name = "CalculateLineMinPointDistance", .params_json = "{}"}}}) != 0U);

    // Hop 3: 3 areas across 2 frames ([1, 2]) -> 2 totals via TimeGroupedMapping + [120, 180] tick window
    std::array<std::pair<TimeFrameIndex, std::uint32_t>, 2> const frame_counts{
            {{TimeFrameIndex{0}, 1U}, {TimeFrameIndex{1}, 2U}}};
    REQUIRE(reg.commitOpNode(OpNode{
                    .inputs = {
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = areas, .version = 1U},
                                    .kind = OpInputKind::DataContainer,
                                    .input_slot_idx = 0U},
                            OpInputEdge{
                                    .source = encodeConditionFactorEdgeSource(ConditionFactorId{1}, 1U),
                                    .kind = OpInputKind::ConditionFactor,
                                    .input_slot_idx = 0U}},
                    .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = totals, .version = 1U}, .mapping = TimeGroupedMapping{.kind = TimeGroupKind::AllToOneByTime, .retained_src_frame_rle = TimeGroupedMapping::encodeFrameCountsRle(frame_counts)}, .stencil = IntervalWindowCoupling{.pre_offset_ticks = ClockTicks{120}, .post_offset_ticks = ClockTicks{180}}, .mapping_input_slot = 0U}},
                    .steps = {StepRecipe{.operation_name = "SumReduction", .params_json = "{}"}}}) != 0U);

    // Target flat index 0 in totals -> areas[0] -> lines[0] -> masks[1]
    auto const roots_0 =
            reg.resolveElementToRoots(VersionedEntityId{.id = totals, .version = 0U}, 0U);
    REQUIRE(roots_0.size() == 1U);
    CHECK(roots_0[0] == std::pair{VersionedEntityId{.id = masks, .version = 1U}, std::size_t{1U}});

    // Target flat index 1 in totals -> areas[1, 2] -> lines[1, 2] -> masks[3, 4]
    auto const roots_1 =
            reg.resolveElementToRoots(VersionedEntityId{.id = totals, .version = 0U}, 1U);
    REQUIRE(roots_1.size() == 2U);
    CHECK(roots_1[0] == std::pair{VersionedEntityId{.id = masks, .version = 1U}, std::size_t{3U}});
    CHECK(roots_1[1] == std::pair{VersionedEntityId{.id = masks, .version = 1U}, std::size_t{4U}});

    // Cross-clock backward support dilation; callback also reads reg.isAlive() to verify no mutex deadlock
    auto const support = reg.resolveInfluenceWindow(
            VersionedEntityId{.id = totals, .version = 0U},
            ClockTicksWindow{.start = ClockTicks{1200}, .end = ClockTicks{1500}},
            [&](EntityId clk_id) -> std::shared_ptr<TimeFrame const> {
                REQUIRE(reg.isAlive(clk_id));
                if (clk_id == clk_500) {
                    return tf_500hz;
                }
                if (clk_id == clk_100) {
                    return tf_100hz;
                }
                return nullptr;
            });
    CHECK_FALSE(support.couples_entire_session);
    // Hop 3: [1200, 1500] + [-120, +180] = [1080, 1680]
    // Hop 1 (500 Hz = 60 ticks/sample, radius 1): [1080 - 60, 1680 + 60] = [1020, 1740]
    CHECK(support.start == ClockTicks{1020});
    CHECK(support.end == ClockTicks{1740});

    std::string const mermaid = reg.exportProvenanceMermaid();
    CHECK(mermaid.find("flowchart LR") != std::string::npos);
    CHECK(mermaid.find("MaskToLine") != std::string::npos);
    CHECK(mermaid.find("BitmaskSurvivor1To1") != std::string::npos);
    CHECK(mermaid.find("DataContainer[0]") != std::string::npos);
    CHECK(mermaid.find("[slot 0]") != std::string::npos);

    std::string const json_doc = reg.exportProvenanceJson();
    CHECK(json_doc.find("\"op_nodes\":[") != std::string::npos);
    CHECK(json_doc.find("\"SumReduction\"") != std::string::npos);
    CHECK(json_doc.find("\"kind\":\"DataContainer\"") != std::string::npos);
    CHECK(json_doc.find("\"mapping_input_slot\":0") != std::string::npos);

    std::string const dot_doc = reg.exportProvenanceDot();
    CHECK(dot_doc.find("digraph ProvenanceDag") != std::string::npos);
    CHECK(dot_doc.find("MaskToLine") != std::string::npos);
    CHECK(dot_doc.find("DataContainer[0]") != std::string::npos);

    // Multi-output-edge per target: e.g. Copy combining slot 0 (copied) and slot 1 (retained)
    EntityId const src_b = reg.registerContainer("src_b", DM_DataType::Points, clk_500);
    EntityId const merged_pts = reg.registerContainer("merged_pts", DM_DataType::Points, clk_500);
    REQUIRE(reg.commitOpNode(OpNode{
                    .inputs = {
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = pole_pts, .version = 1U},
                                    .kind = OpInputKind::DataContainer,
                                    .input_slot_idx = 0U},
                            OpInputEdge{
                                    .source = VersionedEntityId{.id = src_b, .version = 1U},
                                    .kind = OpInputKind::DataContainer,
                                    .input_slot_idx = 1U}},
                    .outputs = {OpOutputEdge{.target = VersionedEntityId{.id = merged_pts, .version = 1U}, .mapping = PiecewiseRunMap({ContiguousIndexRun{.dst_start = 0U, .src_start = 2U, .count = 2U}}), .mapping_input_slot = 0U}, OpOutputEdge{.target = VersionedEntityId{.id = merged_pts, .version = 1U}, .mapping = PiecewiseRunMap({ContiguousIndexRun{.dst_start = 2U, .src_start = 0U, .count = 1U}}), .mapping_input_slot = 1U}},
                    .steps = {StepRecipe{.operation_name = "CopyByEntityIds", .params_json = "{}"}}}) != 0U);

    auto const r_slot0 =
            reg.resolveElementToRoots(VersionedEntityId{.id = merged_pts, .version = 0U}, 1U);
    REQUIRE(r_slot0.size() == 1U);
    CHECK(r_slot0[0] ==
          std::pair{VersionedEntityId{.id = pole_pts, .version = 1U}, std::size_t{3U}});

    auto const r_slot1 =
            reg.resolveElementToRoots(VersionedEntityId{.id = merged_pts, .version = 0U}, 2U);
    REQUIRE(r_slot1.size() == 1U);
    CHECK(r_slot1[0] == std::pair{VersionedEntityId{.id = src_b, .version = 1U}, std::size_t{0U}});
}

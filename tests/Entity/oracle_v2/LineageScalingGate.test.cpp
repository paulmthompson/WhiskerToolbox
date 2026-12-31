/**
 * @file LineageScalingGate.test.cpp
 * @brief Empirical O(1)-in-N, O(M)-in-depth, and < 64 KB lineage arena scaling gate at N = 200,000.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/masks.hpp"
#include "DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "oracle_v2/CommandFuzzCatalog.hpp"

#include <catch2/catch_test_macros.hpp>
#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

void execCmd(
        std::shared_ptr<DataManager> const & dm,
        std::string const & cmd_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & raw_json) {
    auto parsed = rfl::json::read<rfl::Generic>(raw_json);
    REQUIRE(parsed);
    commands::CommandSequenceDescriptor seq;
    seq.commands.push_back(commands::CommandDescriptor{
            .command_name = cmd_name,
            .parameters = std::move(parsed.value())});
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    auto const res = commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
    INFO("Command " << cmd_name << " failed: " << res.result.error_message);
    REQUIRE(res.result.success);
}

struct BuiltScalingChain {
    std::shared_ptr<DataManager> dm;
    VersionedEntityId root_masks_vid{};
    VersionedEntityId hop1_lines_vid{};
    VersionedEntityId hop8_vid{};
    VersionedEntityId hop32_vid{};
    std::size_t survivor_count = 0U;
    std::size_t hop1_op_arena_bytes = 0U;
};

[[nodiscard]] std::size_t computeOpNodeArenaBytes(Neuralyzer::Entity::Lineage::OpNode const & op) {
    using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;
    using Neuralyzer::Entity::Lineage::OpInputEdge;
    using Neuralyzer::Entity::Lineage::OpNode;
    using Neuralyzer::Entity::Lineage::OpOutputEdge;
    using Neuralyzer::Entity::Lineage::PiecewiseRunMap;
    using Neuralyzer::Entity::Lineage::RleFrameBoundary;
    using Neuralyzer::Entity::Lineage::StepRecipe;
    using Neuralyzer::Entity::Lineage::TimeGroupedMapping;

    std::size_t bytes = sizeof(OpNode) + op.inputs.capacity() * sizeof(OpInputEdge) +
                        op.outputs.capacity() * sizeof(OpOutputEdge) +
                        op.steps.capacity() * sizeof(StepRecipe);
    for (StepRecipe const & s: op.steps) {
        if (s.operation_name.capacity() > 15U) {
            bytes += s.operation_name.capacity() + 1U;
        }
        if (s.params_json.capacity() > 15U) {
            bytes += s.params_json.capacity() + 1U;
        }
    }
    for (OpOutputEdge const & e: op.outputs) {
        if (auto const * bm = std::get_if<BitmaskSurvivor1To1>(&e.mapping)) {
            bytes += bm->allocatedBytes();
        } else if (auto const * prm = std::get_if<PiecewiseRunMap>(&e.mapping)) {
            bytes += prm->runs().size() * sizeof(Neuralyzer::Entity::Lineage::ContiguousIndexRun) +
                     prm->outliers().size() * sizeof(Neuralyzer::Entity::Lineage::SparseIndexOutlier);
        } else if (auto const * tgm = std::get_if<TimeGroupedMapping>(&e.mapping)) {
            bytes += tgm->retained_src_frame_rle.capacity() * sizeof(RleFrameBoundary);
        }
    }
    return bytes;
}

[[nodiscard]] BuiltScalingChain buildChainForN(std::size_t const num_elements) {
    Neuralyzer::Entity::OracleV2::registerAllEnrolledCommandLibraries();

    BuiltScalingChain out;
    out.dm = std::make_shared<DataManager>();
    {
        commands::CommandGuard const seed_guard;
        std::vector<int> ticks(num_elements);
        for (std::size_t i = 0U; i < num_elements; ++i) {
            ticks[i] = static_cast<int>(i * 2U);
        }
        auto const tf = std::make_shared<TimeFrame>(std::move(ticks));
        REQUIRE(out.dm->setTime(TimeKey("time"), tf, /*overwrite=*/true));

        Mask2D const two_px{std::vector<std::uint32_t>{1U, 2U}, std::vector<std::uint32_t>{1U, 1U}};
        Mask2D const empty_mask{};

        auto mb = MaskData::builder();
        mb.reserve(num_elements);
        for (std::size_t i = 0U; i < num_elements; ++i) {
            bool const drop = ((i % 10U) == 3U);
            mb.append(
                    TimeFrameIndex{static_cast<std::int64_t>(i)},
                    drop ? empty_mask : two_px);
        }
        out.dm->setData("masks_0", std::move(mb).build(tf), TimeKey("time"));

        auto aux_mb = MaskData::builder();
        aux_mb.append(TimeFrameIndex{0}, two_px);
        out.dm->setData("masks_aux", std::move(aux_mb).build(tf), TimeKey("time"));
    }

    EntityRegistry const * reg = out.dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    out.root_masks_vid = reg->versionedId(out.dm->resolveDataKey("masks_0"));
    REQUIRE(out.root_masks_vid.isValid());

    // Hop 1 (M = 1): 10%-drop MaskToLine -> BitmaskSurvivor1To1
    execCmd(out.dm,
            "RunTransformsV2Pipeline",
            R"({"input_key":"masks_0","output_key":"lines_1","inline_pipeline":{"steps":[{"step_id":"m2l","transform_name":"MaskToLine"}]}})");

    EntityId const lines1_cid = out.dm->resolveDataKey("lines_1");
    REQUIRE(lines1_cid.isValid());
    out.hop1_lines_vid = reg->versionedId(lines1_cid);
    auto const lines1_ptr = out.dm->getData<LineData>(lines1_cid);
    REQUIRE(lines1_ptr != nullptr);
    out.survivor_count = lines1_ptr->getTotalEntryCount();

    auto const hop1_op = reg->findProducerOp(out.hop1_lines_vid);
    REQUIRE(hop1_op.has_value());
    if (hop1_op.has_value()) {
        out.hop1_op_arena_bytes = computeOpNodeArenaBytes(*hop1_op);
    }

    // Exercise MoveByEntityIds on sibling masks_aux + RenameData on lines_1 without breaking versioned lineage
    execCmd(out.dm,
            "RenameData",
            R"({"old_key":"lines_1","new_key":"lines_1_renamed"})");
    if (auto const aux_ptr = out.dm->getData<MaskData>("masks_aux");
        aux_ptr != nullptr && aux_ptr->getTotalEntryCount() > 0U) {
        auto mb_dst = MaskData::builder();
        {
            commands::CommandGuard const g;
            out.dm->setData("masks_aux_dst", std::move(mb_dst).build(out.dm->getTime(TimeKey("time"))), TimeKey("time"));
        }
        EntityId const aux_eid = aux_ptr->elements().front().id();
        execCmd(out.dm,
                "MoveByEntityIds",
                std::string{R"({"source_key":"masks_aux","destination_key":"masks_aux_dst","entity_ids":[)"} +
                        std::to_string(aux_eid.id) + "]}");
    }

    // Hop 2 (M = 2): CalculateLineLength + SumReduction -> AnalogTimeSeries (180,000 samples = 720 KB)
    execCmd(out.dm,
            "RunTransformsV2Pipeline",
            R"({
                "input_key": "lines_1_renamed",
                "output_key": "ana_2",
                "inline_pipeline": {
                    "steps": [
                        {"step_id": "len", "transform_name": "CalculateLineLength"},
                        {"step_id": "sum", "transform_name": "SumReduction"}
                    ]
                }
            })");

    // Hops 3..32: alternate windowed AnalogDifference (Clamp) and CloneData (+ periodic RenameData)
    std::string prev_key = "ana_2";
    for (std::size_t hop = 3U; hop <= 32U; ++hop) {
        std::string next_key = "ana_" + std::to_string(hop);
        if ((hop % 4U) == 0U) {
            std::ostringstream oss;
            oss << R"({"input_key":")" << prev_key << R"(","output_key":")" << next_key
                << R"(","inline_pipeline":{"steps":[{"step_id":"diff","transform_name":"AnalogDifference","parameters":{"edge_policy":"Clamp"}}]}})";
            execCmd(out.dm, "RunTransformsV2Pipeline", oss.str());
        } else {
            std::ostringstream oss;
            oss << R"({"source_key":")" << prev_key << R"(","destination_key":")" << next_key
                << "\"}";
            execCmd(out.dm, "CloneData", oss.str());
        }
        if ((hop % 8U) == 0U) {
            std::string const ren_key = next_key + "_ren";
            std::ostringstream oss;
            oss << R"({"old_key":")" << next_key << R"(","new_key":")" << ren_key << "\"}";
            execCmd(out.dm, "RenameData", oss.str());
            next_key = ren_key;
        }
        if (hop == 8U) {
            out.hop8_vid = reg->versionedId(out.dm->resolveDataKey(next_key));
        } else if (hop == 32U) {
            out.hop32_vid = reg->versionedId(out.dm->resolveDataKey(next_key));
        }
        prev_key = std::move(next_key);
    }

    return out;
}

[[nodiscard]] std::size_t expectedSourceIndexFor10PercentDrop(std::size_t const dst_idx) noexcept {
    // Out of every 10 source masks [10*q .. 10*q + 9], index 10*q + 3 was empty and dropped,
    // leaving 9 survivors per block of 10: local offsets {0,1,2, 4,5,6,7,8,9}.
    std::size_t const block = dst_idx / 9U;
    std::size_t const rem = dst_idx % 9U;
    return block * 10U + ((rem < 3U) ? rem : (rem + 1U));
}

[[nodiscard]] double measureBestBatchNsPerQuery(
        EntityRegistry const & reg,
        VersionedEntityId const target_vid,
        std::size_t const survivor_count,
        std::size_t & sink_checksum) {
    constexpr std::size_t kQueriesPerBatch = 4096U;
    constexpr std::size_t kBatches = 7U;

    // Warmup cache & branch predictors
    for (std::size_t i = 0U; i < 256U; ++i) {
        std::size_t const idx = (i * 997U) % survivor_count;
        auto const roots = reg.resolveElementToRoots(target_vid, idx);
        if (!roots.empty()) {
            sink_checksum += roots.front().second;
        }
    }

    double best_ns = std::numeric_limits<double>::max();
    for (std::size_t b = 0U; b < kBatches; ++b) {
        auto const t0 = std::chrono::steady_clock::now();
        for (std::size_t q = 0U; q < kQueriesPerBatch; ++q) {
            std::size_t const idx = (q * 7919U + b * 131U) % survivor_count;
            auto const roots = reg.resolveElementToRoots(target_vid, idx);
            sink_checksum += roots.empty() ? 0U : roots.front().second;
        }
        auto const t1 = std::chrono::steady_clock::now();
        double const ns =
                std::chrono::duration<double, std::nano>(t1 - t0).count() /
                static_cast<double>(kQueriesPerBatch);
        best_ns = std::min(best_ns, ns);
    }
    return best_ns;
}

}// namespace

TEST_CASE("ShadowOracle - Empirical O(1)-in-N, O(M)-in-depth, and < 64 KB lineage arena gate at N = 200,000",
          "[entity][oracle_v2][scaling_gate][performance]") {
    using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;

    constexpr std::size_t kSmallN = 1'000U;
    constexpr std::size_t kLargeN = 200'000U;

    BuiltScalingChain const small_chain = buildChainForN(kSmallN);
    BuiltScalingChain const large_chain = buildChainForN(kLargeN);

    REQUIRE(small_chain.survivor_count == 900U);
    REQUIRE(large_chain.survivor_count == 180'000U);

    EntityRegistry const * small_reg = small_chain.dm->getEntityRegistry();
    EntityRegistry const * large_reg = large_chain.dm->getEntityRegistry();
    REQUIRE(small_reg != nullptr);
    REQUIRE(large_reg != nullptr);

    // 1. Memory Gate: 200,000-element 10%-drop OpNode + BitmaskSurvivor1To1 stays strictly < 64 KB
    auto const large_hop1_op = large_reg->findProducerOp(large_chain.hop1_lines_vid);
    REQUIRE(large_hop1_op.has_value());
    if (large_hop1_op.has_value()) {
        REQUIRE_FALSE(large_hop1_op->outputs.empty());
        REQUIRE(std::holds_alternative<BitmaskSurvivor1To1>(
                large_hop1_op->outputs.front().mapping));
    }
    INFO("200k 10%-drop OpNode + BitmaskSurvivor1To1 arena bytes = "
         << large_chain.hop1_op_arena_bytes);
    CHECK(large_chain.hop1_op_arena_bytes < std::size_t{64U} * std::size_t{1024U});

    // 2. Exact multi-hop root resolution correctness across front, interior, and tail of [0, 180,000)
    for (std::size_t const probe_dst:
         {std::size_t{0U}, std::size_t{3U}, std::size_t{89'999U}, std::size_t{179'999U}}) {
        std::size_t const expected_src = expectedSourceIndexFor10PercentDrop(probe_dst);
        for (VersionedEntityId const vid:
             {large_chain.hop1_lines_vid, large_chain.hop8_vid, large_chain.hop32_vid}) {
            auto const roots = large_reg->resolveElementToRoots(vid, probe_dst);
            REQUIRE(roots.size() == 1U);
            CHECK(roots.front().first == large_chain.root_masks_vid);
            CHECK(roots.front().second == expected_src);
        }
    }

    // 3. O(1) in N Gate: single-element resolveElementToRoots at N = 200,000 <= 2x latency at N = 1,000
    std::size_t checksum = 0U;
    double const ns_small_m1 = measureBestBatchNsPerQuery(
            *small_reg, small_chain.hop1_lines_vid, small_chain.survivor_count, checksum);
    double const ns_large_m1 = measureBestBatchNsPerQuery(
            *large_reg, large_chain.hop1_lines_vid, large_chain.survivor_count, checksum);
    double const ns_large_m8 = measureBestBatchNsPerQuery(
            *large_reg, large_chain.hop8_vid, large_chain.survivor_count, checksum);
    double const ns_large_m32 = measureBestBatchNsPerQuery(
            *large_reg, large_chain.hop32_vid, large_chain.survivor_count, checksum);
    REQUIRE(checksum > 0U);

    INFO("ns/query: small(N=1k,M=1)=" << ns_small_m1 << " large(N=200k,M=1)=" << ns_large_m1
                                      << " large(N=200k,M=8)=" << ns_large_m8
                                      << " large(N=200k,M=32)=" << ns_large_m32);
    CHECK(ns_large_m1 <= 2.0 * ns_small_m1);

    // 4. O(M) in Depth Gate: M = 8 (8x hops) and M = 32 (4x hops over M = 8) scale linearly
    CHECK(ns_large_m8 <= 10.0 * ns_large_m1);
    CHECK(ns_large_m32 <= 6.0 * ns_large_m8);
}

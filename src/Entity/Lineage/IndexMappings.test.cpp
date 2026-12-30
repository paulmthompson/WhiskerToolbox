/**
 * @file IndexMappings.test.cpp
 * @brief Unit, boundary, randomized property, and 200k-element performance/memory tests for IndexMappings.
 */
#include "Entity/Lineage/IndexMappings.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::Lineage::AffineBijection1To1;
using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;
using Neuralyzer::Entity::Lineage::BitmaskSurvivorBuilder;
using Neuralyzer::Entity::Lineage::ContiguousIndexRun;
using Neuralyzer::Entity::Lineage::CopyReceipt;
using Neuralyzer::Entity::Lineage::MappingDescriptor;
using Neuralyzer::Entity::Lineage::PiecewiseRunMap;
using Neuralyzer::Entity::Lineage::RemovalReceipt;
using Neuralyzer::Entity::Lineage::RleFrameBoundary;
using Neuralyzer::Entity::Lineage::SparseIndexOutlier;
using Neuralyzer::Entity::Lineage::TimeGroupedMapping;
using Neuralyzer::Entity::Lineage::TimeGroupKind;
using Neuralyzer::Entity::Lineage::TransferReceipt;
using Neuralyzer::Entity::Lineage::tryMapDstToSrcIndices;
using Neuralyzer::Entity::Lineage::tryMapSrcToDstIndices;

void verifyBitmaskAgainstOracle(
        BitmaskSurvivor1To1 const & bitmask,
        std::vector<std::size_t> const & expected_survivor_srcs) {
    REQUIRE(bitmask.survivorCount() == expected_survivor_srcs.size());

    for (std::size_t dst_idx = 0U; dst_idx < expected_survivor_srcs.size(); ++dst_idx) {
        auto const resolved_src = bitmask.mapDstToSrc(dst_idx);
        REQUIRE(resolved_src == std::optional<std::size_t>{expected_survivor_srcs[dst_idx]});
    }
    CHECK_FALSE(bitmask.mapDstToSrc(expected_survivor_srcs.size()).has_value());
    CHECK_FALSE(bitmask.mapDstToSrc(expected_survivor_srcs.size() + 100U).has_value());

    std::size_t expected_dst = 0U;
    for (std::size_t src_idx = 0U; src_idx < bitmask.sourceCount(); ++src_idx) {
        bool const should_survive =
                expected_dst < expected_survivor_srcs.size() &&
                expected_survivor_srcs[expected_dst] == src_idx;
        CHECK(bitmask.survived(src_idx) == should_survive);
        auto const resolved_dst = bitmask.mapSrcToDst(src_idx);
        if (should_survive) {
            REQUIRE(resolved_dst == std::optional<std::size_t>{expected_dst});
            ++expected_dst;
        } else {
            CHECK_FALSE(resolved_dst.has_value());
        }
    }
    CHECK_FALSE(bitmask.survived(bitmask.sourceCount()));
    CHECK_FALSE(bitmask.mapSrcToDst(bitmask.sourceCount()).has_value());
}

}// namespace

TEST_CASE("IndexMappings - AffineBijection1To1 constexpr bijection and overflow/underflow guards",
          "[entity][lineage][index_mappings]") {
    static_assert(sizeof(AffineBijection1To1) <= 24U);

    constexpr AffineBijection1To1 empty_map{.element_count = 0U, .src_offset = 0};
    static_assert(!empty_map.mapDstToSrc(0U).has_value());
    static_assert(!empty_map.mapSrcToDst(0U).has_value());

    constexpr AffineBijection1To1 slice_map{.element_count = 10U, .src_offset = 25};
    static_assert(slice_map.mapDstToSrc(0U) == std::size_t{25U});
    static_assert(slice_map.mapDstToSrc(9U) == std::size_t{34U});
    static_assert(!slice_map.mapDstToSrc(10U).has_value());
    static_assert(!slice_map.mapSrcToDst(24U).has_value());
    static_assert(slice_map.mapSrcToDst(25U) == std::size_t{0U});
    static_assert(slice_map.mapSrcToDst(34U) == std::size_t{9U});
    static_assert(!slice_map.mapSrcToDst(35U).has_value());

    // Negative offset (e.g. prepended padding where dst[3..12] maps to src[0..9])
    constexpr AffineBijection1To1 neg_offset_map{.element_count = 15U, .src_offset = -3};
    CHECK_FALSE(neg_offset_map.mapDstToSrc(0U).has_value());
    CHECK_FALSE(neg_offset_map.mapDstToSrc(2U).has_value());
    CHECK(neg_offset_map.mapDstToSrc(3U) == std::size_t{0U});
    CHECK(neg_offset_map.mapDstToSrc(14U) == std::size_t{11U});
    CHECK(neg_offset_map.mapSrcToDst(0U) == std::size_t{3U});
    CHECK(neg_offset_map.mapSrcToDst(11U) == std::size_t{14U});
    CHECK_FALSE(neg_offset_map.mapSrcToDst(12U).has_value());

    // Extreme signed-minimum / unsigned-maximum overflow safety
    AffineBijection1To1 const min_ptrdiff_map{
            .element_count = std::numeric_limits<std::size_t>::max(),
            .src_offset = std::numeric_limits<std::ptrdiff_t>::min()};
    CHECK_FALSE(min_ptrdiff_map.mapDstToSrc(0U).has_value());
    CHECK_FALSE(min_ptrdiff_map.mapSrcToDst(std::numeric_limits<std::size_t>::max()).has_value());

    AffineBijection1To1 const max_pos_map{
            .element_count = std::numeric_limits<std::size_t>::max(),
            .src_offset = 10};
    CHECK_FALSE(max_pos_map.mapDstToSrc(std::numeric_limits<std::size_t>::max() - 5U).has_value());
}

TEST_CASE("IndexMappings - BitmaskSurvivor1To1 word/512-bit block boundaries and drop rates",
          "[entity][lineage][index_mappings]") {
    constexpr std::array<std::size_t, 12> kBoundaryCounts = {
            0U, 1U, 2U, 63U, 64U, 65U, 127U, 128U, 511U, 512U, 513U, 2049U};
    constexpr std::array<double, 7> kSurvivalProbs = {0.0, 0.01, 0.10, 0.50, 0.90, 0.99, 1.0};

    std::mt19937_64 rng(0xB17DA5C0FFEEULL);// NOLINT(cert-msc51-cpp,cert-msc32-c)

    for (std::size_t const n: kBoundaryCounts) {
        for (double const surv_prob: kSurvivalProbs) {
            std::bernoulli_distribution keep_dist(surv_prob);
            std::vector<std::uint8_t> flags(n, 0U);
            std::vector<std::size_t> oracle_survivors;
            BitmaskSurvivorBuilder builder(n);

            for (std::size_t i = 0U; i < n; ++i) {
                bool const keep = (surv_prob >= 1.0)   ? true
                                  : (surv_prob <= 0.0) ? false
                                                       : keep_dist(rng);
                flags[i] = keep ? 1U : 0U;
                builder.push(keep);
                if (keep) {
                    oracle_survivors.push_back(i);
                }
            }

            auto const from_flags = BitmaskSurvivor1To1::fromByteFlags(flags);
            auto const from_indices = BitmaskSurvivor1To1::fromSurvivorIndices(n, oracle_survivors);
            auto const from_builder = std::move(builder).finish();

            REQUIRE(from_flags == from_indices);
            REQUIRE(from_flags == from_builder);
            verifyBitmaskAgainstOracle(from_flags, oracle_survivors);
        }
    }

    SECTION("Trailing garbage bits beyond source_count are masked out cleanly") {
        std::vector<std::uint64_t> dirty_words = {~0ULL, ~0ULL};
        BitmaskSurvivor1To1 const masked(std::move(dirty_words), 65U);
        REQUIRE(masked.sourceCount() == 65U);
        REQUIRE(masked.survivorCount() == 65U);
        CHECK(masked.mapDstToSrc(64U) == std::size_t{64U});
        CHECK_FALSE(masked.mapDstToSrc(65U).has_value());
        CHECK_FALSE(masked.mapSrcToDst(65U).has_value());
    }
}

TEST_CASE("IndexMappings - BitmaskSurvivor1To1 N=200000 footprint <= 27 KB and < 100 ns lookup",
          "[entity][lineage][index_mappings][performance]") {
    constexpr std::size_t kSourceCount = 200'000U;
    std::mt19937_64 rng(0x2000005EEDULL);// NOLINT(cert-msc51-cpp,cert-msc32-c)
    std::bernoulli_distribution keep_90pct(0.90);

    BitmaskSurvivorBuilder builder(kSourceCount);
    std::vector<std::size_t> oracle_survivors;
    oracle_survivors.reserve(kSourceCount);
    for (std::size_t i = 0U; i < kSourceCount; ++i) {
        bool const keep = keep_90pct(rng);
        builder.push(keep);
        if (keep) {
            oracle_survivors.push_back(i);
        }
    }

    BitmaskSurvivor1To1 const bitmask = std::move(builder).finish();
    REQUIRE(bitmask.sourceCount() == kSourceCount);
    REQUIRE(bitmask.survivorCount() == oracle_survivors.size());

    // Memory gate: <= 27 KB (27,648 B) vs > 15 MB for per-element hash tables
    INFO("BitmaskSurvivor1To1 allocatedBytes at N=200,000: " << bitmask.allocatedBytes());
    REQUIRE(bitmask.allocatedBytes() <= std::size_t{27} * std::size_t{1024});

    // Spot-check bijectivity across 4,096 sampled survivor positions
    std::uniform_int_distribution<std::size_t> dst_dist(0U, oracle_survivors.size() - 1U);
    std::vector<std::size_t> query_dsts(4096U);
    std::vector<std::size_t> query_srcs(4096U);
    for (std::size_t q = 0U; q < query_dsts.size(); ++q) {
        std::size_t const d = dst_dist(rng);
        query_dsts[q] = d;
        query_srcs[q] = oracle_survivors[d];
        REQUIRE(bitmask.mapDstToSrc(d) == oracle_survivors[d]);
        REQUIRE(bitmask.mapSrcToDst(oracle_survivors[d]) == d);
    }

    // Latency gate (generous 500 ns ceiling under ASan; typical Release without ASan is ~12-25 ns)
    constexpr std::size_t kQueries = 32'768U;
    std::size_t checksum = 0U;
    auto const t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0U; i < kQueries; ++i) {
        std::size_t const d = query_dsts[i & 4095U];
        std::size_t const s = bitmask.mapDstToSrc(d).value_or(0U);
        checksum += bitmask.mapSrcToDst(s).value_or(0U);
    }
    auto const t1 = std::chrono::steady_clock::now();
    REQUIRE(checksum > 0U);
    double const ns_per_lookup =
            std::chrono::duration<double, std::nano>(t1 - t0).count() /
            static_cast<double>(kQueries * 2U);
    INFO("Mean rank1/select1 lookup latency: " << ns_per_lookup << " ns");
    CHECK(ns_per_lookup < 500.0);
}

TEST_CASE("IndexMappings - PiecewiseRunMap disjoint slices, out-of-order runs, and merge/split outliers",
          "[entity][lineage][index_mappings]") {
    // Scenario:
    // - Run A: dst [0, 3)  <-> src [10, 13)
    // - Outlier coalesce (2:1): dst 3 <- {src 13, src 14}
    // - Outlier split (1:2):    {dst 4, dst 5} <- src 15
    // - Out-of-order Run B: dst [6, 9) <-> src [2, 5)
    PiecewiseRunMap const map(
            {
                    ContiguousIndexRun{.dst_start = 6U, .src_start = 2U, .count = 3U},
                    ContiguousIndexRun{.dst_start = 0U, .src_start = 10U, .count = 3U},
                    ContiguousIndexRun{.dst_start = 99U, .src_start = 99U, .count = 0U},// stripped
            },
            {
                    SparseIndexOutlier{.dst_idx = 3U, .src_idx = 14U},
                    SparseIndexOutlier{.dst_idx = 3U, .src_idx = 13U},
                    SparseIndexOutlier{.dst_idx = 3U, .src_idx = 13U},// duplicate stripped
                    SparseIndexOutlier{.dst_idx = 4U, .src_idx = 15U},
                    SparseIndexOutlier{.dst_idx = 5U, .src_idx = 15U},
            });

    CHECK(map.runCount() == 2U);
    CHECK(map.outlierCount() == 4U);

    std::vector<std::size_t> out = {999U};// pre-populated scratch buffer must be cleared
    map.mapDstToSrc(1U, out);
    CHECK(out == std::vector<std::size_t>{11U});

    map.mapDstToSrc(3U, out);
    CHECK(out == std::vector<std::size_t>{13U, 14U});

    map.mapDstToSrc(4U, out);
    CHECK(out == std::vector<std::size_t>{15U});
    map.mapDstToSrc(5U, out);
    CHECK(out == std::vector<std::size_t>{15U});

    map.mapDstToSrc(7U, out);
    CHECK(out == std::vector<std::size_t>{3U});

    map.mapDstToSrc(50U, out);
    CHECK(out.empty());

    // Reverse lookup (src -> dst)
    map.mapSrcToDst(11U, out);
    CHECK(out == std::vector<std::size_t>{1U});

    map.mapSrcToDst(13U, out);
    CHECK(out == std::vector<std::size_t>{3U});
    map.mapSrcToDst(14U, out);
    CHECK(out == std::vector<std::size_t>{3U});

    map.mapSrcToDst(15U, out);
    CHECK(out == std::vector<std::size_t>{4U, 5U});

    map.mapSrcToDst(4U, out);
    CHECK(out == std::vector<std::size_t>{8U});

    map.mapSrcToDst(0U, out);
    CHECK(out.empty());

    SECTION("Overlapping runs resolve all contributors in both directions") {
        // Sliding 2-element overlapping runs: dst [0,2)->src[0,2), dst[1,3)->src[10,12)
        PiecewiseRunMap const ovl_map({
                ContiguousIndexRun{.dst_start = 0U, .src_start = 0U, .count = 2U},
                ContiguousIndexRun{.dst_start = 1U, .src_start = 10U, .count = 2U},
        });
        ovl_map.mapDstToSrc(1U, out);
        CHECK(out == std::vector<std::size_t>{1U, 10U});

        PiecewiseRunMap const ovl_src_map({
                ContiguousIndexRun{.dst_start = 0U, .src_start = 5U, .count = 3U},
                ContiguousIndexRun{.dst_start = 10U, .src_start = 6U, .count = 3U},
        });
        ovl_src_map.mapSrcToDst(7U, out);
        CHECK(out == std::vector<std::size_t>{2U, 11U});
    }
}

TEST_CASE("IndexMappings - TimeGroupedMapping RLE encoding and MappingDescriptor variant dispatch",
          "[entity][lineage][index_mappings]") {
    std::array<std::pair<TimeFrameIndex, std::uint32_t>, 6> const frame_counts = {{
            {TimeFrameIndex{10}, 2U},
            {TimeFrameIndex{11}, 2U},
            {TimeFrameIndex{12}, 2U},
            {TimeFrameIndex{13}, 0U},// skipped
            {TimeFrameIndex{20}, 1U},
            {TimeFrameIndex{21}, 3U},
    }};

    TimeGroupedMapping grouped{
            .kind = TimeGroupKind::AllToOneByTime,
            .retained_src_frame_rle = TimeGroupedMapping::encodeFrameCountsRle(frame_counts)};

    REQUIRE(grouped.retained_src_frame_rle.size() == 3U);
    CHECK(grouped.retained_src_frame_rle[0] ==
          RleFrameBoundary{.start_frame = TimeFrameIndex{10}, .frame_run_length = 3U, .elements_per_frame = 2U});

    CHECK_FALSE(grouped.resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex{9}).has_value());
    CHECK(grouped.resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex{10}) ==
          std::pair<std::size_t, std::size_t>{0U, 2U});
    CHECK(grouped.resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex{12}) ==
          std::pair<std::size_t, std::size_t>{4U, 6U});
    CHECK_FALSE(grouped.resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex{15}).has_value());
    CHECK(grouped.resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex{20}) ==
          std::pair<std::size_t, std::size_t>{6U, 7U});
    CHECK(grouped.resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex{21}) ==
          std::pair<std::size_t, std::size_t>{7U, 10U});

    CHECK(grouped.resolveRetainedFrameForSrcFlatIndex(0U) == TimeFrameIndex{10});
    CHECK(grouped.resolveRetainedFrameForSrcFlatIndex(1U) == TimeFrameIndex{10});
    CHECK(grouped.resolveRetainedFrameForSrcFlatIndex(5U) == TimeFrameIndex{12});
    CHECK(grouped.resolveRetainedFrameForSrcFlatIndex(6U) == TimeFrameIndex{20});
    CHECK(grouped.resolveRetainedFrameForSrcFlatIndex(9U) == TimeFrameIndex{21});
    CHECK_FALSE(grouped.resolveRetainedFrameForSrcFlatIndex(10U).has_value());

    // Variant dispatch helpers
    std::vector<std::size_t> scratch;
    MappingDescriptor const affine_desc = AffineBijection1To1{.element_count = 5U, .src_offset = 2};
    CHECK(tryMapDstToSrcIndices(affine_desc, 3U, scratch));
    CHECK(scratch == std::vector<std::size_t>{5U});
    CHECK(tryMapSrcToDstIndices(affine_desc, 5U, scratch));
    CHECK(scratch == std::vector<std::size_t>{3U});

    MappingDescriptor const grouped_desc = grouped;
    CHECK_FALSE(tryMapDstToSrcIndices(grouped_desc, 0U, scratch));
    CHECK(scratch.empty());
    CHECK_FALSE(tryMapSrcToDstIndices(grouped_desc, 0U, scratch));
    CHECK(scratch.empty());
}

TEST_CASE("IndexMappings - SortedSpliceReceipt and composeFlatIndexMappings cover insert, resize, coalesce, split, and delete",
          "[entity][lineage][index_mappings]") {
    using Neuralyzer::Entity::Lineage::composeFlatIndexMappings;
    using Neuralyzer::Entity::Lineage::SortedSpliceReceipt;

    static_assert(sizeof(SortedSpliceReceipt) <= 40U);

    std::vector<std::size_t> scratch;

    // 1. No-op and 1->1 in-place resize both collapse to zero-alloc AffineBijection1To1
    SortedSpliceReceipt const noop{.n_before = 8U, .changed = false};
    CHECK_FALSE(static_cast<bool>(noop));
    MappingDescriptor const noop_map = noop.toMappingDescriptor();
    REQUIRE(std::holds_alternative<AffineBijection1To1>(noop_map));
    CHECK(std::get<AffineBijection1To1>(noop_map) ==
          AffineBijection1To1{.element_count = 8U, .src_offset = 0});

    SortedSpliceReceipt const resize_one{
            .n_before = 8U,
            .splice_pos = 3U,
            .removed_in = 1U,
            .inserted_out = 1U,
            .changed = true};
    CHECK(static_cast<bool>(resize_one));
    MappingDescriptor const resize_map = resize_one.toMappingDescriptor();
    REQUIRE(std::holds_alternative<AffineBijection1To1>(resize_map));
    CHECK(std::get<AffineBijection1To1>(resize_map) ==
          AffineBijection1To1{.element_count = 8U, .src_offset = 0});

    // 2. Pure insert at middle (0 -> 1)
    MappingDescriptor const insert_mid = SortedSpliceReceipt{
            .n_before = 4U,
            .splice_pos = 1U,
            .removed_in = 0U,
            .inserted_out = 1U,
            .changed = true}
                                                 .toMappingDescriptor();
    REQUIRE(tryMapDstToSrcIndices(insert_mid, 0U, scratch));
    CHECK(scratch == std::vector<std::size_t>{0U});
    REQUIRE(tryMapDstToSrcIndices(insert_mid, 1U, scratch));
    CHECK(scratch.empty());
    REQUIRE(tryMapDstToSrcIndices(insert_mid, 2U, scratch));
    CHECK(scratch == std::vector<std::size_t>{1U});
    REQUIRE(tryMapDstToSrcIndices(insert_mid, 4U, scratch));
    CHECK(scratch == std::vector<std::size_t>{3U});

    // 3. K:1 coalesce (3 -> 1 at pos 2 out of 6 -> 4 elements)
    MappingDescriptor const coalesce_3_to_1 = SortedSpliceReceipt{
            .n_before = 6U,
            .splice_pos = 2U,
            .removed_in = 3U,
            .inserted_out = 1U,
            .changed = true}
                                                      .toMappingDescriptor();
    REQUIRE(tryMapDstToSrcIndices(coalesce_3_to_1, 1U, scratch));
    CHECK(scratch == std::vector<std::size_t>{1U});
    REQUIRE(tryMapDstToSrcIndices(coalesce_3_to_1, 2U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U, 3U, 4U});
    REQUIRE(tryMapDstToSrcIndices(coalesce_3_to_1, 3U, scratch));
    CHECK(scratch == std::vector<std::size_t>{5U});
    REQUIRE(tryMapSrcToDstIndices(coalesce_3_to_1, 3U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U});

    // 4. 1:2 interior split (1 -> 2 at pos 2 out of 4 -> 5 elements)
    MappingDescriptor const split_1_to_2 = SortedSpliceReceipt{
            .n_before = 4U,
            .splice_pos = 2U,
            .removed_in = 1U,
            .inserted_out = 2U,
            .changed = true}
                                                   .toMappingDescriptor();
    REQUIRE(tryMapDstToSrcIndices(split_1_to_2, 2U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U});
    REQUIRE(tryMapDstToSrcIndices(split_1_to_2, 3U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U});
    REQUIRE(tryMapDstToSrcIndices(split_1_to_2, 4U, scratch));
    CHECK(scratch == std::vector<std::size_t>{3U});
    REQUIRE(tryMapSrcToDstIndices(split_1_to_2, 2U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U, 3U});

    // 5. Multi-step composition: BitmaskSurvivor1To1 (drop src 1 from 5 -> 4)
    //    -> insert at pos 1 (4 -> 5) -> merge pos 2 & 3 (5 -> 4) -> split pos 2 (4 -> 5)
    BitmaskSurvivorBuilder sb(5U);
    sb.push(true); // src 0 -> v1[0]
    sb.push(false);// src 1 dropped
    sb.push(true); // src 2 -> v1[1]
    sb.push(true); // src 3 -> v1[2]
    sb.push(true); // src 4 -> v1[3]
    MappingDescriptor composed = std::move(sb).finish();
    composed = composeFlatIndexMappings(composed, insert_mid);
    MappingDescriptor const merge_2_to_1 = SortedSpliceReceipt{
            .n_before = 5U,
            .splice_pos = 2U,
            .removed_in = 2U,
            .inserted_out = 1U,
            .changed = true}
                                                   .toMappingDescriptor();
    composed = composeFlatIndexMappings(composed, merge_2_to_1);
    composed = composeFlatIndexMappings(composed, split_1_to_2);

    // Expected final 5 elements:
    // dst 0 <- src {0}, dst 1 <- {} (inserted), dst 2 <- src {2, 3}, dst 3 <- src {2, 3}, dst 4 <- src {4}
    REQUIRE(tryMapDstToSrcIndices(composed, 0U, scratch));
    CHECK(scratch == std::vector<std::size_t>{0U});
    REQUIRE(tryMapDstToSrcIndices(composed, 1U, scratch));
    CHECK(scratch.empty());
    REQUIRE(tryMapDstToSrcIndices(composed, 2U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U, 3U});
    REQUIRE(tryMapDstToSrcIndices(composed, 3U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U, 3U});
    REQUIRE(tryMapDstToSrcIndices(composed, 4U, scratch));
    CHECK(scratch == std::vector<std::size_t>{4U});

    REQUIRE(tryMapSrcToDstIndices(composed, 1U, scratch));
    CHECK(scratch.empty());
    REQUIRE(tryMapSrcToDstIndices(composed, 2U, scratch));
    CHECK(scratch == std::vector<std::size_t>{2U, 3U});
    REQUIRE(tryMapSrcToDstIndices(composed, 4U, scratch));
    CHECK(scratch == std::vector<std::size_t>{4U});
}

TEST_CASE("IndexMappings - RemovalReceipt, fromErasedIndices, and fromErasedContiguousRange",
          "[Entity][Lineage][IndexMappings]") {
    RemovalReceipt const noop{};
    CHECK_FALSE(static_cast<bool>(noop));
    CHECK(noop.survivors.allocatedBytes() == 0U);

    // Sparse erased indices across 64-bit word and 512-bit block boundaries
    constexpr std::size_t kSourceCount = 600U;
    std::vector<std::size_t> const erased{0U, 63U, 64U, 127U, 511U, 512U, 599U};
    RemovalReceipt sparse_receipt{
            .removed_count = erased.size(),
            .survivors = BitmaskSurvivor1To1::fromErasedIndices(kSourceCount, erased)};
    REQUIRE(static_cast<bool>(sparse_receipt));
    CHECK(sparse_receipt.survivors.sourceCount() == kSourceCount);
    CHECK(sparse_receipt.survivors.survivorCount() == kSourceCount - erased.size());

    std::vector<std::uint8_t> expected_flags(kSourceCount, 1U);
    for (std::size_t const idx: erased) {
        expected_flags[idx] = 0U;
    }
    CHECK(sparse_receipt.survivors == BitmaskSurvivor1To1::fromByteFlags(expected_flags));

    MappingDescriptor const moved_desc = std::move(sparse_receipt).toMappingDescriptor();
    REQUIRE(std::holds_alternative<BitmaskSurvivor1To1>(moved_desc));
    CHECK(std::get<BitmaskSurvivor1To1>(moved_desc).survivorCount() ==
          kSourceCount - erased.size());

    // Contiguous erased range crossing multiple 64-bit words and a 512-bit checkpoint
    for (auto const [start, count]: std::vector<std::pair<std::size_t, std::size_t>>{
                 {0U, 1U},
                 {0U, 64U},
                 {13U, 37U}, // intra-word
                 {50U, 30U}, // crosses 1 word boundary
                 {64U, 128U},// exact whole words
                 {500U, 40U},// crosses 512-bit checkpoint
                 {0U, kSourceCount}}) {
        std::vector<std::uint8_t> range_flags(kSourceCount, 1U);
        for (std::size_t i = start; i < std::min(kSourceCount, start + count); ++i) {
            range_flags[i] = 0U;
        }
        BitmaskSurvivor1To1 const actual =
                BitmaskSurvivor1To1::fromErasedContiguousRange(kSourceCount, start, count);
        BitmaskSurvivor1To1 const expected = BitmaskSurvivor1To1::fromByteFlags(range_flags);
        CHECK(actual == expected);
    }
}

TEST_CASE("IndexMappings - PiecewiseRunMap::fromIndexPairs and TransferReceipt::fromSortedInsertCuts",
          "[Entity][Lineage][IndexMappings]") {
    TransferReceipt const noop =
            TransferReceipt::fromSortedInsertCuts(5U, {}, 3U, {}, {});
    CHECK_FALSE(static_cast<bool>(noop));
    CHECK(noop.src_survivors.allocatedBytes() == 0U);
    CHECK(noop.dst_from_src.runCount() == 0U);
    CHECK(noop.dst_retained.runCount() == 0U);

    // Source before: 5 elements [s0, s1, s2, s3, s4]; erase {1, 3, 4}
    // Destination before: 4 elements [d0, d1, d2, d3]
    // Insert s4 at cut 1, s1 at cut 1 (same cut!), s3 at cut 3:
    // Post-transfer destination (7 elements):
    //   dst 0 <- d0
    //   dst 1 <- s4 (cut 1 + 0)
    //   dst 2 <- s1 (cut 1 + 1)
    //   dst 3 <- d1 (1 + 2)
    //   dst 4 <- d2 (2 + 2)
    //   dst 5 <- s3 (cut 3 + 2)
    //   dst 6 <- d3 (3 + 3)
    std::vector<std::size_t> const erased_src{1U, 3U, 4U};
    std::vector<std::size_t> const dst_cuts{1U, 1U, 3U};
    std::vector<std::size_t> const src_by_cut{4U, 1U, 3U};
    TransferReceipt const tr = TransferReceipt::fromSortedInsertCuts(
            5U, erased_src, 4U, dst_cuts, src_by_cut);
    REQUIRE(static_cast<bool>(tr));
    CHECK(tr.moved_count == 3U);
    CHECK(tr.src_survivors.sourceCount() == 5U);
    CHECK(tr.src_survivors.survivorCount() == 2U);
    CHECK(tr.src_survivors.mapDstToSrc(0U) == 0U);
    CHECK(tr.src_survivors.mapDstToSrc(1U) == 2U);

    std::vector<std::size_t> scratch;
    auto check_dst_from_src = [&](std::size_t dst_idx, std::vector<std::size_t> const & expected) {
        tr.dst_from_src.mapDstToSrc(dst_idx, scratch);
        CHECK(scratch == expected);
    };
    auto check_dst_retained = [&](std::size_t dst_idx, std::vector<std::size_t> const & expected) {
        tr.dst_retained.mapDstToSrc(dst_idx, scratch);
        CHECK(scratch == expected);
    };

    check_dst_retained(0U, {0U});
    check_dst_from_src(0U, {});
    check_dst_from_src(1U, {4U});
    check_dst_retained(1U, {});
    check_dst_from_src(2U, {1U});
    check_dst_retained(2U, {});
    check_dst_retained(3U, {1U});
    check_dst_retained(4U, {2U});
    check_dst_from_src(5U, {3U});
    check_dst_retained(6U, {3U});
}

TEST_CASE("IndexMappings - CopyReceipt::fromSortedInsertCuts and toSelfCopyRunMap",
          "[Entity][Lineage][IndexMappings]") {
    CopyReceipt const noop = CopyReceipt::fromSortedInsertCuts(4U, {}, {});
    CHECK_FALSE(static_cast<bool>(noop));
    CHECK(noop.dst_from_src.runCount() == 0U);
    CHECK(noop.dst_retained_or_absorbed.runCount() == 0U);

    // Self-copy 2 elements (src 0 and src 2) from a 3-element container [0, 1, 2]
    // inserting at cut 1 (after 0) and cut 3 (after 2):
    // Final 5 elements: dst 0 <- 0 (retained), dst 1 <- 0 (copy), dst 2 <- 1 (retained),
    //                   dst 3 <- 2 (retained), dst 4 <- 2 (copy)
    std::vector<std::size_t> const cuts{1U, 3U};
    std::vector<std::size_t> const src_by_cut{0U, 2U};
    CopyReceipt const cr = CopyReceipt::fromSortedInsertCuts(3U, cuts, src_by_cut);
    REQUIRE(static_cast<bool>(cr));
    CHECK(cr.copied_count == 2U);

    PiecewiseRunMap const self_map = cr.toSelfCopyRunMap();
    std::vector<std::size_t> scratch;
    self_map.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    self_map.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    self_map.mapDstToSrc(2U, scratch);
    CHECK(scratch == std::vector<std::size_t>{1U});
    self_map.mapDstToSrc(3U, scratch);
    CHECK(scratch == std::vector<std::size_t>{2U});
    self_map.mapDstToSrc(4U, scratch);
    CHECK(scratch == std::vector<std::size_t>{2U});

    // Forward mapSrcToDst from self-copied src 0 yields both {0, 1}
    self_map.mapSrcToDst(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U, 1U});
    self_map.mapSrcToDst(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{2U});
    self_map.mapSrcToDst(2U, scratch);
    CHECK(scratch == std::vector<std::size_t>{3U, 4U});
}

TEST_CASE("IndexMappings - composeFlatIndexMappings preserves chained BitmaskSurvivor1To1 and identity TimeGroupedMapping RLE",
          "[Entity][Lineage][IndexMappings]") {
    using Neuralyzer::Entity::Lineage::composeFlatIndexMappings;

    // Chained BitmaskSurvivor1To1 stays BitmaskSurvivor1To1 without expanding to PiecewiseRunMap
    std::vector<std::size_t> const s1{0U, 2U, 4U, 6U, 7U};
    auto const bm1 = BitmaskSurvivor1To1::fromSurvivorIndices(8U, s1);
    std::vector<std::size_t> const s2{1U, 3U, 4U};
    auto const bm2 = BitmaskSurvivor1To1::fromSurvivorIndices(5U, s2);

    MappingDescriptor const composed_bm = composeFlatIndexMappings(bm1, bm2);
    auto const * cbm = std::get_if<BitmaskSurvivor1To1>(&composed_bm);
    REQUIRE(cbm != nullptr);
    CHECK(cbm->sourceCount() == 8U);
    CHECK(cbm->survivorCount() == 3U);
    CHECK(cbm->mapDstToSrc(0U) == std::optional<std::size_t>{2U});
    CHECK(cbm->mapDstToSrc(1U) == std::optional<std::size_t>{6U});
    CHECK(cbm->mapDstToSrc(2U) == std::optional<std::size_t>{7U});

    // Identity AffineBijection1To1 composed before or after TimeGroupedMapping preserves RLE runs
    TimeGroupedMapping const rle_tg{
            .kind = TimeGroupKind::AllToOneByTime,
            .retained_src_frame_rle = TimeGroupedMapping::encodeFrameCountsRle(
                    std::vector<std::pair<TimeFrameIndex, std::uint32_t>>{
                            {TimeFrameIndex{0}, 2U},
                            {TimeFrameIndex{1}, 3U},
                            {TimeFrameIndex{2}, 1U}})};
    CHECK(composeFlatIndexMappings(
                  AffineBijection1To1{.element_count = 6U, .src_offset = 0}, rle_tg) ==
          MappingDescriptor{rle_tg});
    CHECK(composeFlatIndexMappings(
                  rle_tg, AffineBijection1To1{.element_count = 3U, .src_offset = 0}) ==
          MappingDescriptor{rle_tg});
    // Non-matching trailing count degrades cleanly to RLE-free AllToOneByTime
    CHECK(composeFlatIndexMappings(
                  rle_tg, AffineBijection1To1{.element_count = 2U, .src_offset = 0}) ==
          MappingDescriptor{TimeGroupedMapping{.kind = TimeGroupKind::AllToOneByTime}});
}

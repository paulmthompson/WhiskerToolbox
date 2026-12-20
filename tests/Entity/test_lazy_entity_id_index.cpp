/**
 * @file test_lazy_entity_id_index.cpp
 * @brief Unit, fuzz, and multi-threaded concurrency tests for LazyEntityIdIndex.
 */

#include "Entity/LazyEntityIdIndex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <limits>
#include <optional>
#include <random>
#include <thread>
#include <vector>

namespace {

[[nodiscard]] std::optional<std::size_t> oracleFindLastNonZero(
        EntityId target,
        std::vector<EntityId> const & ids) {
    if (!target.isValid()) {
        return std::nullopt;
    }
    for (std::size_t i = ids.size(); i > 0U; --i) {
        if (ids[i - 1U] == target) {
            return i - 1U;
        }
    }
    return std::nullopt;
}

}// namespace

TEST_CASE("LazyEntityIdIndex Tier 0 unbound and sentinel handling", "[entity][index]") {
    LazyEntityIdIndex index;
    std::vector<EntityId> ids;

    CHECK(index.tier() == EntityIdIndexTier::UnboundOrEmpty);
    CHECK_FALSE(index.contiguousBaseId().has_value());
    CHECK_FALSE(index.isFlatTableReady());
    CHECK(index.flatBucketCapacity() == 0U);
    CHECK_FALSE(index.find(EntityId{0}, ids).has_value());
    CHECK_FALSE(index.find(EntityId{1}, ids).has_value());

    // Appending, inserting, overwriting, and erasing sentinel EntityId{0} keeps Tier 0 with 0 allocations
    for (std::size_t i = 0; i < 64U; ++i) {
        ids.emplace_back(0);
        index.onAppendBack(EntityId{0}, ids.size());
    }
    ids.insert(ids.begin() + 10, EntityId{0});
    index.onInsertAt(10U, EntityId{0}, ids.size());

    ids[5] = EntityId{0};
    index.onOverwriteAt(5U, EntityId{0}, EntityId{0}, ids);

    ids.erase(ids.begin() + 3);
    index.onEraseAt(3U, ids);

    CHECK(index.tier() == EntityIdIndexTier::UnboundOrEmpty);
    CHECK(index.flatBucketCapacity() == 0U);
    CHECK_FALSE(index.find(EntityId{0}, ids).has_value());
    CHECK_FALSE(index.find(EntityId{42}, ids).has_value());

    // Bulk span rebuild on all-zero vector stays Tier 0 with 0 buckets
    std::vector<EntityId> const many_zeros(4096U, EntityId{0});
    index.rebuildMetadataFromSpan(many_zeros);
    CHECK(index.tier() == EntityIdIndexTier::UnboundOrEmpty);
    CHECK(index.flatBucketCapacity() == 0U);
    CHECK_FALSE(index.find(EntityId{1}, many_zeros).has_value());
}

TEST_CASE("LazyEntityIdIndex Tier 1 contiguous base fast path", "[entity][index]") {
    LazyEntityIdIndex index;
    std::vector<EntityId> ids;

    SECTION("Bulk contiguous span detection uses zero hash buckets") {
        constexpr std::size_t kCount = 10000U;
        constexpr std::uint64_t kBase = 500U;
        ids.reserve(kCount);
        for (std::size_t i = 0; i < kCount; ++i) {
            ids.emplace_back(kBase + i);
        }

        index.rebuildMetadataFromSpan(ids);
        REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(index.contiguousBaseId() == EntityId{kBase});
        CHECK_FALSE(index.isFlatTableReady());
        CHECK(index.flatBucketCapacity() == 0U);

        CHECK_FALSE(index.find(EntityId{0}, ids).has_value());
        CHECK_FALSE(index.find(EntityId{kBase - 1U}, ids).has_value());
        CHECK_FALSE(index.find(EntityId{kBase + kCount}, ids).has_value());
        CHECK(index.find(EntityId{kBase}, ids) == 0U);
        CHECK(index.find(EntityId{kBase + 4321U}, ids) == 4321U);
        CHECK(index.find(EntityId{kBase + kCount - 1U}, ids) == (kCount - 1U));
        CHECK(index.flatBucketCapacity() == 0U);
    }

    SECTION("Sequential append, head prepend, and head/tail erase preserve Tier 1") {
        for (std::uint64_t raw = 10U; raw < 20U; ++raw) {
            ids.emplace_back(raw);
            index.onAppendBack(EntityId{raw}, ids.size());
            REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
            REQUIRE(index.contiguousBaseId() == EntityId{10U});
        }

        // Prepending base - 1 at index 0 preserves contiguity
        ids.insert(ids.begin(), EntityId{9U});
        index.onInsertAt(0U, EntityId{9U}, ids.size());
        REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(index.contiguousBaseId() == EntityId{9U});
        CHECK(index.find(EntityId{9U}, ids) == 0U);
        CHECK(index.find(EntityId{19U}, ids) == 10U);

        // Erasing head shifts contiguous base +1
        ids.erase(ids.begin());
        index.onEraseAt(0U, ids);
        REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(index.contiguousBaseId() == EntityId{10U});
        CHECK_FALSE(index.find(EntityId{9U}, ids).has_value());
        CHECK(index.find(EntityId{10U}, ids) == 0U);

        // Erasing tail keeps contiguous base unchanged
        ids.pop_back();
        index.onEraseAt(ids.size(), ids);
        REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(index.contiguousBaseId() == EntityId{10U});
        CHECK_FALSE(index.find(EntityId{19U}, ids).has_value());
        CHECK(index.find(EntityId{18U}, ids) == 8U);

        // Erasing head and tail ranges via onEraseRange preserves Tier 1 in O(1)
        ids.erase(ids.begin(), ids.begin() + 3);
        index.onEraseRange(0U, 3U, ids);
        REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(index.contiguousBaseId() == EntityId{13U});
        CHECK_FALSE(index.find(EntityId{12U}, ids).has_value());
        CHECK(index.find(EntityId{13U}, ids) == 0U);

        ids.erase(ids.end() - 2, ids.end());
        index.onEraseRange(ids.size(), 2U, ids);
        REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
        REQUIRE(index.contiguousBaseId() == EntityId{13U});
        CHECK_FALSE(index.find(EntityId{17U}, ids).has_value());
        CHECK(index.find(EntityId{16U}, ids) == 3U);
        CHECK(index.flatBucketCapacity() == 0U);
    }

    SECTION("Overflow near UINT64_MAX never falsely enables Tier 1") {
        constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
        ids = {EntityId{kMax}, EntityId{1U}};
        index.rebuildMetadataFromSpan(ids);
        CHECK(index.tier() == EntityIdIndexTier::LazyFlatHash);
        CHECK(index.find(EntityId{kMax}, ids) == 0U);
        CHECK(index.find(EntityId{1U}, ids) == 1U);
    }
}

TEST_CASE("LazyEntityIdIndex Tier 2 lazy flat table and CoW copy/move semantics", "[entity][index]") {
    std::vector<EntityId> ids = {
            EntityId{40U}, EntityId{0U}, EntityId{10U}, EntityId{99U}, EntityId{25U}};
    LazyEntityIdIndex index;
    index.rebuildMetadataFromSpan(ids);

    // Lazy guarantee: no hash table allocated until find() is actually called
    REQUIRE(index.tier() == EntityIdIndexTier::LazyFlatHash);
    CHECK_FALSE(index.isFlatTableReady());
    CHECK(index.flatBucketCapacity() == 0U);

    // First find() materializes flat table
    CHECK(index.find(EntityId{10U}, ids) == 2U);
    CHECK(index.isFlatTableReady());
    CHECK(index.flatBucketCapacity() >= 8U);
    CHECK(index.find(EntityId{40U}, ids) == 0U);
    CHECK(index.find(EntityId{99U}, ids) == 3U);
    CHECK(index.find(EntityId{25U}, ids) == 4U);
    CHECK_FALSE(index.find(EntityId{0U}, ids).has_value());
    CHECK_FALSE(index.find(EntityId{77U}, ids).has_value());

    // CoW copy preserves tier metadata without copying or allocating flat buckets
    LazyEntityIdIndex cow_copy(index);
    CHECK(cow_copy.tier() == EntityIdIndexTier::LazyFlatHash);
    CHECK_FALSE(cow_copy.isFlatTableReady());
    CHECK(cow_copy.flatBucketCapacity() == 0U);
    CHECK(index.isFlatTableReady());
    CHECK(cow_copy.find(EntityId{99U}, ids) == 3U);
    CHECK(cow_copy.isFlatTableReady());

    // Move transfers materialized table and resets source to Tier 0
    std::size_t const cap_before_move = cow_copy.flatBucketCapacity();
    LazyEntityIdIndex moved(std::move(cow_copy));
    CHECK(moved.isFlatTableReady());
    CHECK(moved.flatBucketCapacity() == cap_before_move);
    CHECK(moved.find(EntityId{25U}, ids) == 4U);
    CHECK(cow_copy.tier() == EntityIdIndexTier::UnboundOrEmpty);// NOLINT(bugprone-use-after-move)
    CHECK(cow_copy.flatBucketCapacity() == 0U);                 // NOLINT(bugprone-use-after-move)

    // Middle erase marks flat table dirty in O(1) and re-materializes accurately on demand
    ids.erase(ids.begin() + 1);
    moved.onEraseAt(1U, ids);
    CHECK_FALSE(moved.isFlatTableReady());
    CHECK(moved.find(EntityId{10U}, ids) == 1U);
    CHECK(moved.find(EntityId{25U}, ids) == 3U);
}

TEST_CASE("LazyEntityIdIndex randomized state-machine parity with oracle", "[entity][index]") {
    std::mt19937_64 rng(0xC0FFEE1234ULL);// NOLINT(cert-msc51-cpp)
    LazyEntityIdIndex index;
    std::vector<EntityId> ids;
    std::uint64_t next_mint = 100U;

    for (int step = 0; step < 2000; ++step) {
        std::uint64_t const action = rng() % 10U;
        if (action == 0U) {
            // Append sequential or random or sentinel 0
            EntityId const eid{(rng() % 5U == 0U) ? 0U : next_mint++};
            ids.push_back(eid);
            index.onAppendBack(eid, ids.size());
        } else if (action == 1U) {
            // Insert at arbitrary index
            std::size_t const pos = ids.empty() ? 0U : static_cast<std::size_t>(rng() % (ids.size() + 1U));
            EntityId const eid{(rng() % 4U == 0U) ? 0U : next_mint++};
            ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(pos), eid);
            index.onInsertAt(pos, eid, ids.size());
        } else if (action == 2U && !ids.empty()) {
            // Erase at arbitrary index
            std::size_t const pos = static_cast<std::size_t>(rng() % ids.size());
            ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(pos));
            index.onEraseAt(pos, ids);
        } else if (action == 3U && !ids.empty()) {
            // Overwrite in place
            std::size_t const pos = static_cast<std::size_t>(rng() % ids.size());
            EntityId const old_id = ids[pos];
            EntityId const new_id{(rng() % 3U == 0U) ? 0U : next_mint++};
            ids[pos] = new_id;
            index.onOverwriteAt(pos, old_id, new_id, ids);
        } else if (action == 4U) {
            // Bulk rebuild into contiguous [base, base + N)
            std::size_t const n = static_cast<std::size_t>(rng() % 64U);
            ids.clear();
            std::uint64_t const base = next_mint;
            next_mint += n;
            for (std::size_t i = 0; i < n; ++i) {
                ids.emplace_back(base + i);
            }
            index.rebuildMetadataFromSpan(ids);
            if (n > 0U) {
                REQUIRE(index.tier() == EntityIdIndexTier::ContiguousBase);
            }
        } else if (action == 5U) {
            // Shuffle existing vector and rebuild metadata
            std::ranges::shuffle(ids, rng);
            index.rebuildMetadataFromSpan(ids);
        } else if (action == 6U) {
            // CoW copy assignment
            LazyEntityIdIndex copy_idx(index);
            index = copy_idx;
        } else if (action == 7U) {
            // Move round-trip
            LazyEntityIdIndex moved_idx(std::move(index));
            index = std::move(moved_idx);
        } else if (action == 8U && (rng() % 8U == 0U)) {
            ids.clear();
            index.resetEmpty();
        } else if (action == 9U && !ids.empty()) {
            std::size_t const start = static_cast<std::size_t>(rng() % ids.size());
            std::size_t const max_len = ids.size() - start;
            std::size_t const count = 1U + static_cast<std::size_t>(rng() % max_len);
            ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(start),
                      ids.begin() + static_cast<std::ptrdiff_t>(start + count));
            index.onEraseRange(start, count, ids);
        }

        // Verify sentinel 0, every present ID, and random absent probes against ground-truth oracle
        REQUIRE_FALSE(index.find(EntityId{0}, ids).has_value());
        for (EntityId const eid: ids) {
            REQUIRE(index.find(eid, ids) == oracleFindLastNonZero(eid, ids));
        }
        for (int probe = 0; probe < 3; ++probe) {
            EntityId const candidate{rng() % (next_mint + 32U)};
            REQUIRE(index.find(candidate, ids) == oracleFindLastNonZero(candidate, ids));
        }
    }
}

TEST_CASE("LazyEntityIdIndex concurrent const readers and CoW copies are race-free", "[entity][index][concurrency]") {
    constexpr std::size_t kElementCount = 2048U;
    constexpr std::size_t kThreadCount = 8U;
    constexpr int kRounds = 24;

    std::mt19937_64 rng(0x5EEDBEEFULL);// NOLINT(cert-msc51-cpp)
    std::vector<EntityId> ids;
    ids.reserve(kElementCount);
    for (std::size_t i = 0; i < kElementCount; ++i) {
        ids.emplace_back(1000U + i * 3U);// Non-contiguous -> forces Tier 2 lazy build
    }
    std::ranges::shuffle(ids, rng);

    for (int round = 0; round < kRounds; ++round) {
        LazyEntityIdIndex shared_index;
        shared_index.rebuildMetadataFromSpan(ids);
        REQUIRE(shared_index.tier() == EntityIdIndexTier::LazyFlatHash);
        REQUIRE_FALSE(shared_index.isFlatTableReady());

        LazyEntityIdIndex const & const_ref = shared_index;
        std::latch start_gate(static_cast<std::ptrdiff_t>(kThreadCount));
        std::atomic<std::size_t> mismatches{0U};

        std::vector<std::thread> workers;
        workers.reserve(kThreadCount);
        for (std::size_t t = 0; t < kThreadCount; ++t) {
            workers.emplace_back([&, t]() {
                start_gate.arrive_and_wait();
                if ((t % 3U) == 0U) {
                    // Concurrent CoW clone + detach mutation while sibling threads materialize _flat_buckets
                    LazyEntityIdIndex local_clone(const_ref);
                    for (std::size_t i = t; i < kElementCount; i += 17U) {
                        if (local_clone.find(ids[i], ids) != i) {
                            mismatches.fetch_add(1U, std::memory_order_relaxed);
                        }
                    }
                    local_clone.resetEmpty();
                } else {
                    for (std::size_t i = t; i < kElementCount; i += 7U) {
                        if (const_ref.find(ids[i], ids) != i) {
                            mismatches.fetch_add(1U, std::memory_order_relaxed);
                        }
                    }
                    if (const_ref.find(EntityId{2U}, ids).has_value()) {
                        mismatches.fetch_add(1U, std::memory_order_relaxed);
                    }
                }
            });
        }
        for (auto & w: workers) {
            w.join();
        }

        REQUIRE(mismatches.load() == 0U);
        REQUIRE(const_ref.isFlatTableReady());
    }
}

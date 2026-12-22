/**
 * @file MethodTableFuzzer.hpp
 * @brief Seeded multi-container session runner, exhaustive smoke sweep, and parallel fuzzer for DataObjectMethodTable<T>
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLE_FUZZER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLE_FUZZER_HPP

#include "oracle_v2/DataObjectMethodTable.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"
#include "stochastic/SwarmSubsetSampler.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Seeded multi-container session builder populating all 7 DataObject types, clocks, and groups.
 */
[[nodiscard]] MethodFuzzSession createSeededMethodFuzzSession(std::uint64_t seed);

/**
 * @brief Configuration controlling randomized method-table fuzz execution.
 */
struct MethodFuzzConfig {
    std::uint64_t start_seed{1};
    std::size_t num_seeds{1000};
    std::size_t steps_per_seed{52};
    /// Run live DataManager <-> EntityRegistry validateEntityInvariants() every N steps (and at end of seed).
    std::size_t live_invariant_stride{52};
    /// Number of parallel seed workers (0 = auto up to 8 hardware threads; 1 = sequential).
    std::size_t worker_threads{0};
    /// Maintain a rolling pool of live Copy-on-Write views and enforce bit-for-bit invariance (Law A3).
    bool enable_cow_view_pool{true};
    /// Capacity of the per-seed rolling CoW view ring buffer.
    std::size_t max_pinned_cow_views{8};
    /// Pin a new CoW view from active containers every N steps.
    std::size_t cow_pin_stride{4};
    /// Seed multi-clock TimeEntities, run mid-trace clock PureMint steps, and audit cross-clock conversions.
    bool enable_multi_clock_time_entities{true};
    /// Run mid-trace clock PureMint + multi-clock TimeEntity conversion audits every N steps (and at end of seed).
    std::size_t multi_clock_audit_stride{26};
    /// Maximum distinct normalized failure keys collected before halting (`1` = stop on first failure).
    std::size_t max_unique_failures{1};
    /// Per-seed Swarm Testing method-subset policy.
    TestStochastic::SwarmPolicy swarm_policy{
            .swarm_seed_fraction = 0.50,
            .min_subset_size = 14,
            .max_subset_size = 28,
            .suppress_destructive_probability = 0.40};
};

/**
 * @brief Aggregate execution statistics and first-failure reproducer from a fuzz run.
 */
struct MethodFuzzRunReport {
    bool ok{true};
    std::uint64_t failing_seed{0};
    std::size_t failing_step{0};
    std::string failure_report{};
    std::vector<std::string> failing_seed_trace{};
    /// Populated on failure with the active method subset for `failing_seed` (empty if full catalog).
    std::vector<std::string> failing_seed_swarm_methods{};
    /// All distinct deduplicated failure buckets collected up to `MethodFuzzConfig::max_unique_failures`.
    std::vector<TestStochastic::DeduplicatedSeedFailure> unique_failures{};

    std::size_t seeds_completed{0};
    std::size_t swarm_seeds_executed{0};
    std::size_t total_operations_executed{0};
    std::size_t live_invariant_audits_run{0};
    std::size_t cow_views_pinned{0};
    std::size_t cow_view_verifications_run{0};
    std::size_t multi_clock_audits_run{0};
    double elapsed_ms{0.0};

    std::map<IdentityContract, std::size_t> executions_by_contract;
    std::map<std::string, std::size_t> executions_by_qualified_method;

    [[nodiscard]] std::string formatFailure() const;
};

/**
 * @brief Deterministically execute every single entry in every DataObjectMethodTable<T> at least once,
 *        verifying both verifyContractTransition() and validateEntityInvariants(dm) after every call.
 */
[[nodiscard]] MethodFuzzRunReport runExhaustiveMethodTableSmokeSweep(std::uint64_t seed = 0x5210'CAFEULL);

/**
 * @brief Run a multi-seed randomized method-bucket fuzz campaign across all 7 DataObject types.
 */
[[nodiscard]] MethodFuzzRunReport runMethodTableFuzzSuite(MethodFuzzConfig const & config = {});

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLE_FUZZER_HPP

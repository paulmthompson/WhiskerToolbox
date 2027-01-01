/**
 * @file RegistryCommandFuzzer.hpp
 * @brief Registry-driven ICommand auto-discovery, contract resolution, failure-atomicity, and LIFO undo fuzzer
 *
 * Uses an injected `CommandFuzzCatalog` sidecar (`tests/Entity/oracle_v2/CommandFuzzCatalog.hpp`),
 * keeping `ParameterSchema` and `Commands` completely decoupled from test-oracle contracts and fuzzing metadata:
 * - Auto-discovers all enrolled commands (`catalog.findCommand(info.name) != nullptr`) from `CommandRegistry`.
 * - Validates every sidecar field reference against the live `CommandInfo::parameter_schema`.
 * - Resolves `(CommandInfo, params_json, S_before, catalog) -> ResolvedCommandContract`.
 * - Verifies:
 *   1. Declared `IdentityContract` + `validateEntityInvariants(dm)` + `TombstoneLedger` non-resurrection
 *      when `CommandResult::success == true`.
 *   2. Universal Failure-Atomicity Law: `!result.success ==> Bucket 0: IdentityInvariant` (`S_after == S_before`).
 *   3. `Law A1` (`execute() + undo()` round-trip) across interleaved mid-stream pops and full LIFO stack drains.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_REGISTRY_COMMAND_FUZZER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_REGISTRY_COMMAND_FUZZER_HPP

#include "Commands/Core/CommandInfo.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "oracle_v2/CommandFuzzCatalog.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"
#include "stochastic/SwarmSubsetSampler.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class DataManager;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Pre-execution resolved forward and reverse (`undo`) contract expectations for a command call.
 */
struct ResolvedCommandContract {
    IdentityContract exec_contract{IdentityContract::IdentityInvariant};
    ContractTargetScope exec_scope{};
    IdentityContract undo_contract{IdentityContract::IdentityInvariant};
    ContractTargetScope undo_scope{};
};

/**
 * @brief Configuration for `runRegistryCommandFuzzer()`.
 */
struct CommandFuzzConfig {
    /// Number of independent randomized multi-command workspace seeds to execute.
    std::size_t num_seeds = 1000;
    /// Number of command / mid-stream undo operations executed per seed prior to final LIFO undo drain.
    std::size_t steps_per_seed = 24;
    /// Deterministic base seed (`seed = base_seed + seed_index`).
    std::uint64_t base_seed = 0x53A00000ULL;
    /// Probability `[0, 1]` of injecting a negative domain/collision fault to exercise failure atomicity.
    double negative_fault_probability = 0.18;
    /// Probability `[0, 1]` of popping a mid-stream LIFO `undo()` when `undo_stack` is non-empty.
    double mid_stream_undo_probability = 0.25;
    /// Stride (in steps) at which full live `validateEntityInvariants(dm)` is audited (plus end-of-seed).
    std::size_t live_invariant_stride = 6;
    /// Worker thread count (`0` = hardware concurrency capped at 8; `1` = deterministic single-threaded).
    std::size_t max_threads = 0;
    /// Drain the remaining LIFO `undo_stack` at the end of every seed and verify every reverse transition.
    bool drain_undo_at_seed_end = true;
    /// Maximum distinct normalized failure keys collected before halting (`1` = stop on first failure).
    std::size_t max_unique_failures = 1;
    /// Per-seed Swarm Testing verb-subset policy.
    TestStochastic::SwarmPolicy swarm_policy{
            .swarm_seed_fraction = 0.50,
            .min_subset_size = 5,
            .max_subset_size = 8,
            .suppress_destructive_probability = 0.50};
};

/**
 * @brief Aggregate diagnostics and coverage histogram returned by `runRegistryCommandFuzzer()`.
 */
struct CommandFuzzReport {
    bool ok = true;
    std::size_t enrolled_command_count = 0;
    std::size_t seeds_completed = 0;
    std::size_t total_exec_attempts = 0;
    std::size_t succeeded_exec_count = 0;
    std::size_t failed_atomic_exec_count = 0;
    std::size_t undo_verifications_run = 0;
    std::size_t live_invariant_audits_run = 0;
    std::size_t swarm_seeds_executed = 0;
    double elapsed_ms = 0.0;

    std::map<std::string, std::size_t> succeeded_by_command;
    std::map<std::string, std::size_t> failed_atomic_by_command;
    std::map<std::string, std::size_t> undone_by_command;

    std::uint64_t failing_seed = 0;
    std::size_t failing_step = 0;
    std::string failure_report;
    std::vector<std::string> failing_seed_trace;
    /// Populated on failure with the active command subset for `failing_seed` (empty if full catalog).
    std::vector<std::string> failing_seed_swarm_commands;
    /// All distinct deduplicated failure buckets collected up to `CommandFuzzConfig::max_unique_failures`.
    std::vector<TestStochastic::DeduplicatedSeedFailure> unique_failures;
};

/**
 * @brief Return all commands registered in @p registry that have an entry in @p catalog,
 *        sorted lexicographically by `CommandInfo::name`.
 */
[[nodiscard]] std::vector<commands::CommandInfo> discoverEnrolledCommands(
        commands::CommandRegistry const & registry = commands::CommandRegistry::instance(),
        CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog());

/**
 * @brief Return the sorted names of any commands registered in @p registry that do NOT have
 *        an entry in @p catalog (empty when 100% of registered commands are enrolled).
 */
[[nodiscard]] std::vector<std::string> findUnenrolledRegistryCommands(
        commands::CommandRegistry const & registry = commands::CommandRegistry::instance(),
        CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog());

/**
 * @brief Validate that every enrolled command's `CommandFuzzSpec` (`contract_spec` and
 *        `field_bindings`) matches field names present in its live `ParameterSchema`.
 *
 * @return Empty vector when all specs are structurally valid; descriptive violation strings otherwise.
 */
[[nodiscard]] std::vector<std::string> validateEnrolledCommandSpecs(
        std::span<commands::CommandInfo const> enrolled_commands,
        CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog());

/**
 * @brief Resolve forward (`execute`) and reverse (`undo`) contract expectations for @p command_name
 *        given @p params_json, pre-execution snapshot @p before, and sidecar @p catalog.
 */
[[nodiscard]] ResolvedCommandContract resolveCommandContract(
        std::string_view command_name,
        std::string const & params_json,
        IdentitySnapshot const & before,
        CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog());

/**
 * @brief Run the multi-seed `CommandRegistry`-driven state-machine, failure-atomicity, and LIFO `undo()` fuzzer.
 */
[[nodiscard]] CommandFuzzReport runRegistryCommandFuzzer(
        CommandFuzzConfig const & config = {},
        commands::CommandRegistry const & registry = commands::CommandRegistry::instance(),
        CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog());

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_REGISTRY_COMMAND_FUZZER_HPP

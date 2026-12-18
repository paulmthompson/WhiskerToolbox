/**
 * @file IdentityContractVerifier.hpp
 * @brief Declarative IdentityContract buckets (0-6) and universal pre/post transition verifiers
 *
 * Implements Phase S1 Step S1.2 of the ShadowOracle v2 roadmap:
 * - IdentityContract: 1-byte declarative contract category tagging DataObject methods,
 *   ICommands, and TransformsV2 algorithms.
 * - verifyContractTransition(): O(N) flat-vector set-algebra transition verifier checking
 *   Buckets 0-6 against (S_before, S_after) and advancing a persistent TombstoneLedger.
 * - verifyLiveContractTransition(): combines verifyContractTransition() with live
 *   DataManager <-> EntityRegistry audit via validateEntityInvariants().
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_IDENTITY_CONTRACT_VERIFIER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_IDENTITY_CONTRACT_VERIFIER_HPP

#include "Entity/EntityInvariantChecker.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class DataManager;

namespace Neuralyzer::Entity {

/**
 * @brief Declarative identity/ownership contract category for an operation.
 *
 * Placed in Neuralyzer::Entity so promotion to src/Entity/IdentityContract.hpp in
 * Phase S3 (CommandInfo / TransformMetadata tagging) preserves the exact qualified name.
 */
enum class IdentityContract : std::uint8_t {
    IdentityInvariant = 0,     ///< Read queries, CoW views, exporters, RenameData, RenameTimeFrame
    InPlaceValueMutation = 1,  ///< Mutable geometry handles, ChangeImageSize, Mode 2 1:1 in-place transforms
    PureMint = 2,              ///< addAtTime, addEvent, LoadData, SynthesizeData, Copy, CloneData
    MonotonicTombstone = 3,    ///< clearByEntityIds, clearAtTime, deleteByEntityIds, removeEvent, clear, DeleteData
    PartitionTransfer = 4,     ///< moveByEntityIds(A -> B), MoveByTimeRange(A -> B)
    CoalesceOrBranch = 5,      ///< Overlapping interval coalescing, 1:k split/merge in place
    DerivedTransformMapping = 6///< Out-of-place TransformsV2 pipelines & TensorDesignBuilder
};

/**
 * @brief Return the canonical enum identifier string for @p contract.
 */
[[nodiscard]] std::string_view identityContractName(IdentityContract contract) noexcept;

}// namespace Neuralyzer::Entity

namespace Neuralyzer::Entity::OracleV2 {

using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::identityContractName;

/**
 * @brief Scope parameters identifying the container(s) or clock aliases targeted by an operation.
 */
struct ContractTargetScope {
    /// Human-readable operation label included in diagnostic reports (e.g. "PointData::addAtTime").
    std::string operation_label{};

    /// Primary target container key (A in Buckets 1/3/4/5, destination B in Bucket 2, output Y in Bucket 6).
    std::string primary_key{};

    /// Destination container B in Bucket 4 (PartitionTransfer), or optional copy source A in Bucket 2 (PureMint).
    std::string secondary_key{};

    /// Upstream read-only input container keys {X_1, ..., X_k} in Bucket 6 (DerivedTransformMapping).
    std::vector<std::string> upstream_keys{};

    /// Optional {old_key, new_key} alias transition for RenameData under Bucket 0 (IdentityInvariant).
    std::optional<std::pair<std::string, std::string>> renamed_container_alias{};

    /// Optional {old_time_key, new_time_key} alias transition for RenameTimeFrame under Bucket 0 (IdentityInvariant).
    std::optional<std::pair<std::string, std::string>> renamed_clock_alias{};

    /// Optional expected post-transition time_key for SetTimeFrame clock rebind under Bucket 1 (InPlaceValueMutation).
    std::optional<std::string> expected_new_time_key{};

    /// Allow primary_key container itself to be removed from DataManager under Bucket 3 (e.g. DeleteData).
    bool allow_primary_container_removal{false};

    /// Require container_version to strictly increment (version_after > version_before) under Bucket 1.
    bool require_version_increment{false};

    /// Enforce strict within-time 0-based local_index equality on RegistrySlotSnapshot descriptors.
    bool check_registry_local_index{false};

    /// True when primary_key identifies a TimeFrame clock (TimeKey) rather than a DataObject container
    /// (e.g. DataManager::ensureTimeEntityId / ensureTimeEntityIds under Bucket 2 PureMint).
    bool target_is_clock{false};

    [[nodiscard]] static ContractTargetScope readOnly(std::string label = {}) {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        return s;
    }

    [[nodiscard]] static ContractTargetScope forTarget(std::string key, std::string label = {}) {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.primary_key = std::move(key);
        return s;
    }

    [[nodiscard]] static ContractTargetScope forClock(std::string time_key, std::string label = {}) {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.primary_key = std::move(time_key);
        s.target_is_clock = true;
        return s;
    }

    [[nodiscard]] static ContractTargetScope forCopy(
            std::string dst_key,
            std::string src_key,
            std::string label = {}) {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.primary_key = std::move(dst_key);
        s.secondary_key = std::move(src_key);
        return s;
    }

    [[nodiscard]] static ContractTargetScope forTransfer(
            std::string src_key,
            std::string dst_key,
            std::string label = {}) {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.primary_key = std::move(src_key);
        s.secondary_key = std::move(dst_key);
        return s;
    }

    [[nodiscard]] static ContractTargetScope forDerived(
            std::string output_key,
            std::vector<std::string> inputs,
            std::string label = {}) {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.primary_key = std::move(output_key);
        s.upstream_keys = std::move(inputs);
        return s;
    }

    [[nodiscard]] static ContractTargetScope forContainerRename(
            std::string old_key,
            std::string new_key,
            std::string label = "RenameData") {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.renamed_container_alias = std::make_pair(std::move(old_key), std::move(new_key));
        return s;
    }

    [[nodiscard]] static ContractTargetScope forClockRename(
            std::string old_time_key,
            std::string new_time_key,
            std::string label = "RenameTimeFrame") {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.renamed_clock_alias = std::make_pair(std::move(old_time_key), std::move(new_time_key));
        return s;
    }

    [[nodiscard]] static ContractTargetScope forClockRebind(
            std::string data_key,
            std::string new_time_key,
            std::string label = "SetTimeFrame") {
        ContractTargetScope s;
        s.operation_label = std::move(label);
        s.primary_key = std::move(data_key);
        s.expected_new_time_key = std::move(new_time_key);
        return s;
    }
};

/**
 * @brief Diagnostic result produced by verifyContractTransition() / verifyLiveContractTransition().
 */
struct ContractVerificationReport {
    IdentityContract contract{IdentityContract::IdentityInvariant};
    std::string operation_label;
    std::vector<std::string> violations;
    SnapshotDiff diff;

    [[nodiscard]] bool ok() const noexcept {
        return violations.empty();
    }

    /**
     * @brief Render a detailed human-readable failure report (or concise pass line when ok()).
     */
    [[nodiscard]] std::string formatReport(std::size_t max_ids_per_list = 8) const;
};

/**
 * @brief Verify that the transition @p before -> @p after obeys @p contract within @p scope,
 *        and advance @p ledger monotonically.
 *
 * @param contract Declared IdentityContract bucket (0..6).
 * @param scope Target container/alias scope for the operation.
 * @param before Snapshot captured immediately prior to executing the operation.
 * @param after Snapshot captured immediately after executing the operation.
 * @param ledger Persistent session TombstoneLedger (seeded from @p before if unseen, then advanced to @p after).
 * @return ContractVerificationReport (ok() == true iff zero violations occurred).
 */
[[nodiscard]] ContractVerificationReport verifyContractTransition(
        IdentityContract contract,
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        TombstoneLedger & ledger);

/**
 * @brief In-place buffer-reusing overload of verifyContractTransition() for high-throughput fuzz loops.
 */
void verifyContractTransitionInto(
        IdentityContract contract,
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        TombstoneLedger & ledger,
        ContractVerificationReport & report);

/**
 * @brief Verify both the snapshot-level IdentityContract transition and live DataManager <-> EntityRegistry
 *        invariants via validateEntityInvariants().
 *
 * @param dm Live DataManager after executing the operation.
 * @param contract Declared IdentityContract bucket (0..6).
 * @param scope Target container/alias scope for the operation.
 * @param before Snapshot captured prior to executing the operation.
 * @param after Snapshot captured after executing the operation.
 * @param ledger Persistent session TombstoneLedger.
 * @param invariant_options Options forwarded to validateEntityInvariants(dm, ...).
 * @return Combined ContractVerificationReport.
 * @post Neither @p dm nor its EntityRegistry is mutated.
 */
[[nodiscard]] ContractVerificationReport verifyLiveContractTransition(
        DataManager & dm,
        IdentityContract contract,
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        TombstoneLedger & ledger,
        EntityInvariantOptions const & invariant_options = {});

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_IDENTITY_CONTRACT_VERIFIER_HPP

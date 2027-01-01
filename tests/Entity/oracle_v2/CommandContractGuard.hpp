/**
 * @file CommandContractGuard.hpp
 * @brief Test-owned ICommandObserver verifying pre/post IdentitySnapshot contracts, failure
 *        atomicity (!result.success ==> IdentityInvariant), Law A1 undo() transitions, and
 *        nested composite ForEachKey dispatches.
 */

#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_COMMAND_CONTRACT_GUARD_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_COMMAND_CONTRACT_GUARD_HPP

#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "oracle_v2/CommandFuzzCatalog.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Drop-in `commands::ICommandObserver` enforcing ShadowOracle identity contracts across
 *        `executeSequence()`, `executeSingleCommand()`, `undoCommand()`, and `ForEachKey`.
 *
 * Usage in any command or pipeline test:
 * @code
 * CommandContractGuard guard;
 * ctx.observer = &guard;
 * auto res = commands::executeSequence(seq, ctx);
 * REQUIRE(guard.ok());
 * @endcode
 */
class CommandContractGuard final : public commands::ICommandObserver {
public:
    /// Self-contained constructor owning an internal session `TombstoneLedger`.
    explicit CommandContractGuard(
            CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog(),
            commands::CommandRegistry const & registry = commands::CommandRegistry::instance());

    /// Shared-ledger constructor allowing callers to supply an external `TombstoneLedger`.
    explicit CommandContractGuard(
            TombstoneLedger & external_ledger,
            CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog(),
            commands::CommandRegistry const & registry = commands::CommandRegistry::instance());

    void beforeExecute(
            commands::CommandDispatchInfo const & info,
            commands::CommandContext const & ctx) override;

    void afterExecute(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

    void beforeUndo(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandContext const & ctx) override;

    void afterUndo(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

    [[nodiscard]] bool ok() const noexcept { return _violations.empty(); }
    [[nodiscard]] std::vector<std::string> const & violations() const noexcept {
        return _violations;
    }
    [[nodiscard]] std::string formatViolations() const;

    [[nodiscard]] TombstoneLedger const & ledger() const noexcept { return *_ledger; }
    [[nodiscard]] TombstoneLedger & ledger() noexcept { return *_ledger; }

    [[nodiscard]] std::size_t topLevelExecCount() const noexcept { return _top_level_exec_count; }
    [[nodiscard]] std::size_t leafExecCount() const noexcept { return _leaf_exec_count; }
    [[nodiscard]] std::size_t leafUndoCount() const noexcept { return _leaf_undo_count; }
    [[nodiscard]] std::size_t failedAtomicCount() const noexcept { return _failed_atomic_count; }

    [[nodiscard]] std::map<std::string, std::size_t> const & succeededByCommand() const noexcept {
        return _succeeded_by_command;
    }
    [[nodiscard]] std::map<std::string, std::size_t> const & failedAtomicByCommand() const noexcept {
        return _failed_atomic_by_command;
    }
    [[nodiscard]] std::map<std::string, std::size_t> const & undoneByCommand() const noexcept {
        return _undone_by_command;
    }

    /// Clear recorded violations and counters while preserving or resetting the ledger.
    void clearViolations() noexcept { _violations.clear(); }

    /// Release tracked raw ICommand* bindings whenever the caller clears its undo stack.
    void clearPendingUndos() noexcept { _pending_undos.clear(); }

private:
    struct PendingUndoBinding {
        IdentityContract undo_contract{IdentityContract::IdentityInvariant};
        ContractTargetScope undo_scope{};
        ContractScopeKind scope_kind{ContractScopeKind::ReadOnly};
        EntityId primary_entity_id{0};
        EntityId secondary_entity_id{0};
    };

    struct ActiveExecFrame {
        std::string command_name;
        std::string effective_params_json;
        std::uint32_t nesting_depth = 0;
        bool is_composite = false;
        bool dispatched_child = false;
        bool has_before_snapshot = false;
        ContractScopeKind scope_kind = ContractScopeKind::ReadOnly;
        ResolvedCommandContract resolved{};
        EntityId pre_primary_entity_id{0};
        EntityId pre_secondary_entity_id{0};
    };

    struct ActiveUndoFrame {
        std::string command_name;
        std::string effective_params_json;
        std::uint32_t nesting_depth = 0;
        bool is_composite = false;
        bool dispatched_child = false;
        bool has_before_snapshot = false;
        IdentityContract undo_contract{IdentityContract::IdentityInvariant};
        ContractTargetScope undo_scope{};
    };

    void _ensurePoolDepth(std::size_t depth);
    void _ensureLedgerSeeded(IdentitySnapshot const & initial_snapshot);
    static void _refreshScopeAliasesFromLiveIds(
            DataManager const & dm,
            PendingUndoBinding const & binding,
            ContractTargetScope & scope);
    void _recordViolation(
            std::string_view phase_label,
            std::string_view command_name,
            std::uint32_t nesting_depth,
            std::string_view params_json,
            std::string const & detail);

    TombstoneLedger _owned_ledger;
    TombstoneLedger * _ledger{nullptr};
    bool _ledger_seeded = false;
    CommandFuzzCatalog const * _catalog{nullptr};
    commands::CommandRegistry const * _registry{nullptr};

    std::vector<ActiveExecFrame> _exec_stack;
    std::vector<ActiveUndoFrame> _undo_stack;
    std::vector<IdentitySnapshot> _before_snapshots;
    std::vector<IdentitySnapshot> _after_snapshots;
    IdentitySnapshot _last_leaf_after_snapshot;
    bool _has_last_leaf_after_snapshot = false;
    ContractVerificationReport _scratch_report;

    std::unordered_map<commands::ICommand const *, PendingUndoBinding> _pending_undos;
    std::vector<std::string> _violations;

    std::size_t _top_level_exec_count = 0;
    std::size_t _leaf_exec_count = 0;
    std::size_t _leaf_undo_count = 0;
    std::size_t _failed_atomic_count = 0;
    std::map<std::string, std::size_t> _succeeded_by_command;
    std::map<std::string, std::size_t> _failed_atomic_by_command;
    std::map<std::string, std::size_t> _undone_by_command;
};

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_COMMAND_CONTRACT_GUARD_HPP

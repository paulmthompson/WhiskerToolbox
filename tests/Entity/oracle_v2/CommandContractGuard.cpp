/**
 * @file CommandContractGuard.cpp
 * @brief Implementation of CommandContractGuard ICommandObserver verification.
 */

#include "oracle_v2/CommandContractGuard.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"
#include "DataManager.hpp"
#include "Entity/EntityRegistry.hpp"

#include <sstream>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

[[nodiscard]] EntityId lookupSnapshotEntityId(
        IdentitySnapshot const & snap,
        ContractScopeKind const scope_kind,
        std::string const & key,
        bool const target_is_clock) {
    if (key.empty()) {
        return EntityId{0};
    }
    bool const is_clock =
            (scope_kind == ContractScopeKind::SingleClock ||
             scope_kind == ContractScopeKind::ClockRename ||
             target_is_clock);
    if (is_clock) {
        auto const it = snap.clocks_by_key.find(key);
        return (it != snap.clocks_by_key.end()) ? it->second.clock_entity_id : EntityId{0};
    }
    auto const it = snap.containers_by_key.find(key);
    return (it != snap.containers_by_key.end()) ? it->second.container_id : EntityId{0};
}

}// namespace

void CommandContractGuard::_refreshScopeAliasesFromLiveIds(
        DataManager const & dm,
        PendingUndoBinding const & binding,
        ContractTargetScope & scope) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        return;
    }

    auto resolve_live_name = [&](EntityId const id) -> std::string {
        if (!id.isValid() || !reg->isAlive(id)) {
            return {};
        }
        return reg->containerName(id);
    };

    switch (binding.scope_kind) {
        case ContractScopeKind::SingleContainer:
        case ContractScopeKind::SingleClock:
        case ContractScopeKind::DerivedOutput:
        case ContractScopeKind::CopyPair: {
            if (std::string const live = resolve_live_name(binding.primary_entity_id);
                !live.empty()) {
                scope.primary_key = live;
            }
            break;
        }
        case ContractScopeKind::TransferPair: {
            // Undo of TransferPair(src -> dst) has undo_scope (primary=dst, secondary=src)
            if (std::string const live_dst = resolve_live_name(binding.secondary_entity_id);
                !live_dst.empty()) {
                scope.primary_key = live_dst;
            }
            if (std::string const live_src = resolve_live_name(binding.primary_entity_id);
                !live_src.empty()) {
                scope.secondary_key = live_src;
            }
            break;
        }
        case ContractScopeKind::ClockRebind: {
            if (std::string const live_c = resolve_live_name(binding.primary_entity_id);
                !live_c.empty()) {
                scope.primary_key = live_c;
            }
            if (std::string const live_clk = resolve_live_name(binding.secondary_entity_id);
                !live_clk.empty()) {
                scope.expected_new_time_key = live_clk;
            }
            break;
        }
        case ContractScopeKind::ReadOnly:
        case ContractScopeKind::ContainerRename:
        case ContractScopeKind::ClockRename:
            break;
    }
}

CommandContractGuard::CommandContractGuard(
        CommandFuzzCatalog const & catalog,
        commands::CommandRegistry const & registry)
    : _ledger(&_owned_ledger),
      _ledger_seeded(false),
      _catalog(&catalog),
      _registry(&registry) {}

CommandContractGuard::CommandContractGuard(
        TombstoneLedger & external_ledger,
        CommandFuzzCatalog const & catalog,
        commands::CommandRegistry const & registry)
    : _ledger(&external_ledger),
      _ledger_seeded(external_ledger.everSeenCount() > 0U || external_ledger.tombstonedCount() > 0U),
      _catalog(&catalog),
      _registry(&registry) {}

void CommandContractGuard::reset(TombstoneLedger & external_ledger) noexcept {
    _ledger = &external_ledger;
    _ledger_seeded =
            (external_ledger.everSeenCount() > 0U || external_ledger.tombstonedCount() > 0U);
    _exec_stack.clear();
    _undo_stack.clear();
    _has_last_leaf_after_snapshot = false;
    _pending_undos.clear();
    _violations.clear();
    _top_level_exec_count = 0U;
    _leaf_exec_count = 0U;
    _leaf_undo_count = 0U;
    _failed_atomic_count = 0U;
}

void CommandContractGuard::reset() noexcept {
    _owned_ledger = TombstoneLedger{};
    reset(_owned_ledger);
}

void CommandContractGuard::_ensurePoolDepth(std::size_t const depth) {
    if (_before_snapshots.size() <= depth) {
        _before_snapshots.resize(depth + 1U);
        _after_snapshots.resize(depth + 1U);
    }
}

void CommandContractGuard::_ensureLedgerSeeded(IdentitySnapshot const & initial_snapshot) {
    if (_ledger_seeded) {
        return;
    }
    _ledger_seeded = true;
    auto const errs = _ledger->recordSnapshot(initial_snapshot);
    for (std::string const & err: errs) {
        _violations.push_back("[CommandContractGuard initial TombstoneLedger] " + err);
    }
}

void CommandContractGuard::_recordViolation(
        std::string_view const phase_label,
        std::string_view const command_name,
        std::uint32_t const nesting_depth,
        std::string_view const params_json,
        std::string const & detail) {
    std::ostringstream oss;
    oss << "[CommandContractGuard " << phase_label << " depth=" << nesting_depth << "] "
        << command_name << "(" << params_json << "): " << detail;
    _violations.push_back(oss.str());
}

std::string CommandContractGuard::formatViolations() const {
    if (_violations.empty()) {
        return "CommandContractGuard: OK";
    }
    std::ostringstream oss;
    oss << "CommandContractGuard recorded " << _violations.size() << " violation(s):\n";
    for (std::size_t i = 0U; i < _violations.size(); ++i) {
        oss << "  " << (i + 1U) << ". " << _violations[i] << "\n";
    }
    return oss.str();
}

void CommandContractGuard::beforeExecute(
        commands::CommandDispatchInfo const & info,
        commands::CommandContext const & ctx) {
    if (!_exec_stack.empty()) {
        _exec_stack.back().dispatched_child = true;
    }

    std::size_t const slot = _exec_stack.size();
    _ensurePoolDepth(slot);

    CommandFuzzSpec const * fuzz_spec = _catalog->findCommand(info.command_name);
    bool const is_composite =
            fuzz_spec != nullptr &&
            fuzz_spec->contract_spec.kind == CommandContractKind::CompositeMetaCommand;

    ActiveExecFrame frame;
    frame.command_name = std::string(info.command_name);
    frame.effective_params_json = std::string(info.effective_params_json);
    frame.nesting_depth = info.nesting_depth;
    frame.is_composite = is_composite;
    if (fuzz_spec != nullptr) {
        frame.scope_kind = fuzz_spec->contract_spec.scope_kind;
    }

    if (ctx.data_manager != nullptr) {
        captureIdentitySnapshotInto(*ctx.data_manager, _before_snapshots[slot]);
        _ensureLedgerSeeded(_before_snapshots[slot]);
        frame.has_before_snapshot = true;

        if (!is_composite) {
            if (_registry->isKnown(frame.command_name)) {
                frame.resolved = resolveCommandContract(
                        frame.command_name,
                        frame.effective_params_json,
                        _before_snapshots[slot],
                        *_catalog);
            } else {
                _recordViolation(
                        "beforeExecute",
                        info.command_name,
                        info.nesting_depth,
                        info.effective_params_json,
                        "Dispatched command is missing from CommandRegistry");
            }

            if (fuzz_spec == nullptr) {
                _recordViolation(
                        "beforeExecute",
                        info.command_name,
                        info.nesting_depth,
                        info.effective_params_json,
                        "Dispatched command is missing from CommandFuzzCatalog");
            }

            frame.pre_primary_entity_id = lookupSnapshotEntityId(
                    _before_snapshots[slot],
                    frame.scope_kind,
                    frame.resolved.exec_scope.primary_key,
                    frame.resolved.exec_scope.target_is_clock);
            if (frame.scope_kind == ContractScopeKind::ClockRebind) {
                auto const it_c = _before_snapshots[slot].containers_by_key.find(
                        frame.resolved.exec_scope.primary_key);
                if (it_c != _before_snapshots[slot].containers_by_key.end()) {
                    frame.pre_secondary_entity_id = lookupSnapshotEntityId(
                            _before_snapshots[slot],
                            ContractScopeKind::SingleClock,
                            it_c->second.time_key,
                            true);
                }
            } else {
                frame.pre_secondary_entity_id = lookupSnapshotEntityId(
                        _before_snapshots[slot],
                        frame.scope_kind,
                        frame.resolved.exec_scope.secondary_key,
                        false);
            }
        }
    }

    _exec_stack.push_back(std::move(frame));
}

void CommandContractGuard::afterExecute(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & command,
        commands::CommandResult const & result,
        commands::CommandContext const & ctx) {
    if (_exec_stack.empty()) {
        _recordViolation(
                "afterExecute",
                info.command_name,
                info.nesting_depth,
                info.effective_params_json,
                "Unbalanced afterExecute callback with empty stack");
        return;
    }

    std::size_t const slot = _exec_stack.size() - 1U;
    ActiveExecFrame frame = std::move(_exec_stack.back());
    _exec_stack.pop_back();

    if (info.nesting_depth == 0U) {
        ++_top_level_exec_count;
    }

    if (!result.success) {
        ++_failed_atomic_count;
    }

    if (!frame.has_before_snapshot || ctx.data_manager == nullptr) {
        return;
    }

    captureIdentitySnapshotInto(*ctx.data_manager, _after_snapshots[slot]);

    if (frame.is_composite) {
        if (frame.dispatched_child) {
            // Every inner child command was verified step-by-step at nesting_depth + 1;
            // confirm the composite wrapper performed zero untracked side-door mutations afterward.
            if (_has_last_leaf_after_snapshot &&
                _after_snapshots[slot] != _last_leaf_after_snapshot) {
                auto const leak_diff =
                        diffIdentitySnapshots(_last_leaf_after_snapshot, _after_snapshots[slot]);
                _recordViolation(
                        "afterExecute(composite)",
                        frame.command_name,
                        frame.nesting_depth,
                        frame.effective_params_json,
                        "Composite command mutated DataManager outside inner executeSequence():\n" +
                                formatSnapshotDiff(leak_diff));
            }
        } else {
            // Composite ran 0 children (e.g. empty ForEachKey or early failure): must leave workspace invariant
            // without counting as a leaf execution.
            ContractTargetScope const scope = ContractTargetScope::readOnly(
                    result.success ? ("EmptyComposite(" + frame.command_name + ")")
                                   : ("FailedAtomic(" + frame.command_name + ")"));
            verifyContractTransitionInto(
                    IdentityContract::IdentityInvariant,
                    scope,
                    _before_snapshots[slot],
                    _after_snapshots[slot],
                    *_ledger,
                    _scratch_report);
            if (!_scratch_report.ok()) {
                _recordViolation(
                        result.success ? "afterExecute(empty-composite)"
                                       : "afterExecute(failure-atomicity)",
                        frame.command_name,
                        frame.nesting_depth,
                        frame.effective_params_json,
                        _scratch_report.formatReport());
            }
        }
        std::swap(_last_leaf_after_snapshot, _after_snapshots[slot]);
        _has_last_leaf_after_snapshot = true;
        return;
    }

    ++_leaf_exec_count;

    if (!result.success) {
        ContractTargetScope const fail_scope =
                ContractTargetScope::readOnly("FailedAtomic(" + frame.command_name + ")");
        verifyContractTransitionInto(
                IdentityContract::IdentityInvariant,
                fail_scope,
                _before_snapshots[slot],
                _after_snapshots[slot],
                *_ledger,
                _scratch_report);
    } else {
        verifyContractTransitionInto(
                frame.resolved.exec_contract,
                frame.resolved.exec_scope,
                _before_snapshots[slot],
                _after_snapshots[slot],
                *_ledger,
                _scratch_report);
    }

    if (!_scratch_report.ok()) {
        _recordViolation(
                result.success ? "afterExecute" : "afterExecute(failure-atomicity)",
                frame.command_name,
                frame.nesting_depth,
                frame.effective_params_json,
                _scratch_report.formatReport());
    }

    if (result.success && !frame.is_composite && command.isUndoable()) {
        // Prefer S_after lookup first so Mode 3 replacements (e.g. CreateData/CloneData/LoadData
        // overwrite) latch the newly minted live EntityId instead of the tombstoned pre-ID,
        // falling back to pre_primary_entity_id only when the container/clock was removed (DeleteData).
        EntityId primary_id = lookupSnapshotEntityId(
                _after_snapshots[slot],
                frame.scope_kind,
                frame.resolved.exec_scope.primary_key,
                frame.resolved.exec_scope.target_is_clock);
        if (!primary_id.isValid()) {
            primary_id = frame.pre_primary_entity_id;
        }
        _pending_undos[&command] = PendingUndoBinding{
                .undo_contract = frame.resolved.undo_contract,
                .undo_scope = frame.resolved.undo_scope,
                .scope_kind = frame.scope_kind,
                .primary_entity_id = primary_id,
                .secondary_entity_id = frame.pre_secondary_entity_id};
    }

    std::swap(_last_leaf_after_snapshot, _after_snapshots[slot]);
    _has_last_leaf_after_snapshot = true;
}

void CommandContractGuard::beforeUndo(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & command,
        commands::CommandContext const & ctx) {
    if (!_undo_stack.empty()) {
        _undo_stack.back().dispatched_child = true;
    }

    std::size_t const slot = _exec_stack.size() + _undo_stack.size();
    _ensurePoolDepth(slot);

    CommandFuzzSpec const * fuzz_spec = _catalog->findCommand(info.command_name);
    bool const is_composite =
            fuzz_spec != nullptr &&
            fuzz_spec->contract_spec.kind == CommandContractKind::CompositeMetaCommand;

    ActiveUndoFrame frame;
    frame.command_name = std::string(info.command_name);
    frame.effective_params_json = std::string(info.effective_params_json);
    frame.nesting_depth = info.nesting_depth;
    frame.is_composite = is_composite;

    if (ctx.data_manager != nullptr) {
        captureIdentitySnapshotInto(*ctx.data_manager, _before_snapshots[slot]);
        _ensureLedgerSeeded(_before_snapshots[slot]);
        frame.has_before_snapshot = true;

        if (!is_composite) {
            if (auto const it = _pending_undos.find(&command); it != _pending_undos.end()) {
                frame.undo_contract = it->second.undo_contract;
                frame.undo_scope = it->second.undo_scope;
                _refreshScopeAliasesFromLiveIds(*ctx.data_manager, it->second, frame.undo_scope);
            } else if (fuzz_spec == nullptr) {
                _recordViolation(
                        "beforeUndo",
                        info.command_name,
                        info.nesting_depth,
                        info.effective_params_json,
                        "Undone command is missing from CommandFuzzCatalog");
            } else if (_registry->isKnown(frame.command_name)) {
                auto const resolved = resolveCommandContract(
                        frame.command_name,
                        frame.effective_params_json,
                        _before_snapshots[slot],
                        *_catalog);
                frame.undo_contract = resolved.undo_contract;
                frame.undo_scope = resolved.undo_scope;
            } else {
                _recordViolation(
                        "beforeUndo",
                        info.command_name,
                        info.nesting_depth,
                        info.effective_params_json,
                        "Undone command is missing from CommandRegistry");
            }
        }
    }

    _undo_stack.push_back(std::move(frame));
}

void CommandContractGuard::afterUndo(
        commands::CommandDispatchInfo const & info,
        commands::ICommand const & command,
        commands::CommandResult const & result,
        commands::CommandContext const & ctx) {
    if (_undo_stack.empty()) {
        _recordViolation(
                "afterUndo",
                info.command_name,
                info.nesting_depth,
                info.effective_params_json,
                "Unbalanced afterUndo callback with empty stack");
        return;
    }

    std::size_t const slot = _exec_stack.size() + _undo_stack.size() - 1U;
    ActiveUndoFrame frame = std::move(_undo_stack.back());
    _undo_stack.pop_back();

    if (!frame.has_before_snapshot || ctx.data_manager == nullptr) {
        return;
    }

    captureIdentitySnapshotInto(*ctx.data_manager, _after_snapshots[slot]);

    if (frame.is_composite) {
        if (!result.success) {
            _recordViolation(
                    "afterUndo(composite)",
                    frame.command_name,
                    frame.nesting_depth,
                    frame.effective_params_json,
                    "Composite undo() failed: " + result.error_message);
        } else if (frame.dispatched_child) {
            if (_has_last_leaf_after_snapshot &&
                _after_snapshots[slot] != _last_leaf_after_snapshot) {
                auto const leak_diff =
                        diffIdentitySnapshots(_last_leaf_after_snapshot, _after_snapshots[slot]);
                _recordViolation(
                        "afterUndo(composite)",
                        frame.command_name,
                        frame.nesting_depth,
                        frame.effective_params_json,
                        "Composite undo() mutated DataManager outside inner undoCommand():\n" +
                                formatSnapshotDiff(leak_diff));
            }
        } else {
            ContractTargetScope const scope =
                    ContractTargetScope::readOnly("EmptyCompositeUndo(" + frame.command_name + ")");
            verifyContractTransitionInto(
                    IdentityContract::IdentityInvariant,
                    scope,
                    _before_snapshots[slot],
                    _after_snapshots[slot],
                    *_ledger,
                    _scratch_report);
            if (!_scratch_report.ok()) {
                _recordViolation(
                        "afterUndo(empty-composite)",
                        frame.command_name,
                        frame.nesting_depth,
                        frame.effective_params_json,
                        _scratch_report.formatReport());
            }
        }
        std::swap(_last_leaf_after_snapshot, _after_snapshots[slot]);
        _has_last_leaf_after_snapshot = true;
        return;
    }

    ++_leaf_undo_count;

    if (!result.success) {
        ContractTargetScope const fail_scope =
                ContractTargetScope::readOnly("FailedUndoAtomic(" + frame.command_name + ")");
        verifyContractTransitionInto(
                IdentityContract::IdentityInvariant,
                fail_scope,
                _before_snapshots[slot],
                _after_snapshots[slot],
                *_ledger,
                _scratch_report);
        _recordViolation(
                "afterUndo",
                frame.command_name,
                frame.nesting_depth,
                frame.effective_params_json,
                "undo() returned error: " + result.error_message);
    } else {
        verifyContractTransitionInto(
                frame.undo_contract,
                frame.undo_scope,
                _before_snapshots[slot],
                _after_snapshots[slot],
                *_ledger,
                _scratch_report);
        _pending_undos.erase(&command);
    }

    if (!_scratch_report.ok()) {
        _recordViolation(
                "afterUndo",
                frame.command_name,
                frame.nesting_depth,
                frame.effective_params_json,
                _scratch_report.formatReport());
    }

    std::swap(_last_leaf_after_snapshot, _after_snapshots[slot]);
    _has_last_leaf_after_snapshot = true;
}

}// namespace Neuralyzer::Entity::OracleV2

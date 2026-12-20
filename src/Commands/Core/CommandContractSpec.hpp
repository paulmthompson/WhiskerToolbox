/**
 * @file CommandContractSpec.hpp
 * @brief Declarative identity and ownership contract metadata attached to registered ICommands.
 *
 * Enables ShadowOracle v2 (RegistryCommandFuzzer) and future debug-mode CommandContractGuards to
 * resolve pre/post IdentityContract expectations, target scopes, undo contracts, and failure
 * atomicity directly from CommandRegistry introspection without per-command oracle code.
 *
 * @see Neuralyzer::Entity::IdentityContract
 * @see commands::CommandInfo
 */
#ifndef COMMAND_CONTRACT_SPEC_HPP
#define COMMAND_CONTRACT_SPEC_HPP

#include "Entity/IdentityContract.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace commands {

/**
 * @brief Execution verification regime for an enrolled ICommand.
 */
enum class CommandContractKind : std::uint8_t {
    Standard = 0,           ///< Single transition verified against a Bucket 0..6 IdentityContract
    CompositeMetaCommand = 1///< Meta-command (e.g. ForEachKey) verified compositionally per inner dispatch
};

/**
 * @brief Declarative target-binding pattern mapping ParameterSchema fields to a ContractTargetScope.
 */
enum class ContractScopeKind : std::uint8_t {
    ReadOnly = 0,       ///< Global read-only / navigation / export (e.g. AdvanceFrame, SaveData)
    SingleContainer = 1,///< Single target container key (e.g. DeleteData, DeleteByEntityIds, AddInterval)
    SingleClock = 2,    ///< Single target TimeFrame clock key (e.g. UpsampleTimeFrame)
    ContainerRename = 3,///< Container alias rename old_key -> new_key (RenameData)
    ClockRename = 4,    ///< TimeFrame clock alias rename old_time_key -> new_time_key (RenameTimeFrame)
    ClockRebind = 5,    ///< Container clock rebind data_key -> time_key (SetTimeFrame)
    TransferPair = 6,   ///< Partition move source_key -> destination_key (MoveByEntityIds, MoveByTimeRange)
    CopyPair = 7,       ///< Copy mint source_key -> destination_key (CopyByTimeRange)
    DerivedOutput = 8   ///< Derived output_key from upstream_key_fields (RunTransformsV2Pipeline*)
};

/**
 * @brief Static contract specification attached to CommandInfo for automated verification.
 */
struct CommandContractSpec {
    CommandContractKind kind = CommandContractKind::Standard;

    /// Primary IdentityContract expected when CommandResult::success == true.
    Neuralyzer::Entity::IdentityContract contract =
            Neuralyzer::Entity::IdentityContract::IdentityInvariant;

    /// Optional contract override when `primary_key_field` is absent prior to execution (e.g. create_if_missing).
    std::optional<Neuralyzer::Entity::IdentityContract> contract_if_primary_missing{};

    /// Optional contract override when `primary_key_field` already exists prior to execution (e.g. merge/overwrite).
    std::optional<Neuralyzer::Entity::IdentityContract> contract_if_primary_exists{};

    /// IdentityContract expected when ICommand::undo() reverses a successful execution.
    /// Defaults to `contract` when nullopt; commands that tombstone entities (DeleteData, DeleteByEntityIds)
    /// specify `PureMint` because tombstoned EntityIds are never resurrected upon undo.
    std::optional<Neuralyzer::Entity::IdentityContract> undo_contract{};

    ContractScopeKind scope_kind = ContractScopeKind::ReadOnly;

    /// ParameterSchema field name for the primary container/clock (or source_key in TransferPair, old_key in Rename).
    std::string primary_key_field{};

    /// ParameterSchema field name for the secondary container/clock (destination_key, new_key, or time_key).
    std::string secondary_key_field{};

    /// ParameterSchema field names for read-only upstream inputs in DerivedOutput commands.
    std::vector<std::string> upstream_key_fields{};

    /// True when Bucket 3 (MonotonicTombstone) is permitted to remove the primary container itself (e.g. DeleteData).
    bool allow_primary_container_removal = false;
};

}// namespace commands

#endif// COMMAND_CONTRACT_SPEC_HPP

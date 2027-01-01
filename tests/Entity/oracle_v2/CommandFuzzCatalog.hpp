/**
 * @file CommandFuzzCatalog.hpp
 * @brief Test-owned sidecar catalog mapping CommandRegistry commands and DataSynthesizer generators
 *        to their ShadowOracle IdentityContract specs and SchemaParamSynthesizer field bindings.
 *
 * Keeps all test-oracle contract specifications (`CommandContractSpec`) and workspace fuzzing
 * rules (`FuzzFieldBindingMap`) inside `tests/Entity/oracle_v2/`, with zero coupling or
 * test-specific enums in `src/ParameterSchema/`, `src/Commands/`, `src/Entity/`, or
 * `src/DataSynthesizer/`.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_COMMAND_FUZZ_CATALOG_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_COMMAND_FUZZ_CATALOG_HPP

#include "oracle_v2/IdentityContract.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Execution structure class for an ICommand contract specification.
 */
enum class CommandContractKind : std::uint8_t {
    Direct = 0,             ///< Standard single command verified directly via pre/post snapshots
    CompositeMetaCommand = 1///< Meta-command (e.g. ForEachKey) verified via inner command dispatches
};

/**
 * @brief Mapping rule tying `CommandInfo::parameter_schema` field names to `ContractTargetScope`.
 */
enum class ContractScopeKind : std::uint8_t {
    ReadOnly = 0,       ///< No container or clock keys mutated (SaveData, AdvanceFrame)
    SingleContainer = 1,///< `primary_key_field` names the target container
    SingleClock = 2,    ///< `primary_key_field` names the target TimeFrame clock
    ContainerRename = 3,///< `primary_key_field` (old_key) -> `secondary_key_field` (new_key)
    ClockRename = 4,    ///< `primary_key_field` (old_time_key) -> `secondary_key_field` (new_time_key)
    ClockRebind = 5,    ///< `primary_key_field` (data_key) rebound to `secondary_key_field` (time_key)
    TransferPair = 6,   ///< `primary_key_field` (source_key) -> `secondary_key_field` (destination_key)
    CopyPair = 7,       ///< `primary_key_field` (destination_key) <- `secondary_key_field` (source_key)
    DerivedOutput = 8   ///< `primary_key_field` (output_key) <- `upstream_key_fields`
};

/**
 * @brief Declarative identity contract and target-field binding for an `ICommand`.
 */
struct CommandContractSpec {
    CommandContractKind kind = CommandContractKind::Direct;

    /// Primary forward `execute()` contract bucket.
    IdentityContract contract = IdentityContract::IdentityInvariant;

    /// Optional state-dependent override when `primary_key_field` is NOT present in `S_before`.
    std::optional<IdentityContract> contract_if_primary_missing{};

    /// Optional state-dependent override when `primary_key_field` IS already present in `S_before`.
    std::optional<IdentityContract> contract_if_primary_exists{};

    /// Reverse `undo()` contract (`S_after_exec -> S_after_undo`) when `CommandInfo::supports_undo == true`.
    std::optional<IdentityContract> undo_contract{};

    /// Optional state-dependent `undo()` contract override when `primary_key_field` was missing before `execute()`.
    std::optional<IdentityContract> undo_contract_if_primary_missing{};

    /// Optional state-dependent `undo()` contract override when `primary_key_field` already existed before `execute()`.
    std::optional<IdentityContract> undo_contract_if_primary_exists{};

    /// Scope construction rule from JSON parameter fields.
    ContractScopeKind scope_kind = ContractScopeKind::ReadOnly;

    /// Parameter field name identifying the primary container or clock target.
    std::string primary_key_field{};

    /// Parameter field name identifying a secondary container or clock target.
    std::string secondary_key_field{};

    /// Optional secondary derived output container key field (e.g. `"output_draws_key"` on `PropagateUncertainty`).
    std::string secondary_output_key_field{};

    /// Parameter field names identifying upstream input containers (for `DerivedOutput`).
    std::vector<std::string> upstream_key_fields{};

    /// For `MonotonicTombstone`: true when the entire primary container itself may be deleted (`DeleteData`).
    bool allow_primary_container_removal = false;

    /// Optional parameter field name holding a dynamic data-type string (e.g. `"data_type"` on `LoadData`).
    std::string dynamic_data_type_field{};

    /// Optional companion `TimeFrame` key field created/overwritten alongside a synthesized container.
    std::string companion_time_key_field{};

    /// Optional companion `TimeFrame` lifecycle mode field (`"create_new"`, `"use_existing"`, `"overwrite"`).
    std::string companion_time_mode_field{};

    /// When true (`RunTransformsV2PipelineAtTime`), `contract_if_primary_exists = CoalesceOrBranch`
    /// applies only when the existing primary container is a mergeable ragged spatial type
    /// (`Points`, `Line`, `Mask`); non-mergeable existing types take Mode 3 `DerivedTransformMapping`.
    bool coalesce_only_when_primary_mergeable = false;
};

/**
 * @brief Complete test-side fuzzing and contract specification for one registered `ICommand`.
 */
struct CommandFuzzSpec {
    std::string command_name;
    CommandContractSpec contract_spec{};
    TestStochastic::FuzzFieldBindingMap field_bindings{};
    /// True for container- or data-destroying commands eligible for Swarm Testing suppression.
    bool is_destructive = false;
};

/**
 * @brief Sidecar catalog storing `CommandFuzzSpec` entries and per-generator field bindings.
 */
class CommandFuzzCatalog {
public:
    void registerCommand(CommandFuzzSpec spec);

    [[nodiscard]] CommandFuzzSpec const * findCommand(std::string_view command_name) const noexcept;

    [[nodiscard]] std::size_t enrolledCommandCount() const noexcept { return _commands.size(); }

    void registerGeneratorBindings(
            std::string generator_name,
            TestStochastic::FuzzFieldBindingMap bindings);

    [[nodiscard]] TestStochastic::FuzzFieldBindingMap const * findGeneratorBindings(
            std::string_view generator_name) const noexcept;

private:
    struct TransparentStringHash {
        using is_transparent = void;
        [[nodiscard]] std::size_t operator()(std::string_view const sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
    };

    std::unordered_map<std::string, CommandFuzzSpec, TransparentStringHash, std::equal_to<>>
            _commands;
    std::unordered_map<
            std::string,
            TestStochastic::FuzzFieldBindingMap,
            TransparentStringHash,
            std::equal_to<>>
            _generator_bindings;
};

/**
 * @brief Return the canonical ShadowOracle sidecar catalog for registered `ICommand` fuzzing.
 */
[[nodiscard]] CommandFuzzCatalog const & defaultCommandFuzzCatalog();

/**
 * @brief Idempotently register all Tier-2 command libraries enrolled in `CommandFuzzCatalog`
 *        (`Commands`, `DataSynthesizer`, `TransformsV2`, `TensorDesign`, and `Diagnostics`).
 */
void registerAllEnrolledCommandLibraries();

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_COMMAND_FUZZ_CATALOG_HPP

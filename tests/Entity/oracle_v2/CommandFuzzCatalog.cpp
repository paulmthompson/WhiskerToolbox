/**
 * @file CommandFuzzCatalog.cpp
 * @brief Canonical ShadowOracle v2 sidecar catalog for CommandRegistry and GeneratorRegistry fuzzing.
 */
#include "oracle_v2/CommandFuzzCatalog.hpp"

#include "Commands/register_core_commands.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "Diagnostics/register_diagnostics_commands.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include <mutex>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

void CommandFuzzCatalog::registerCommand(CommandFuzzSpec spec) {
    std::string key = spec.command_name;
    _commands[std::move(key)] = std::move(spec);
}

CommandFuzzSpec const * CommandFuzzCatalog::findCommand(
        std::string_view command_name) const noexcept {
    auto const it = _commands.find(std::string{command_name});
    return (it != _commands.end()) ? &it->second : nullptr;
}

void CommandFuzzCatalog::registerGeneratorBindings(
        std::string generator_name,
        TestStochastic::FuzzFieldBindingMap bindings) {
    _generator_bindings[std::move(generator_name)] = std::move(bindings);
}

TestStochastic::FuzzFieldBindingMap const * CommandFuzzCatalog::findGeneratorBindings(
        std::string_view generator_name) const noexcept {
    auto const it = _generator_bindings.find(std::string{generator_name});
    return (it != _generator_bindings.end()) ? &it->second : nullptr;
}

namespace {

[[nodiscard]] CommandFuzzCatalog buildDefaultCatalog() {
    using TestStochastic::FuzzFieldBinding;
    using TestStochastic::FuzzFieldRole;

    CommandFuzzCatalog cat;

    std::vector<DM_DataType> const kMovableDiscreteTypes = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::DigitalEvent};

    std::vector<DM_DataType> const kAllDiscreteTypes = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval};

    std::vector<DM_DataType> const kSaveableContainerTypes = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::Analog,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval,
            DM_DataType::Tensor};

    std::vector<DM_DataType> const kPipelineFullContainerTypes = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::Analog,
            DM_DataType::RaggedAnalog,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval,
            DM_DataType::Tensor};

    std::vector<DM_DataType> const kPipelineAtTimeContainerTypes = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::Analog,
            DM_DataType::RaggedAnalog,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval};

    // ========================================================================
    // Core Identity, Ownership, & Clock Commands
    // ========================================================================

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "RenameData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::IdentityInvariant,
                            .undo_contract = IdentityContract::IdentityInvariant,
                            .scope_kind = ContractScopeKind::ContainerRename,
                            .primary_key_field = "old_key",
                            .secondary_key_field = "new_key"},
            .field_bindings = {
                    {"old_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingDataKey}},
                    {"new_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .related_field = "old_key",
                             .target_must_not_exist = true}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "RenameTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::IdentityInvariant,
                            .undo_contract = IdentityContract::IdentityInvariant,
                            .scope_kind = ContractScopeKind::ClockRename,
                            .primary_key_field = "old_time_key",
                            .secondary_key_field = "new_time_key"},
            .field_bindings = {
                    {"old_time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}},
                    {"new_time_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::NewTimeKey,
                             .related_field = "old_time_key"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "SetTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::InPlaceValueMutation,
                            .undo_contract = IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::ClockRebind,
                            .primary_key_field = "data_key",
                            .secondary_key_field = "time_key"},
            .field_bindings = {
                    {"data_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingDataKey}},
                    {"time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "DeleteData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::MonotonicTombstone,
                            .undo_contract = IdentityContract::PureMint,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key",
                            .allow_primary_container_removal = true},
            .field_bindings = {
                    {"data_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingDataKey}}},
            .is_destructive = true});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "MoveByEntityIds",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PartitionTransfer,
                            .undo_contract = IdentityContract::PartitionTransfer,
                            .scope_kind = ContractScopeKind::TransferPair,
                            .primary_key_field = "source_key",
                            .secondary_key_field = "destination_key"},
            .field_bindings = {
                    {"source_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kMovableDiscreteTypes}},
                    {"destination_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kMovableDiscreteTypes,
                             .related_field = "source_key",
                             .prefer_distinct_from_related = true,
                             .cross_clock_flag_field = "convert_clock"}},
                    {"entity_ids",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::EntityIdList,
                             .related_field = "source_key"}},
                    {"group_id", FuzzFieldBinding{.role = FuzzFieldRole::EntityGroupId}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "DeleteByEntityIds",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::MonotonicTombstone,
                            .undo_contract = IdentityContract::PureMint,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key",
                            .allow_primary_container_removal = false},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kAllDiscreteTypes}},
                    {"entity_ids",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::EntityIdList,
                             .related_field = "data_key"}},
                    {"group_id", FuzzFieldBinding{.role = FuzzFieldRole::EntityGroupId}}},
            .is_destructive = true});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CreateData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::DerivedTransformMapping,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists =
                                    IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key"},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .related_field = "overwrite",
                             .target_must_not_exist = true}},
                    {"time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CloneData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::DerivedTransformMapping,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists =
                                    IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::DerivedOutput,
                            .primary_key_field = "destination_key",
                            .upstream_key_fields = {"source_key"}},
            .field_bindings = {
                    {"source_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kPipelineFullContainerTypes}},
                    {"destination_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .related_field = "overwrite",
                             .target_must_not_exist = true}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CopyByEntityIds",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .scope_kind = ContractScopeKind::CopyPair,
                            .primary_key_field = "destination_key",
                            .secondary_key_field = "source_key",
                            .allow_primary_container_removal = false},
            .field_bindings = {
                    {"source_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kAllDiscreteTypes}},
                    {"destination_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kAllDiscreteTypes,
                             .related_field = "source_key",
                             .prefer_distinct_from_related = true,
                             .cross_clock_flag_field = "convert_clock"}},
                    {"entity_ids",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::EntityIdList,
                             .related_field = "source_key"}},
                    {"group_id", FuzzFieldBinding{.role = FuzzFieldRole::EntityGroupId}}}});

    // ========================================================================
    // Frame-Range, Interval, Clock Upsample, & Navigation Commands
    // ========================================================================

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "MoveByTimeRange",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PartitionTransfer,
                            .undo_contract = IdentityContract::PartitionTransfer,
                            .scope_kind = ContractScopeKind::TransferPair,
                            .primary_key_field = "source_key",
                            .secondary_key_field = "destination_key"},
            .field_bindings = {
                    {"source_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kMovableDiscreteTypes}},
                    {"destination_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kMovableDiscreteTypes,
                             .related_field = "source_key",
                             .prefer_distinct_from_related = true}},
                    {"start_frame", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}},
                    {"end_frame",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::FrameIndex,
                             .related_field = "start_frame"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CopyByTimeRange",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .scope_kind = ContractScopeKind::CopyPair,
                            .primary_key_field = "destination_key",
                            .secondary_key_field = "source_key"},
            .field_bindings = {
                    {"source_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kMovableDiscreteTypes}},
                    {"destination_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kMovableDiscreteTypes,
                             .related_field = "source_key",
                             .prefer_distinct_from_related = true}},
                    {"start_frame", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}},
                    {"end_frame",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::FrameIndex,
                             .related_field = "start_frame"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "AddInterval",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::CoalesceOrBranch,
                            .contract_if_primary_missing = IdentityContract::PureMint,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "interval_key"},
            .field_bindings = {
                    {"interval_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .allowed_data_types = {DM_DataType::DigitalInterval},
                             .related_field = "create_if_missing"}},
                    {"start_frame", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}},
                    {"end_frame",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::FrameIndex,
                             .related_field = "start_frame"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "SetEventAtTime",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::CoalesceOrBranch,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key"},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {DM_DataType::DigitalInterval}}},
                    {"time", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "FlipEventAtTime",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::CoalesceOrBranch,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key"},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {DM_DataType::DigitalInterval}}},
                    {"time", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "ClearLineDataAtTime",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::MonotonicTombstone,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key",
                            .allow_primary_container_removal = false},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {DM_DataType::Line}}},
                    {"time", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}}},
            .is_destructive = true});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "SetDigitalEventAtTime",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key",
                            .allow_primary_container_removal = false},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {DM_DataType::DigitalEvent}}},
                    {"time", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "ClearIntervalRange",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::CoalesceOrBranch,
                            .undo_contract = IdentityContract::CoalesceOrBranch,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "interval_key"},
            .field_bindings = {
                    {"interval_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {DM_DataType::DigitalInterval}}},
                    {"start_frame", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}},
                    {"end_frame",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::FrameIndex,
                             .related_field = "start_frame"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "SetImageSize",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::InPlaceValueMutation,
                            .undo_contract = IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key"},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {
                                     DM_DataType::Points, DM_DataType::Line, DM_DataType::Mask}}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "ChangeImageSize",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key"},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {
                                     DM_DataType::Points, DM_DataType::Line, DM_DataType::Mask}}},
                    {"width", FuzzFieldBinding{.role = FuzzFieldRole::PlainValue, .max_value_override = 4096.0}},
                    {"height", FuzzFieldBinding{.role = FuzzFieldRole::PlainValue, .max_value_override = 4096.0}},
                    {"original_width", FuzzFieldBinding{.role = FuzzFieldRole::PlainValue, .max_value_override = 4096.0}},
                    {"original_height", FuzzFieldBinding{.role = FuzzFieldRole::PlainValue, .related_field = "original_width", .max_value_override = 4096.0}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "UpsampleTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::SingleClock,
                            .primary_key_field = "output_time_key"},
            .field_bindings = {
                    {"source_time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}},
                    {"output_time_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::NewTimeKey,
                             .related_field = "overwrite"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "DeclareTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::IdentityInvariant,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists = IdentityContract::IdentityInvariant,
                            .scope_kind = ContractScopeKind::SingleClock,
                            .primary_key_field = "time_key"},
            .field_bindings = {
                    {"time_key", FuzzFieldBinding{.role = FuzzFieldRole::NewTimeKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CreateLinearTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::InPlaceValueMutation,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists =
                                    IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::SingleClock,
                            .primary_key_field = "output_time_key"},
            .field_bindings = {
                    {"output_time_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::NewTimeKey,
                             .related_field = "overwrite"}},
                    {"count",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::PlainValue,
                             .min_value_override = 16.0,
                             .max_value_override = 256.0}},
                    {"start_tick",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::PlainValue,
                             .min_value_override = -1000.0,
                             .max_value_override = 1000.0}},
                    {"step_ticks",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::PlainValue,
                             .min_value_override = 1.0,
                             .max_value_override = 50.0}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CreateDerivedTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::InPlaceValueMutation,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists =
                                    IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::SingleClock,
                            .primary_key_field = "output_time_key"},
            .field_bindings = {
                    {"output_time_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::NewTimeKey,
                             .related_field = "overwrite"}},
                    {"source_time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}},
                    {"source_series_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {
                                     DM_DataType::DigitalInterval,
                                     DM_DataType::DigitalEvent}}},
                    {"source_type", FuzzFieldBinding{.role = FuzzFieldRole::DataTypeIdentifier, .related_field = "source_series_key"}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "CreateMaxValueTimeFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::InPlaceValueMutation,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists =
                                    IdentityContract::InPlaceValueMutation,
                            .scope_kind = ContractScopeKind::SingleClock,
                            .primary_key_field = "output_time_key"},
            .field_bindings = {
                    {"output_time_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::NewTimeKey,
                             .related_field = "overwrite"}},
                    {"source_data_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingDataKey}},
                    {"start_value",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::PlainValue,
                             .min_value_override = 0.0,
                             .max_value_override = 2.0}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "AdvanceFrame",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::IdentityInvariant,
                            .scope_kind = ContractScopeKind::ReadOnly},
            .field_bindings = {}});

    // ========================================================================
    // Generator Synthesis & Scratch Persistence Commands
    // ========================================================================

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "SaveData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::IdentityInvariant,
                            .scope_kind = ContractScopeKind::ReadOnly},
            .field_bindings = {
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kSaveableContainerTypes}},
                    {"format",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::FormatIdentifier,
                             .allowed_values_override = {"csv"}}},
                    {"path",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ScratchFilePath,
                             .related_field = "data_key"}},
                    {"format_options",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::DynamicSubParams,
                             .related_field = "data_key"}},
                    {"backup_suffix",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::PlainValue,
                             .allowed_values_override = {".bak", ".prev"}}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "LoadData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::DerivedTransformMapping,
                            .undo_contract = IdentityContract::MonotonicTombstone,
                            .undo_contract_if_primary_exists =
                                    IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "data_key",
                            .dynamic_data_type_field = "data_type"},
            .field_bindings = {
                    {"filepath", FuzzFieldBinding{.role = FuzzFieldRole::ScratchFilePath}},
                    {"data_type",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::DataTypeIdentifier,
                             .related_field = "filepath"}},
                    {"format",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::FormatIdentifier,
                             .related_field = "filepath"}},
                    {"format_options",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::DynamicSubParams,
                             .related_field = "filepath"}},
                    {"data_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .related_field = "data_type"}},
                    {"time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "SynthesizeData",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::PureMint,
                            .contract_if_primary_exists = IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::SingleContainer,
                            .primary_key_field = "output_key",
                            .companion_time_key_field = "time_key",
                            .companion_time_mode_field = "time_frame_mode"},
            .field_bindings = {
                    {"output_key", FuzzFieldBinding{.role = FuzzFieldRole::TargetDataKey}},
                    {"generator_name", FuzzFieldBinding{.role = FuzzFieldRole::GeneratorName}},
                    {"output_type",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::DataTypeIdentifier,
                             .related_field = "generator_name"}},
                    {"parameters",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::DynamicSubParams,
                             .related_field = "generator_name"}},
                    {"time_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::NewTimeKey,
                             .related_field = "time_frame_mode"}}}});

    // ========================================================================
    // TransformsV2 Pipeline & Composite Meta-Commands
    // ========================================================================

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "RunTransformsV2Pipeline",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::DerivedOutput,
                            .primary_key_field = "output_key",
                            .upstream_key_fields = {"input_key"}},
            .field_bindings = {
                    {"input_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kPipelineFullContainerTypes}},
                    {"output_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .related_field = "input_key"}},
                    {"pipeline_path",
                     FuzzFieldBinding{.role = FuzzFieldRole::ScratchFilePath}},
                    {"output_time_key",
                     FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "RunTransformsV2PipelineAtTime",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::DerivedTransformMapping,
                            .contract_if_primary_missing =
                                    IdentityContract::DerivedTransformMapping,
                            .contract_if_primary_exists = IdentityContract::CoalesceOrBranch,
                            .scope_kind = ContractScopeKind::DerivedOutput,
                            .primary_key_field = "output_key",
                            .upstream_key_fields = {"input_key"},
                            .coalesce_only_when_primary_mergeable = true},
            .field_bindings = {
                    {"input_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = kPipelineAtTimeContainerTypes}},
                    {"output_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::TargetDataKey,
                             .related_field = "input_key"}},
                    {"time", FuzzFieldBinding{.role = FuzzFieldRole::FrameIndex}},
                    {"pipeline_path",
                     FuzzFieldBinding{.role = FuzzFieldRole::ScratchFilePath}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "BuildTensorDesign",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::DerivedOutput,
                            .primary_key_field = "output_key",
                            .upstream_key_fields = {}},
            .field_bindings = {
                    {"output_key", FuzzFieldBinding{.role = FuzzFieldRole::TargetDataKey}},
                    {"design_json_path", FuzzFieldBinding{.role = FuzzFieldRole::ScratchFilePath}},
                    {"output_time_key", FuzzFieldBinding{.role = FuzzFieldRole::ExistingTimeKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "PropagateUncertainty",
            .contract_spec =
                    CommandContractSpec{
                            .contract = IdentityContract::DerivedTransformMapping,
                            .scope_kind = ContractScopeKind::DerivedOutput,
                            .primary_key_field = "output_key",
                            .secondary_output_key_field = "output_draws_key",
                            .upstream_key_fields = {"target_key"}},
            .field_bindings = {
                    {"target_key",
                     FuzzFieldBinding{
                             .role = FuzzFieldRole::ExistingDataKey,
                             .allowed_data_types = {DM_DataType::Analog, DM_DataType::Tensor}}},
                    {"output_key", FuzzFieldBinding{.role = FuzzFieldRole::TargetDataKey}},
                    {"output_draws_key", FuzzFieldBinding{.role = FuzzFieldRole::TargetDataKey}}}});

    cat.registerCommand(CommandFuzzSpec{
            .command_name = "ForEachKey",
            .contract_spec =
                    CommandContractSpec{
                            .kind = CommandContractKind::CompositeMetaCommand,
                            .contract = IdentityContract::IdentityInvariant,
                            .scope_kind = ContractScopeKind::ReadOnly},
            .field_bindings = {
                    {"variable", FuzzFieldBinding{.role = FuzzFieldRole::PlainValue}}}});

    // ========================================================================
    // DataSynthesizer Generator Field Bindings (DataManager-coupled generators)
    // ========================================================================

    cat.registerGeneratorBindings(
            "InhomogeneousPoissonEvents",
            {{"rate_signal_key",
              FuzzFieldBinding{
                      .role = FuzzFieldRole::ExistingDataKey,
                      .allowed_data_types = {DM_DataType::Analog}}},
             {"rate_scale",
              FuzzFieldBinding{
                      .role = FuzzFieldRole::PlainValue,
                      .min_value_override = 0.05,
                      .max_value_override = 5.0}}});

    return cat;
}

}// namespace

CommandFuzzCatalog const & defaultCommandFuzzCatalog() {
    static CommandFuzzCatalog const kDefaultCatalog = buildDefaultCatalog();
    return kDefaultCatalog;
}

void registerAllEnrolledCommandLibraries() {
    static std::once_flag registered_once;
    std::call_once(registered_once, []() {
        commands::register_core_commands();
        Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();
        Neuralyzer::Transforms::V2::register_transformsv2_commands();
        Neuralyzer::TensorDesign::register_tensordesign_commands();
        Neuralyzer::Diagnostics::register_diagnostics_commands();
    });
}

}// namespace Neuralyzer::Entity::OracleV2

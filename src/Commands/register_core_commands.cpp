/**
 * @file register_core_commands.cpp
 * @brief Registers all built-in commands with the CommandRegistry singleton
 */

#include "register_core_commands.hpp"

#include "CommandUIHints.hpp"
#include "Core/CommandRegistry.hpp"
#include "DataObjects/ChangeImageSize.hpp"
#include "DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "DataObjects/DigitalTimeSeries/FlipEventAtTime.hpp"
#include "DataObjects/DigitalTimeSeries/SetEventAtTime.hpp"
#include "DataObjects/Lines/ClearLineDataAtTime.hpp"
#include "IO/LoadData.hpp"
#include "IO/SaveData.hpp"
#include "Identity/DeleteByEntityIds.hpp"
#include "Identity/DeleteData.hpp"
#include "Identity/MoveByEntityIds.hpp"
#include "Identity/RenameData.hpp"
#include "Identity/RenameTimeFrame.hpp"
#include "Identity/SetTimeFrame.hpp"

#include "AdvanceFrame.hpp"
#include "CopyByTimeRange.hpp"
#include "ForEachKey.hpp"
#include "MoveByTimeRange.hpp"
#include "UpsampleTimeFrame.hpp"

namespace commands {

void register_core_commands() {
    auto & reg = CommandRegistry::instance();

    // Guard against double-registration
    if (reg.isKnown("MoveByTimeRange")) {
        return;
    }

    using Neuralyzer::Entity::IdentityContract;

    registerTypedCommand<MoveByTimeRange, MoveByTimeRangeParams>(
            reg,
            "MoveByTimeRange",
            {.name = "MoveByTimeRange",
             .description = "Move entities in a time range from one data object to another of the same type",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"LineData", "PointData", "MaskData", "DigitalEventSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::PartitionTransfer,
                     .undo_contract = IdentityContract::PartitionTransfer,
                     .scope_kind = ContractScopeKind::TransferPair,
                     .primary_key_field = "source_key",
                     .secondary_key_field = "destination_key"}},
            annotateMoveByTimeRangeSchema);

    registerTypedCommand<CopyByTimeRange, CopyByTimeRangeParams>(
            reg,
            "CopyByTimeRange",
            {.name = "CopyByTimeRange",
             .description = "Copy entities in a time range from one data object to another",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"LineData", "PointData", "MaskData", "DigitalEventSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::PureMint,
                     .scope_kind = ContractScopeKind::CopyPair,
                     .primary_key_field = "destination_key",
                     .secondary_key_field = "source_key"}},
            annotateCopyByTimeRangeSchema);

    registerTypedCommand<AddInterval, AddIntervalParams>(
            reg,
            "AddInterval",
            {.name = "AddInterval",
             .description = "Append an interval to a DigitalIntervalSeries, creating it if needed",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"DigitalIntervalSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::CoalesceOrBranch,
                     .contract_if_primary_missing = IdentityContract::PureMint,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "interval_key"}},
            annotateAddIntervalSchema);

    registerTypedCommand<AdvanceFrame, AdvanceFrameParams>(
            reg,
            "AdvanceFrame",
            {.name = "AdvanceFrame",
             .description = "Shift the current visualization frame by a signed delta",
             .category = "navigation",
             .supports_undo = false,
             .supported_data_types = {},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::IdentityInvariant,
                     .scope_kind = ContractScopeKind::ReadOnly}},
            annotateAdvanceFrameSchema);

    registerTypedCommand<SetEventAtTime, SetEventAtTimeParams>(
            reg,
            "SetEventAtTime",
            {.name = "SetEventAtTime",
             .description = "Set or clear DigitalIntervalSeries membership at a single time index",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"DigitalIntervalSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::CoalesceOrBranch,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "data_key"}},
            annotateSetEventAtTimeSchema);

    registerTypedCommand<ClearLineDataAtTime, ClearLineDataAtTimeParams>(
            reg,
            "ClearLineDataAtTime",
            {.name = "ClearLineDataAtTime",
             .description = "Remove all LineData entries at a single time index",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"LineData"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::MonotonicTombstone,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "data_key",
                     .allow_primary_container_removal = false}},
            annotateClearLineDataAtTimeSchema);

    registerTypedCommand<FlipEventAtTime, FlipEventAtTimeParams>(
            reg,
            "FlipEventAtTime",
            {.name = "FlipEventAtTime",
             .description = "Toggle DigitalIntervalSeries membership at a single time index",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"DigitalIntervalSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::CoalesceOrBranch,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "data_key"}},
            annotateFlipEventAtTimeSchema);

    registerTypedCommand<ForEachKey, ForEachKeyParams>(
            reg,
            "ForEachKey",
            {.name = "ForEachKey",
             .description = "Iterate a list of values, binding each to a template variable and executing sub-commands",
             .category = "meta",
             .supports_undo = false,
             .supported_data_types = {}},
            annotateForEachKeySchema);

    registerTypedCommand<SaveData, SaveDataParams>(
            reg,
            "SaveData",
            {.name = "SaveData",
             .description = "Save a data object from DataManager to disk via the LoaderRegistry",
             .category = "persistence",
             .supports_undo = false,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData"}},
            annotateSaveDataSchema);

    registerTypedCommand<LoadData, LoadDataParams>(
            reg,
            "LoadData",
            {.name = "LoadData",
             .description = "Load data from disk into DataManager via the LoaderRegistry",
             .category = "persistence",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "TimeFrame"}},
            annotateLoadDataSchema);

    registerTypedCommand<ChangeImageSize, ChangeImageSizeParams>(
            reg,
            "ChangeImageSize",
            {.name = "ChangeImageSize",
             .description = "Set or rescale the ImageSize coordinate space of a spatial data object",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"PointData", "LineData", "MaskData"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::InPlaceValueMutation,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "data_key"}},
            annotateChangeImageSizeSchema);

    registerTypedCommand<UpsampleTimeFrame, UpsampleTimeFrameParams>(
            reg,
            "UpsampleTimeFrame",
            {.name = "UpsampleTimeFrame",
             .description = "Create an upsampled TimeFrame by linearly interpolating source clock values",
             .category = "timeframe",
             .supports_undo = false,
             .supported_data_types = {},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::PureMint,
                     .contract_if_primary_exists = IdentityContract::InPlaceValueMutation,
                     .scope_kind = ContractScopeKind::SingleClock,
                     .primary_key_field = "output_time_key"}},
            annotateUpsampleTimeFrameSchema);

    registerTypedCommand<RenameData, RenameDataParams>(
            reg,
            "RenameData",
            {.name = "RenameData",
             .description = "Rename a hosted container alias in O(1) while preserving ContainerEntity and element EntityIds",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "MediaData"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::IdentityInvariant,
                     .undo_contract = IdentityContract::IdentityInvariant,
                     .scope_kind = ContractScopeKind::ContainerRename,
                     .primary_key_field = "old_key",
                     .secondary_key_field = "new_key"}},
            annotateRenameDataSchema);

    registerTypedCommand<RenameTimeFrame, RenameTimeFrameParams>(
            reg,
            "RenameTimeFrame",
            {.name = "RenameTimeFrame",
             .description = "Rename a hosted TimeFrame clock alias in O(1) while preserving TimeFrameEntity and TimeEntity ownership",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"TimeFrame"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::IdentityInvariant,
                     .undo_contract = IdentityContract::IdentityInvariant,
                     .scope_kind = ContractScopeKind::ClockRename,
                     .primary_key_field = "old_time_key",
                     .secondary_key_field = "new_time_key"}},
            annotateRenameTimeFrameSchema);

    registerTypedCommand<SetTimeFrame, SetTimeFrameParams>(
            reg,
            "SetTimeFrame",
            {.name = "SetTimeFrame",
             .description = "Rebind a hosted container to a target TimeFrame clock, bumping its container version",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "MediaData"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::InPlaceValueMutation,
                     .undo_contract = IdentityContract::InPlaceValueMutation,
                     .scope_kind = ContractScopeKind::ClockRebind,
                     .primary_key_field = "data_key",
                     .secondary_key_field = "time_key"}},
            annotateSetTimeFrameSchema);

    registerTypedCommand<DeleteData, DeleteDataParams>(
            reg,
            "DeleteData",
            {.name = "DeleteData",
             .description = "Delete a hosted container and tombstone its owned entities with full undo restoration",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "MediaData"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::MonotonicTombstone,
                     .undo_contract = IdentityContract::PureMint,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "data_key",
                     .allow_primary_container_removal = true}},
            annotateDeleteDataSchema);

    registerTypedCommand<MoveByEntityIds, MoveByEntityIdsParams>(
            reg,
            "MoveByEntityIds",
            {.name = "MoveByEntityIds",
             .description = "Move discrete entities by explicit EntityIds and/or GroupId between same-type containers",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "DigitalEventSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::PartitionTransfer,
                     .undo_contract = IdentityContract::PartitionTransfer,
                     .scope_kind = ContractScopeKind::TransferPair,
                     .primary_key_field = "source_key",
                     .secondary_key_field = "destination_key"}},
            annotateMoveByEntityIdsSchema);

    registerTypedCommand<DeleteByEntityIds, DeleteByEntityIdsParams>(
            reg,
            "DeleteByEntityIds",
            {.name = "DeleteByEntityIds",
             .description = "Delete discrete entities by explicit EntityIds and/or GroupId with undo restoration",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "DigitalEventSeries", "DigitalIntervalSeries"},
             .contract_spec = CommandContractSpec{
                     .contract = IdentityContract::MonotonicTombstone,
                     .undo_contract = IdentityContract::PureMint,
                     .scope_kind = ContractScopeKind::SingleContainer,
                     .primary_key_field = "data_key",
                     .allow_primary_container_removal = false}},
            annotateDeleteByEntityIdsSchema);
}

}// namespace commands

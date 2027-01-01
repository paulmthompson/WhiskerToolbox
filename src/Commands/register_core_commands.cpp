/**
 * @file register_core_commands.cpp
 * @brief Registers all built-in commands with the CommandRegistry singleton
 */

#include "register_core_commands.hpp"

#include "CommandUIHints.hpp"
#include "Core/CommandRegistry.hpp"
#include "DataObjects/ChangeImageSize.hpp"
#include "DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "DataObjects/DigitalTimeSeries/ClearIntervalRange.hpp"
#include "DataObjects/DigitalTimeSeries/FlipEventAtTime.hpp"
#include "DataObjects/DigitalTimeSeries/SetDigitalEventAtTime.hpp"
#include "DataObjects/DigitalTimeSeries/SetEventAtTime.hpp"
#include "DataObjects/Lines/ClearLineDataAtTime.hpp"
#include "DataObjects/SetImageSize.hpp"
#include "IO/LoadData.hpp"
#include "IO/SaveData.hpp"
#include "Identity/CloneData.hpp"
#include "Identity/CopyByEntityIds.hpp"
#include "Identity/CreateData.hpp"
#include "Identity/DeleteByEntityIds.hpp"
#include "Identity/DeleteData.hpp"
#include "Identity/MoveByEntityIds.hpp"
#include "Identity/RenameData.hpp"
#include "Identity/RenameTimeFrame.hpp"
#include "Identity/SetTimeFrame.hpp"

#include "AdvanceFrame.hpp"
#include "CopyByTimeRange.hpp"
#include "CreateDerivedTimeFrame.hpp"
#include "CreateLinearTimeFrame.hpp"
#include "CreateMaxValueTimeFrame.hpp"
#include "DeclareTimeFrame.hpp"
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

    registerTypedCommand<MoveByTimeRange, MoveByTimeRangeParams>(
            reg,
            "MoveByTimeRange",
            {.name = "MoveByTimeRange",
             .description = "Move entities in a time range from one data object to another of the same type",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"LineData", "PointData", "MaskData", "DigitalEventSeries"},
             .parameter_schema = {}},
            annotateMoveByTimeRangeSchema);

    registerTypedCommand<CopyByTimeRange, CopyByTimeRangeParams>(
            reg,
            "CopyByTimeRange",
            {.name = "CopyByTimeRange",
             .description = "Copy entities in a time range from one data object to another",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {
                     "LineData",
                     "PointData",
                     "MaskData",
                     "DigitalEventSeries",
                     "DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateCopyByTimeRangeSchema);

    registerTypedCommand<AddInterval, AddIntervalParams>(
            reg,
            "AddInterval",
            {.name = "AddInterval",
             .description = "Append an interval to a DigitalIntervalSeries, creating it if needed",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateAddIntervalSchema);

    registerTypedCommand<AdvanceFrame, AdvanceFrameParams>(
            reg,
            "AdvanceFrame",
            {.name = "AdvanceFrame",
             .description = "Shift the current visualization frame by a signed delta",
             .category = "navigation",
             .supports_undo = false,
             .supported_data_types = {},
             .parameter_schema = {},
             .is_mutating = false},
            annotateAdvanceFrameSchema);

    registerTypedCommand<SetEventAtTime, SetEventAtTimeParams>(
            reg,
            "SetEventAtTime",
            {.name = "SetEventAtTime",
             .description = "Set or clear DigitalIntervalSeries membership at a single time index",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateSetEventAtTimeSchema);

    registerTypedCommand<ClearLineDataAtTime, ClearLineDataAtTimeParams>(
            reg,
            "ClearLineDataAtTime",
            {.name = "ClearLineDataAtTime",
             .description = "Remove all LineData entries at a single time index",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"LineData"},
             .parameter_schema = {}},
            annotateClearLineDataAtTimeSchema);

    registerTypedCommand<FlipEventAtTime, FlipEventAtTimeParams>(
            reg,
            "FlipEventAtTime",
            {.name = "FlipEventAtTime",
             .description = "Toggle DigitalIntervalSeries membership at a single time index",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateFlipEventAtTimeSchema);

    registerTypedCommand<ForEachKey, ForEachKeyParams>(
            reg,
            "ForEachKey",
            {.name = "ForEachKey",
             .description = "Iterate a list of values, binding each to a template variable and executing sub-commands",
             .category = "meta",
             .supports_undo = false,
             .supported_data_types = {},
             .parameter_schema = {}},
            annotateForEachKeySchema);

    registerTypedCommand<SaveData, SaveDataParams>(
            reg,
            "SaveData",
            {.name = "SaveData",
             .description = "Save a data object from DataManager to disk via the LoaderRegistry",
             .category = "persistence",
             .supports_undo = false,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData"},
             .parameter_schema = {},
             .is_mutating = false},
            annotateSaveDataSchema);

    registerTypedCommand<LoadData, LoadDataParams>(
            reg,
            "LoadData",
            {.name = "LoadData",
             .description = "Load data from disk into DataManager via the LoaderRegistry",
             .category = "persistence",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "TimeFrame"},
             .parameter_schema = {}},
            annotateLoadDataSchema);

    registerTypedCommand<ChangeImageSize, ChangeImageSizeParams>(
            reg,
            "ChangeImageSize",
            {.name = "ChangeImageSize",
             .description = "Set or rescale the ImageSize coordinate space of a spatial data object",
             .category = "data_mutation",
             .supports_undo = false,
             .supported_data_types = {"PointData", "LineData", "MaskData"},
             .parameter_schema = {}},
            annotateChangeImageSizeSchema);

    registerTypedCommand<UpsampleTimeFrame, UpsampleTimeFrameParams>(
            reg,
            "UpsampleTimeFrame",
            {.name = "UpsampleTimeFrame",
             .description = "Create an upsampled TimeFrame by linearly interpolating source clock values",
             .category = "timeframe",
             .supports_undo = false,
             .supported_data_types = {},
             .parameter_schema = {}},
            annotateUpsampleTimeFrameSchema);

    registerTypedCommand<DeclareTimeFrame, DeclareTimeFrameParams>(
            reg,
            "DeclareTimeFrame",
            {.name = "DeclareTimeFrame",
             .description = "Pre-declare an empty placeholder TimeFrame clock key if not already present",
             .category = "timeframe",
             .supports_undo = true,
             .supported_data_types = {"TimeFrame"},
             .parameter_schema = {}},
            annotateDeclareTimeFrameSchema);

    registerTypedCommand<CreateLinearTimeFrame, CreateLinearTimeFrameParams>(
            reg,
            "CreateLinearTimeFrame",
            {.name = "CreateLinearTimeFrame",
             .description = "Synthesize a uniform linear TimeFrame clock from count, start_tick, and step_ticks",
             .category = "timeframe",
             .supports_undo = true,
             .supported_data_types = {"TimeFrame"},
             .parameter_schema = {}},
            annotateCreateLinearTimeFrameSchema);

    registerTypedCommand<CreateDerivedTimeFrame, CreateDerivedTimeFrameParams>(
            reg,
            "CreateDerivedTimeFrame",
            {.name = "CreateDerivedTimeFrame",
             .description = "Derive a TimeFrame clock by indexing a source TimeFrame with a digital interval or event series",
             .category = "timeframe",
             .supports_undo = true,
             .supported_data_types = {"DigitalIntervalSeries", "DigitalEventSeries", "TimeFrame"},
             .parameter_schema = {}},
            annotateCreateDerivedTimeFrameSchema);

    registerTypedCommand<CreateMaxValueTimeFrame, CreateMaxValueTimeFrameParams>(
            reg,
            "CreateMaxValueTimeFrame",
            {.name = "CreateMaxValueTimeFrame",
             .description = "Synthesize an identity TimeFrame clock spanning a container's maximum storage TimeFrameIndex",
             .category = "timeframe",
             .supports_undo = true,
             .supported_data_types = {"TimeFrame"},
             .parameter_schema = {}},
            annotateCreateMaxValueTimeFrameSchema);

    registerTypedCommand<RenameData, RenameDataParams>(
            reg,
            "RenameData",
            {.name = "RenameData",
             .description = "Rename a hosted container alias in O(1) while preserving ContainerEntity and element EntityIds",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "MediaData"},
             .parameter_schema = {}},
            annotateRenameDataSchema);

    registerTypedCommand<RenameTimeFrame, RenameTimeFrameParams>(
            reg,
            "RenameTimeFrame",
            {.name = "RenameTimeFrame",
             .description = "Rename a hosted TimeFrame clock alias in O(1) while preserving TimeFrameEntity and TimeEntity ownership",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"TimeFrame"},
             .parameter_schema = {}},
            annotateRenameTimeFrameSchema);

    registerTypedCommand<SetTimeFrame, SetTimeFrameParams>(
            reg,
            "SetTimeFrame",
            {.name = "SetTimeFrame",
             .description = "Rebind a hosted container to a target TimeFrame clock, bumping its container version",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "MediaData"},
             .parameter_schema = {}},
            annotateSetTimeFrameSchema);

    registerTypedCommand<DeleteData, DeleteDataParams>(
            reg,
            "DeleteData",
            {.name = "DeleteData",
             .description = "Delete a hosted container and tombstone its owned entities with full undo restoration",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData", "MediaData"},
             .parameter_schema = {}},
            annotateDeleteDataSchema);

    registerTypedCommand<MoveByEntityIds, MoveByEntityIdsParams>(
            reg,
            "MoveByEntityIds",
            {.name = "MoveByEntityIds",
             .description = "Move discrete entities by explicit EntityIds and/or GroupId between same-type containers",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "DigitalEventSeries"},
             .parameter_schema = {}},
            annotateMoveByEntityIdsSchema);

    registerTypedCommand<DeleteByEntityIds, DeleteByEntityIdsParams>(
            reg,
            "DeleteByEntityIds",
            {.name = "DeleteByEntityIds",
             .description = "Delete discrete entities by explicit EntityIds and/or GroupId with undo restoration",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "DigitalEventSeries", "DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateDeleteByEntityIdsSchema);

    registerTypedCommand<CloneData, CloneDataParams>(
            reg,
            "CloneData",
            {.name = "CloneData",
             .description = "Clone a hosted container into a new derived container with fresh EntityIds and 1:1 provenance",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "RaggedAnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData"},
             .parameter_schema = {}},
            annotateCloneDataSchema);

    registerTypedCommand<CopyByEntityIds, CopyByEntityIdsParams>(
            reg,
            "CopyByEntityIds",
            {.name = "CopyByEntityIds",
             .description = "Copy discrete entities by explicit EntityIds and/or GroupId into a same-type container with undo restoration",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "DigitalEventSeries", "DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateCopyByEntityIdsSchema);

    registerTypedCommand<SetImageSize, SetImageSizeParams>(
            reg,
            "SetImageSize",
            {.name = "SetImageSize",
             .description = "Set the metadata ImageSize of a spatial data object without rescaling coordinates",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData"},
             .parameter_schema = {}},
            annotateSetImageSizeSchema);

    registerTypedCommand<CreateData, CreateDataParams>(
            reg,
            "CreateData",
            {.name = "CreateData",
             .description = "Create a new empty hosted container in DataManager bound to a TimeFrame clock",
             .category = "identity",
             .supports_undo = true,
             .supported_data_types = {"PointData", "LineData", "MaskData", "AnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData"},
             .parameter_schema = {}},
            annotateCreateDataSchema);

    registerTypedCommand<SetDigitalEventAtTime, SetDigitalEventAtTimeParams>(
            reg,
            "SetDigitalEventAtTime",
            {.name = "SetDigitalEventAtTime",
             .description = "Insert or remove a single DigitalEventSeries event at a storage TimeFrameIndex",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"DigitalEventSeries"},
             .parameter_schema = {}},
            annotateSetDigitalEventAtTimeSchema);

    registerTypedCommand<ClearIntervalRange, ClearIntervalRangeParams>(
            reg,
            "ClearIntervalRange",
            {.name = "ClearIntervalRange",
             .description = "Clear interval coverage across an inclusive frame range in a disjoint DigitalIntervalSeries",
             .category = "data_mutation",
             .supports_undo = true,
             .supported_data_types = {"DigitalIntervalSeries"},
             .parameter_schema = {}},
            annotateClearIntervalRangeSchema);
}

}// namespace commands

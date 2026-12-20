/**
 * @file CommandUIHints.hpp
 * @brief ParameterSchema UI-hint annotators for core command parameter structs.
 */

#ifndef COMMAND_UI_HINTS_HPP
#define COMMAND_UI_HINTS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace commands {

inline void annotateMoveByTimeRangeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "source_key").tooltip =
            "Data key of the source object to move entities from";
    requireField(schema, "destination_key").tooltip =
            "Data key of the destination object to move entities to";
    requireField(schema, "start_frame").tooltip = "Start of the time range (inclusive)";
    requireField(schema, "end_frame").tooltip = "End of the time range (inclusive)";
}

inline void annotateCopyByTimeRangeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "source_key").tooltip =
            "Data key of the source object to copy entities from";
    requireField(schema, "destination_key").tooltip =
            "Data key of the destination object to copy entities to";
    requireField(schema, "start_frame").tooltip = "Start of the time range (inclusive)";
    requireField(schema, "end_frame").tooltip = "End of the time range (inclusive)";
}

inline void annotateClearLineDataAtTimeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip = "Data key of the LineData object to clear";
    requireField(schema, "time").tooltip =
            "Frame index to clear (supports ${current_frame} and ${mark_frame})";
}

inline void annotateAddIntervalSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "interval_key").tooltip =
            "Data key of the DigitalIntervalSeries to append to";
    requireField(schema, "start_frame").tooltip = "Start frame of the interval (inclusive)";
    requireField(schema, "end_frame").tooltip = "End frame of the interval (inclusive)";
    requireField(schema, "create_if_missing").tooltip =
            "Create the DigitalIntervalSeries if it does not exist";
}

inline void annotateForEachKeySchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "items").tooltip = "List of values to iterate over";
    requireField(schema, "variable").tooltip =
            "Template variable name bound to each item (e.g. \"key\")";

    auto & cmds = requireField(schema, "commands");
    cmds.tooltip = "Sub-commands executed once per item with ${variable} substitution";
    cmds.is_advanced = true;
}

inline void annotateSaveDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip = "Key of the data object in DataManager to save";
    requireField(schema, "format").tooltip =
            "Output format (e.g. \"csv\", \"capnproto\", \"opencv\")";
    requireField(schema, "path").tooltip = "Output file or directory path";

    auto & format_options = requireField(schema, "format_options");
    format_options.tooltip = "Format-specific options passed to the saver (optional)";
    format_options.is_advanced = true;

    auto & backup_existing = requireField(schema, "backup_existing");
    backup_existing.tooltip = "Move an existing target file to a backup before saving";
    backup_existing.is_advanced = true;

    auto & backup_suffix = requireField(schema, "backup_suffix");
    backup_suffix.tooltip = "Suffix appended to the previous target file when backing up";
    backup_suffix.is_advanced = true;
}

inline void annotateUpsampleTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "source_time_key").tooltip = "Existing TimeFrame key to upsample";
    requireField(schema, "output_time_key").tooltip =
            "New TimeFrame key to register with upsampled clock values";
    requireField(schema, "upsampling_factor").tooltip =
            "Integer upsampling factor (must be > 0; 4 produces 4 subdivisions per source interval)";

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Replace an existing output TimeFrame key if it already exists";
    overwrite.is_advanced = true;
}

inline void annotateLoadDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip = "Key (or prefix for batch loads) to store the loaded data under in DataManager";
    requireField(schema, "data_type").tooltip =
            "Data type to load (e.g. \"PointData\", \"LineData\", \"MaskData\", \"TimeFrame\")";
    requireField(schema, "filepath").tooltip = "Path to the input file or directory to load";
    requireField(schema, "format").tooltip = "Input format (e.g. \"csv\", \"binary\", \"filename\")";

    auto & format_options = requireField(schema, "format_options");
    format_options.tooltip = "Format-specific loader options (optional)";
    format_options.is_advanced = true;

    auto & time_key = requireField(schema, "time_key");
    time_key.tooltip = "Target TimeFrame key in DataManager (defaults to \"time\"; unused for TimeFrame)";
    time_key.is_advanced = true;

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Allow overwriting an existing TimeFrame key (defaults to true)";
    overwrite.is_advanced = true;
}

inline void annotateChangeImageSizeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip = "Key of the PointData, LineData, or MaskData object";
    requireField(schema, "width").tooltip = "Target image width in pixels (> 0)";
    requireField(schema, "height").tooltip = "Target image height in pixels (> 0)";

    auto & orig_w = requireField(schema, "original_width");
    orig_w.tooltip = "Optional source image width set prior to rescaling";
    orig_w.is_advanced = true;

    auto & orig_h = requireField(schema, "original_height");
    orig_h.tooltip = "Optional source image height set prior to rescaling";
    orig_h.is_advanced = true;
}

inline void annotateRenameDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & old_key = requireField(schema, "old_key");
    old_key.tooltip = "Existing DataManager key of the container to rename";
    old_key.semantic = SchemaFieldSemantic::ExistingDataKey;

    auto & new_key = requireField(schema, "new_key");
    new_key.tooltip = "New logical alias for the container (must not collide with an existing key)";
    new_key.semantic = SchemaFieldSemantic::TargetDataKey;
    new_key.related_field = "old_key";
    new_key.target_must_not_exist = true;
}

inline void annotateRenameTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & old_time_key = requireField(schema, "old_time_key");
    old_time_key.tooltip = "Existing TimeFrame clock key in DataManager to rename";
    old_time_key.semantic = SchemaFieldSemantic::ExistingTimeKey;

    auto & new_time_key = requireField(schema, "new_time_key");
    new_time_key.tooltip =
            "New logical alias for the TimeFrame clock (must not collide with an existing clock key)";
    new_time_key.semantic = SchemaFieldSemantic::NewTimeKey;
    new_time_key.related_field = "old_time_key";
}

inline void annotateSetTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & data_key = requireField(schema, "data_key");
    data_key.tooltip =
            "DataManager key of the container whose TimeFrame clock should be rebound";
    data_key.semantic = SchemaFieldSemantic::ExistingDataKey;

    auto & time_key = requireField(schema, "time_key");
    time_key.tooltip = "Target TimeFrame clock key in DataManager";
    time_key.semantic = SchemaFieldSemantic::ExistingTimeKey;
}

inline void annotateDeleteDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & data_key = requireField(schema, "data_key");
    data_key.tooltip = "DataManager key of the hosted container to delete";
    data_key.semantic = SchemaFieldSemantic::ExistingDataKey;
}

inline void annotateMoveByEntityIdsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & source_key = requireField(schema, "source_key");
    source_key.tooltip = "Data key of the source discrete container to move entities from";
    source_key.semantic = SchemaFieldSemantic::ExistingDataKey;
    source_key.allowed_data_types = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::DigitalEvent};

    auto & destination_key = requireField(schema, "destination_key");
    destination_key.tooltip = "Data key of the destination discrete container to move entities to";
    destination_key.semantic = SchemaFieldSemantic::ExistingDataKey;
    destination_key.allowed_data_types = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::DigitalEvent};
    destination_key.related_field = "source_key";
    destination_key.prefer_distinct_from_related = true;
    destination_key.cross_clock_flag_field = "convert_clock";

    auto & entity_ids = requireField(schema, "entity_ids");
    entity_ids.tooltip = "Optional explicit list of EntityIds to move";
    entity_ids.semantic = SchemaFieldSemantic::EntityIdList;
    entity_ids.related_field = "source_key";

    auto & group_id = requireField(schema, "group_id");
    group_id.tooltip = "Optional EntityGroupManager GroupId whose members should be moved";
    group_id.semantic = SchemaFieldSemantic::EntityGroupId;

    auto & convert_clock = requireField(schema, "convert_clock");
    convert_clock.tooltip =
            "Convert timestamps when source and destination containers belong to different TimeFrames";
    convert_clock.is_advanced = true;
}

inline void annotateDeleteByEntityIdsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & data_key = requireField(schema, "data_key");
    data_key.tooltip = "Data key of the discrete container to delete entities from";
    data_key.semantic = SchemaFieldSemantic::ExistingDataKey;
    data_key.allowed_data_types = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval};

    auto & entity_ids = requireField(schema, "entity_ids");
    entity_ids.tooltip = "Optional explicit list of EntityIds to delete";
    entity_ids.semantic = SchemaFieldSemantic::EntityIdList;
    entity_ids.related_field = "data_key";

    auto & group_id = requireField(schema, "group_id");
    group_id.tooltip = "Optional EntityGroupManager GroupId whose members should be deleted";
    group_id.semantic = SchemaFieldSemantic::EntityGroupId;
}

}// namespace commands

#endif// COMMAND_UI_HINTS_HPP

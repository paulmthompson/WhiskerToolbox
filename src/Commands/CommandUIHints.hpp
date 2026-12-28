/**
 * @file CommandUIHints.hpp
 * @brief ParameterSchema field constraint, tooltip, and grouping annotators for registered core commands
 *
 * Supplies `ParameterFieldDescriptor` metadata (tooltips, numeric range bounds, and advanced-field
 * grouping flags) to `CommandRegistry` during static command registration without coupling command
 * parameter structs to presentation dependencies.
 *
 * @note Owns declarative `ParameterSchema` annotations only; command execution and presentation
 *       consume the resulting `CommandInfo::parameter_schema` independently.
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

inline void annotateSetEventAtTimeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Data key of the disjoint DigitalIntervalSeries to update";
    requireField(schema, "time").tooltip =
            "Frame index at which to set or clear interval membership";
    requireField(schema, "event").tooltip =
            "True to mark frame as covered; false to split or clear interval coverage at time";
}

inline void annotateFlipEventAtTimeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Data key of the disjoint DigitalIntervalSeries to toggle";
    requireField(schema, "time").tooltip = "Frame index at which to toggle interval membership";
}

inline void annotateAdvanceFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "delta").tooltip =
            "Signed frame offset added to the current visualization TimePosition";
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

    auto & path = requireField(schema, "path");
    path.tooltip = "Output file or directory path";
    path.path_field_kind = PathFieldKind::SaveFilePath;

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

    auto & factor = requireField(schema, "upsampling_factor");
    factor.tooltip =
            "Integer upsampling factor (must be > 0; 4 produces 4 subdivisions per source interval)";
    factor.min_value = 1.0;

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Replace an existing output TimeFrame key if it already exists";
    overwrite.is_advanced = true;
}

inline void annotateDeclareTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "time_key").tooltip =
            "TimeFrame clock key to pre-declare as an empty placeholder if not already present";

    auto & reject = requireField(schema, "reject_if_populated");
    reject.tooltip =
            "Fail when time_key already exists with > 0 frames instead of leaving it untouched";
    reject.is_advanced = true;
}

inline void annotateCreateLinearTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "output_time_key").tooltip =
            "Target TimeFrame key to register with uniform linear ticks";

    auto & count = requireField(schema, "count");
    count.tooltip = "Total number of clock frames (> 0 and <= 10000000)";
    count.min_value = 1.0;
    count.max_value = 10000000.0;

    auto & start_tick = requireField(schema, "start_tick");
    start_tick.tooltip = "Initial ClockTicks timestamp at TimeFrameIndex(0) (defaults to 0)";
    start_tick.is_advanced = true;

    auto & step_ticks = requireField(schema, "step_ticks");
    step_ticks.tooltip = "Strictly positive ClockTicks step per sample (defaults to 1)";
    step_ticks.min_value = 1.0;
    step_ticks.is_advanced = true;

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Replace an existing TimeFrame at output_time_key (defaults to true)";
    overwrite.is_advanced = true;
}

inline void annotateCreateDerivedTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "output_time_key").tooltip =
            "Target TimeFrame key to register with derived ClockTicks";
    requireField(schema, "source_time_key").tooltip =
            "Source TimeFrame key whose ClockTicks are indexed by source_series_key";
    requireField(schema, "source_series_key").tooltip =
            "DataManager key of the DigitalIntervalSeries or DigitalEventSeries providing indices";

    auto & source_type = requireField(schema, "source_type");
    source_type.tooltip =
            "Series kind of source_series_key (\"interval\", \"interval_series\", \"event\", or \"event_series\")";
    source_type.allowed_values = {"interval", "interval_series", "event", "event_series"};

    auto & edge = requireField(schema, "edge");
    edge.tooltip =
            "Interval boundary to sample when source_type is an interval series (\"start\" or \"end\")";
    edge.allowed_values = {"start", "end"};
    edge.is_advanced = true;

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Replace an existing TimeFrame at output_time_key (defaults to true)";
    overwrite.is_advanced = true;
}

inline void annotateCreateMaxValueTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "output_time_key").tooltip =
            "Target TimeFrame key to register spanning [start_value .. max_index]";
    requireField(schema, "source_data_key").tooltip =
            "Hosted frame-indexed DataManager key whose storage TimeFrameIndex bounds define max_index";

    auto & start_value = requireField(schema, "start_value");
    start_value.tooltip =
            "Initial tick value at TimeFrameIndex(0), must be <= max storage index (defaults to 0)";
    start_value.is_advanced = true;

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Replace an existing TimeFrame at output_time_key (defaults to true)";
    overwrite.is_advanced = true;
}

inline void annotateLoadDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Key (or prefix for batch loads) to store the loaded data under in DataManager";
    requireField(schema, "data_type").tooltip =
            "Data type to load (e.g. \"PointData\", \"LineData\", \"MaskData\", \"TimeFrame\")";

    auto & filepath = requireField(schema, "filepath");
    filepath.tooltip = "Path to the input file or directory to load";
    filepath.path_field_kind = PathFieldKind::FilePath;

    requireField(schema, "format").tooltip =
            "Input format (e.g. \"csv\", \"binary\", \"filename\")";

    auto & format_options = requireField(schema, "format_options");
    format_options.tooltip = "Format-specific loader options (optional)";
    format_options.is_advanced = true;

    auto & time_key = requireField(schema, "time_key");
    time_key.tooltip =
            "Target TimeFrame key in DataManager (defaults to \"time\"; unused for TimeFrame)";
    time_key.is_advanced = true;

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip = "Allow overwriting an existing TimeFrame key (defaults to true)";
    overwrite.is_advanced = true;

    auto & tensor_key = requireField(schema, "tensor_key");
    tensor_key.tooltip =
            "Optional non-empty DataManager key override for a companion \"__tensor__\" batch output (defaults to data_key + \"_tensor\")";
    tensor_key.is_advanced = true;
    tensor_key.is_hidden = true;
}

inline void annotateChangeImageSizeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Key of the PointData, LineData, or MaskData object";

    auto & width = requireField(schema, "width");
    width.tooltip = "Target image width in pixels (> 0)";
    width.min_value = 1.0;

    auto & height = requireField(schema, "height");
    height.tooltip = "Target image height in pixels (> 0)";
    height.min_value = 1.0;

    auto & orig_w = requireField(schema, "original_width");
    orig_w.tooltip = "Optional source image width set prior to rescaling";
    orig_w.min_value = 1.0;
    orig_w.is_advanced = true;

    auto & orig_h = requireField(schema, "original_height");
    orig_h.tooltip = "Optional source image height set prior to rescaling";
    orig_h.min_value = 1.0;
    orig_h.is_advanced = true;
}

inline void annotateRenameDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "old_key").tooltip =
            "Existing DataManager key of the container to rename";
    requireField(schema, "new_key").tooltip =
            "New logical alias for the container (must not collide with an existing key)";
}

inline void annotateRenameTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "old_time_key").tooltip =
            "Existing TimeFrame clock key in DataManager to rename";
    requireField(schema, "new_time_key").tooltip =
            "New logical alias for the TimeFrame clock (must not collide with an existing clock key)";
}

inline void annotateSetTimeFrameSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "DataManager key of the container whose TimeFrame clock should be rebound";
    requireField(schema, "time_key").tooltip = "Target TimeFrame clock key in DataManager";
}

inline void annotateDeleteDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "DataManager key of the hosted container to delete";
}

inline void annotateMoveByEntityIdsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "source_key").tooltip =
            "Data key of the source discrete container to move entities from";
    requireField(schema, "destination_key").tooltip =
            "Data key of the destination discrete container to move entities to";
    requireField(schema, "entity_ids").tooltip = "Optional explicit list of EntityIds to move";
    requireField(schema, "group_id").tooltip =
            "Optional EntityGroupManager GroupId whose members should be moved";

    auto & convert_clock = requireField(schema, "convert_clock");
    convert_clock.tooltip =
            "Convert timestamps when source and destination containers belong to different TimeFrames";
    convert_clock.is_advanced = true;
}

inline void annotateDeleteByEntityIdsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Data key of the discrete container to delete entities from";
    requireField(schema, "entity_ids").tooltip = "Optional explicit list of EntityIds to delete";
    requireField(schema, "group_id").tooltip =
            "Optional EntityGroupManager GroupId whose members should be deleted";
}

inline void annotateCloneDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "source_key").tooltip =
            "Existing DataManager key of the container to clone";
    requireField(schema, "destination_key").tooltip =
            "Target DataManager key for the cloned derived container";

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip =
            "Replace an existing container at destination_key instead of failing on key collision";
    overwrite.is_advanced = true;
}

inline void annotateCopyByEntityIdsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "source_key").tooltip =
            "Data key of the source discrete container to copy entities from";
    requireField(schema, "destination_key").tooltip =
            "Data key of the destination discrete container to copy entities into";
    requireField(schema, "entity_ids").tooltip = "Optional explicit list of EntityIds to copy";
    requireField(schema, "group_id").tooltip =
            "Optional EntityGroupManager GroupId whose members should be copied";

    auto & convert_clock = requireField(schema, "convert_clock");
    convert_clock.tooltip =
            "Convert timestamps when source and destination containers belong to different TimeFrames";
    convert_clock.is_advanced = true;
}

inline void annotateSetImageSizeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Key of the PointData, LineData, or MaskData object whose ImageSize metadata is set";

    auto & image_size = requireField(schema, "image_size");
    image_size.tooltip = "Target positive image dimensions {width, height} (metadata only, no scaling)";
    if (image_size.nested_schema) {
        auto & w = requireField(*image_size.nested_schema, "width");
        w.tooltip = "Target image width in pixels (> 0)";
        w.min_value = 1.0;
        w.max_value = 4096.0;

        auto & h = requireField(*image_size.nested_schema, "height");
        h.tooltip = "Target image height in pixels (> 0)";
        h.min_value = 1.0;
        h.max_value = 4096.0;
    }
}

inline void annotateCreateDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Target DataManager key for the newly created empty container";
    requireField(schema, "data_type").tooltip =
            "Container type to create (Points, Line, Mask, Analog, DigitalEvent, DigitalInterval, Tensor)";
    requireField(schema, "time_key").tooltip =
            "Hosted TimeFrame clock key to bind to the new container";

    auto & image_size = requireField(schema, "image_size");
    image_size.tooltip =
            "Optional initial positive ImageSize {width, height} applied to Points, Line, or Mask containers";
    image_size.is_advanced = true;
    if (image_size.nested_schema) {
        auto & w = requireField(*image_size.nested_schema, "width");
        w.tooltip = "Initial image width in pixels (> 0)";
        w.min_value = 1.0;
        w.max_value = 4096.0;

        auto & h = requireField(*image_size.nested_schema, "height");
        h.tooltip = "Initial image height in pixels (> 0)";
        h.min_value = 1.0;
        h.max_value = 4096.0;
    }

    auto & overwrite = requireField(schema, "overwrite");
    overwrite.tooltip =
            "Replace an existing container at data_key instead of failing on key collision";
    overwrite.is_advanced = true;
}

inline void annotateSetDigitalEventAtTimeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "data_key").tooltip =
            "Data key of the DigitalEventSeries to modify";

    auto & time = requireField(schema, "time");
    time.tooltip = "Storage TimeFrameIndex on data_key's TimeFrame";
    time.min_value = 0.0;

    requireField(schema, "present").tooltip =
            "True to add an event at time; false to remove any event at time";
}

inline void annotateClearIntervalRangeSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "interval_key").tooltip =
            "Data key of the disjoint DigitalIntervalSeries to carve";

    auto & start = requireField(schema, "start_frame");
    start.tooltip = "Inclusive start frame in interval_key's TimeFrame";
    start.min_value = 0.0;

    auto & end = requireField(schema, "end_frame");
    end.tooltip = "Inclusive end frame in interval_key's TimeFrame";
    end.min_value = 0.0;
}

}// namespace commands

#endif// COMMAND_UI_HINTS_HPP

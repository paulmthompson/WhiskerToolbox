/**
 * @file BuiltInPresets.cpp
 * @brief Implementation of built-in `TensorDesign` column preset schemas and `ColumnSpec` lowering
 */
#include "BuiltInPresets.hpp"

#include "DataManager/DataManager.hpp"
#include "Points/Point_Data.hpp"

#include <rfl/json.hpp>

#include <cmath>
#include <string>
#include <utility>

namespace Neuralyzer::TensorDesign {

namespace {

using Transforms::V2::Examples::PipelineDescriptor;
using Transforms::V2::Examples::PipelineStepDescriptor;
using Transforms::V2::Examples::RangeReductionStepDescriptor;

[[nodiscard]] ParameterSchema outputSourceSchema(std::string params_type_name) {
    ParameterSchema schema;
    schema.params_type_name = std::move(params_type_name);
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "output_name",
            .type_name = "std::string",
            .raw_type_name = "std::string",
            .display_name = "Output Name",
            .tooltip = "Name of the generated tensor column."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "source_key",
            .type_name = "data_key",
            .raw_type_name = "std::string",
            .display_name = "Source Key",
            .tooltip = "DataManager container key queried for each row."});
    return schema;
}

[[nodiscard]] ParameterSchema pointXySchema() {
    ParameterSchema schema;
    schema.params_type_name = "PointXyPresetArgs";
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "source_key",
            .type_name = "data_key",
            .raw_type_name = "std::string",
            .display_name = "Source Key",
            .tooltip = "PointData key to expand into x and y columns."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "name_prefix",
            .type_name = "std::string",
            .raw_type_name = "std::string",
            .display_name = "Name Prefix",
            .tooltip = "Prefix for generated x and y column names.",
            .is_optional = true});
    return schema;
}

[[nodiscard]] ParameterSchema multiPointXySchema() {
    ParameterSchema schema;
    schema.params_type_name = "MultiPointXyPresetArgs";
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "source_keys",
            .type_name = "std::vector<std::string>",
            .raw_type_name = "std::vector<std::string>",
            .display_name = "Source Keys",
            .tooltip = "PointData keys to expand into x and y columns.",
            .is_vector = true,
            .vector_element_type = "std::string",
            .dynamic_combo = true});
    return schema;
}

[[nodiscard]] ParameterSchema trialRelativeEventCountSchema() {
    auto schema = outputSourceSchema("TrialRelativeEventCountAggregatorArgs");
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "window_start",
            .type_name = "double",
            .raw_type_name = "double",
            .display_name = "Window Start",
            .tooltip = "Signed ClockTicks offset relative to interval start for the window lower bound."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "window_end",
            .type_name = "double",
            .raw_type_name = "double",
            .display_name = "Window End",
            .tooltip = "Signed ClockTicks offset relative to interval start for the window upper bound."});
    return schema;
}

[[nodiscard]] rfl::Generic mustParseGenericParams(std::string const & json_obj) {
    return rfl::json::read<rfl::Generic>(json_obj).value();
}

[[nodiscard]] PipelineStepDescriptor makeStepDesc(
        std::string step_id,
        std::string transform_name,
        std::string const & params_json) {
    return PipelineStepDescriptor{
            .step_id = std::move(step_id),
            .transform_name = std::move(transform_name),
            .parameters = mustParseGenericParams(params_json)};
}

[[nodiscard]] PipelineDescriptor makeOnsetWindowPipeline(
        std::int64_t const anchor_offset,
        std::int64_t const pre,
        std::int64_t const post) {
    PipelineDescriptor desc;
    desc.steps.push_back(makeStepDesc(
            "onset_tick",
            "IntervalToTick",
            R"({"anchor":"Start","offset":)" + std::to_string(anchor_offset) + "}"));
    desc.steps.push_back(makeStepDesc(
            "onset_window",
            "TickToInterval",
            R"({"pre":)" + std::to_string(pre) + R"(,"post":)" + std::to_string(post) + "}"));
    return desc;
}

[[nodiscard]] PipelineDescriptor makeReductionOnlyPipeline(std::string reduction_name) {
    PipelineDescriptor desc;
    desc.range_reduction =
            RangeReductionStepDescriptor{.reduction_name = std::move(reduction_name)};
    return desc;
}

[[nodiscard]] std::optional<std::vector<ColumnSpec>> makeIntervalReductionColumn(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id,
        std::string reduction_name) {
    if (args.output_name.empty() || args.source_key.empty()) {
        return std::nullopt;
    }
    ColumnSpec col{
            .name = args.output_name,
            .source_key = args.source_key,
            .pipeline = makeReductionOnlyPipeline(std::move(reduction_name))};
    if (row_modifier_id == "window_around_interval_start") {
        if (args.pre < 0 || args.post < 0) {
            return std::nullopt;
        }
        col.window_pipeline = makeOnsetWindowPipeline(0, args.pre, args.post);
    } else if (!row_modifier_id.empty()) {
        return std::nullopt;
    }
    return std::vector<ColumnSpec>{std::move(col)};
}

[[nodiscard]] std::optional<std::vector<ColumnSpec>> makePointXyColumns(
        std::string const & source_key,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & prefix,
        std::string_view const row_modifier_id) {
    if (source_key.empty() || prefix.empty()) {
        return std::nullopt;
    }
    if (!row_modifier_id.empty() && row_modifier_id != "interval_start") {
        return std::nullopt;
    }
    auto make_coord_col = [&](bool const is_x) {
        char const * const suffix = is_x ? "_x" : "_y";
        char const * const step_id = is_x ? "x" : "y";
        char const * const coord = is_x ? "X" : "Y";
        ColumnSpec col{.name = prefix + suffix, .source_key = source_key};
        if (row_modifier_id == "interval_start") {
            col.window_pipeline = makeOnsetWindowPipeline(0, 0, 0);
            col.pipeline.steps.push_back(makeStepDesc(
                    step_id,
                    "PointCoordinate",
                    std::string{R"({"coordinate":")"} + coord + R"("})"));
            col.pipeline.range_reduction =
                    RangeReductionStepDescriptor{.reduction_name = "FirstValue"};
        } else {
            col.pipeline.steps.push_back(makeStepDesc(
                    step_id,
                    "PointCoordinateReduction",
                    std::string{R"({"coordinate":")"} + coord + R"(","reduction":"First"})"));
        }
        return col;
    };
    return std::vector<ColumnSpec>{make_coord_col(true), make_coord_col(false)};
}

}// namespace

// --- MeanValueAggregator ---
std::string MeanValueAggregator::id() const { return "mean_value"; }
std::string MeanValueAggregator::display_name() const { return "Mean Value"; }
std::string MeanValueAggregator::description() const {
    return "Calculate the mean of an analog signal over the row interval.";
}
ParameterSchema MeanValueAggregator::parameters() const {
    return outputSourceSchema("MeanValueArgs");
}
std::optional<std::vector<ColumnSpec>> MeanValueAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    return makeIntervalReductionColumn(args, row_modifier_id, "MeanValue");
}

// --- EventCountAggregator ---
std::string EventCountAggregator::id() const { return "event_count"; }
std::string EventCountAggregator::display_name() const { return "Event Count"; }
std::string EventCountAggregator::description() const {
    return "Count the total number of events within the row interval.";
}
ParameterSchema EventCountAggregator::parameters() const {
    return outputSourceSchema("EventCountArgs");
}
std::optional<std::vector<ColumnSpec>> EventCountAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    return makeIntervalReductionColumn(args, row_modifier_id, "EventCount");
}

// --- EventPresenceAggregator ---
std::string EventPresenceAggregator::id() const { return "event_presence"; }
std::string EventPresenceAggregator::display_name() const { return "Event Presence"; }
std::string EventPresenceAggregator::description() const {
    return "Report whether any event is present within the row interval.";
}
ParameterSchema EventPresenceAggregator::parameters() const {
    return outputSourceSchema("EventPresenceArgs");
}
std::optional<std::vector<ColumnSpec>> EventPresenceAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    return makeIntervalReductionColumn(args, row_modifier_id, "EventPresence");
}

// --- AnalogSampleAggregator ---
std::string AnalogSampleAggregator::id() const { return "analog_sample"; }
std::string AnalogSampleAggregator::display_name() const { return "Analog Sample"; }
std::string AnalogSampleAggregator::description() const {
    return "Sample an analog signal at the row timestamp or interval start.";
}
ParameterSchema AnalogSampleAggregator::parameters() const {
    return outputSourceSchema("AnalogSampleArgs");
}
std::optional<std::vector<ColumnSpec>> AnalogSampleAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    if (args.output_name.empty() || args.source_key.empty()) {
        return std::nullopt;
    }
    if (row_modifier_id.empty()) {
        return std::vector<ColumnSpec>{
                ColumnSpec{.name = args.output_name, .source_key = args.source_key}};
    }
    if (row_modifier_id == "interval_start") {
        return std::vector<ColumnSpec>{ColumnSpec{
                .name = args.output_name,
                .source_key = args.source_key,
                .window_pipeline = makeOnsetWindowPipeline(0, 0, 0),
                .pipeline = makeReductionOnlyPipeline("FirstValue")}};
    }
    return std::nullopt;
}

// --- PointXyAggregator ---
std::string PointXyAggregator::id() const { return "point_xy"; }
std::string PointXyAggregator::display_name() const { return "Point XY"; }
std::string PointXyAggregator::description() const {
    return "Expand a PointData keypoint into x and y columns at the row timestamp or interval start.";
}
ParameterSchema PointXyAggregator::parameters() const { return pointXySchema(); }
std::optional<std::vector<ColumnSpec>> PointXyAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    std::string const prefix = args.name_prefix.empty() ? args.source_key : args.name_prefix;
    return makePointXyColumns(args.source_key, prefix, row_modifier_id);
}

// --- MultiPointXyAggregator ---
std::string MultiPointXyAggregator::id() const { return "multi_point_xy"; }
std::string MultiPointXyAggregator::display_name() const { return "Multi-Point XY"; }
std::string MultiPointXyAggregator::description() const {
    return "Expand multiple PointData keypoints into x and y columns at the row timestamp or interval start.";
}
ParameterSchema MultiPointXyAggregator::parameters() const { return multiPointXySchema(); }
std::optional<std::vector<ColumnSpec>> MultiPointXyAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    if (args.source_keys.empty()) {
        return std::nullopt;
    }
    std::vector<ColumnSpec> out;
    out.reserve(args.source_keys.size() * 2U);
    for (auto const & key: args.source_keys) {
        auto xy = makePointXyColumns(key, key, row_modifier_id);
        if (!xy.has_value()) {
            return std::nullopt;
        }
        out.insert(out.end(), xy->begin(), xy->end());
    }
    return out;
}
std::vector<std::string> MultiPointXyAggregator::getDynamicOptions(
        std::string const & field_name,
        DataManager const * const data_manager) const {
    if (field_name == "source_keys" && data_manager != nullptr) {
        return data_manager->getKeys<PointData>();
    }
    return {};
}

// --- TrialRelativeEventCountAggregator ---
std::string TrialRelativeEventCountAggregator::id() const { return "trial_relative_event_count"; }
std::string TrialRelativeEventCountAggregator::display_name() const {
    return "Trial Relative Event Count";
}
std::string TrialRelativeEventCountAggregator::description() const {
    return "Count events in a signed [window_start, window_end] ClockTicks window relative to interval start.";
}
ParameterSchema TrialRelativeEventCountAggregator::parameters() const {
    return trialRelativeEventCountSchema();
}
std::optional<std::vector<ColumnSpec>> TrialRelativeEventCountAggregator::expand(
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    constexpr double kMaxAbsWindowTicks = 1e15;
    if (args.output_name.empty() || args.source_key.empty() ||
        !std::isfinite(args.window_start) || !std::isfinite(args.window_end) ||
        std::abs(args.window_start) > kMaxAbsWindowTicks ||
        std::abs(args.window_end) > kMaxAbsWindowTicks ||
        args.window_end < args.window_start ||
        (!row_modifier_id.empty() && row_modifier_id != "bind_interval_start")) {
        return std::nullopt;
    }
    auto const w0 = static_cast<std::int64_t>(std::llround(args.window_start));
    auto const w1 = static_cast<std::int64_t>(std::llround(args.window_end));
    if (w1 < w0) {
        return std::nullopt;
    }
    return std::vector<ColumnSpec>{ColumnSpec{
            .name = args.output_name,
            .source_key = args.source_key,
            .window_pipeline = makeOnsetWindowPipeline(w0, 0, w1 - w0),
            .pipeline = makeReductionOnlyPipeline("EventCount")}};
}

}// namespace Neuralyzer::TensorDesign

/**
 * @file DesignPresetRegistry.cpp
 * @brief Built-in `TensorDesign` full-table preset registry implementation
 */

#include "DesignPresetRegistry.hpp"

#include "ColumnRecipePresetRegistry.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace Neuralyzer::TensorDesign {

namespace {

[[nodiscard]] ParameterSchema whiskerContactFeatureTableSchema() {
    ParameterSchema schema;
    schema.params_type_name = "WhiskerContactFeatureTablePresetArgs";
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "row_source_key",
            .type_name = "data_key",
            .raw_type_name = "std::string",
            .display_name = "Row Source Key",
            .tooltip = "DigitalIntervalSeries key defining one table row per contact interval."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "curvature_source_key",
            .type_name = "data_key",
            .raw_type_name = "std::string",
            .display_name = "Curvature Source Key",
            .tooltip = "Analog-like source reduced with MeanValue over each contact interval."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "spike_source_key",
            .type_name = "data_key",
            .raw_type_name = "std::string",
            .display_name = "Spike Source Key",
            .tooltip = "DigitalEventSeries source counted over each contact interval and around contact onset."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "angle_source_key",
            .type_name = "data_key",
            .raw_type_name = "std::string",
            .display_name = "Angle Source Key",
            .tooltip = "Analog-like source sampled at contact onset."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "keypoint_source_keys",
            .type_name = "std::vector<std::string>",
            .raw_type_name = "std::vector<std::string>",
            .display_name = "Keypoint Source Keys",
            .tooltip = "Optional PointData keys sampled at contact onset and expanded into x/y columns."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "onset_pre",
            .type_name = "int",
            .raw_type_name = "int64_t",
            .display_name = "Onset Pre",
            .tooltip = "Clock ticks before contact onset for the spike-presence window."});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "onset_post",
            .type_name = "int",
            .raw_type_name = "int64_t",
            .display_name = "Onset Post",
            .tooltip = "Clock ticks after contact onset for the spike-presence window."});
    return schema;
}

[[nodiscard]] std::optional<DesignSpec> expandWhiskerContactToDesignSpec(
        DesignPresetArgs const & args) {
    if (args.row_source_key.empty() || args.curvature_source_key.empty() ||
        args.spike_source_key.empty() || args.angle_source_key.empty() ||
        args.onset_pre < 0 || args.onset_post < 0) {
        return std::nullopt;
    }

    DesignSpec spec;
    spec.row_source = RowSourceSpec{
            .kind = RowSourceKind::DataContainer,
            .data_key = args.row_source_key};

    auto append_preset = [&](std::string_view const preset_id,
                             ColumnRecipePresetArgs const & col_args,
                             std::string_view const mod_id = {}) -> bool {
        auto cols = expandPresetToColumnSpecs(preset_id, col_args, mod_id);
        if (!cols.has_value()) {
            return false;
        }
        spec.columns.insert(spec.columns.end(), cols->begin(), cols->end());
        return true;
    };

    if (!append_preset(
                "mean_value",
                ColumnRecipePresetArgs{
                        .output_name = "mean_curvature",
                        .source_key = args.curvature_source_key})) {
        return std::nullopt;
    }
    if (!append_preset(
                "event_count",
                ColumnRecipePresetArgs{
                        .output_name = "spike_count",
                        .source_key = args.spike_source_key})) {
        return std::nullopt;
    }
    if (!append_preset(
                "event_presence",
                ColumnRecipePresetArgs{
                        .output_name = "spike_presence_at_onset",
                        .source_key = args.spike_source_key,
                        .pre = args.onset_pre,
                        .post = args.onset_post},
                "window_around_interval_start")) {
        return std::nullopt;
    }
    if (!append_preset(
                "analog_sample",
                ColumnRecipePresetArgs{
                        .output_name = "angle_at_onset",
                        .source_key = args.angle_source_key},
                "interval_start")) {
        return std::nullopt;
    }
    for (auto const & kp_key: args.keypoint_source_keys) {
        if (kp_key.empty() ||
            !append_preset(
                    "point_xy",
                    ColumnRecipePresetArgs{.source_key = kp_key, .name_prefix = kp_key},
                    "interval_start")) {
            return std::nullopt;
        }
    }
    return spec;
}

[[nodiscard]] DesignPresetDescriptor whiskerContactFeatureTableDescriptor() {
    return DesignPresetDescriptor{
            .id = "whisker_contact_feature_table",
            .display_name = "Whisker contact feature table",
            .description = "Create a contact-interval feature table with curvature, spike count, onset spike presence, angle at onset, and optional keypoint x/y columns.",
            .parameters = whiskerContactFeatureTableSchema(),
            .source = DesignPresetSource::BuiltIn,
            .expand = expandWhiskerContactToDesignSpec};
}

}// namespace

bool DesignPresetRegistry::registerPreset(DesignPresetDescriptor descriptor) {
    auto const duplicate = std::ranges::any_of(
            _descriptors,
            [&descriptor](DesignPresetDescriptor const & existing) {
                return existing.id == descriptor.id;
            });
    if (duplicate) {
        return false;
    }
    _descriptors.push_back(std::move(descriptor));
    return true;
}

DesignPresetDescriptor const * DesignPresetRegistry::find(std::string const & id) const {
    auto const iter = std::ranges::find_if(
            _descriptors,
            [&id](DesignPresetDescriptor const & descriptor) {
                return descriptor.id == id;
            });
    if (iter == _descriptors.end()) {
        return nullptr;
    }
    return &(*iter);
}

std::optional<DesignSpec> DesignPresetRegistry::expandToDesignSpec(
        std::string const & id,
        DesignPresetArgs const & args) const {
    auto const * descriptor = find(id);
    if (descriptor == nullptr || !descriptor->expand) {
        return std::nullopt;
    }
    return descriptor->expand(args);
}

std::optional<DesignSpec> DesignPresetRegistry::expandJsonToDesignSpec(
        std::string const & id,
        nlohmann::json const & parameters) const {
    auto const args = parseDesignPresetArgs(parameters);
    if (!args.has_value()) {
        return std::nullopt;
    }
    return expandToDesignSpec(id, *args);
}

std::vector<DesignPresetDescriptor const *> DesignPresetRegistry::descriptors() const {
    std::vector<DesignPresetDescriptor const *> result;
    result.reserve(_descriptors.size());
    for (auto const & descriptor: _descriptors) {
        result.push_back(&descriptor);
    }
    return result;
}

DesignPresetRegistry createBuiltInDesignPresetRegistry() {
    DesignPresetRegistry registry;
    static_cast<void>(registry.registerPreset(whiskerContactFeatureTableDescriptor()));
    return registry;
}

std::optional<DesignPresetArgs> parseDesignPresetArgs(nlohmann::json const & parameters) {
    if (!parameters.is_object()) {
        return std::nullopt;
    }

    DesignPresetArgs args;
    auto read_string = [&](char const * const key, std::string & out) -> bool {
        if (!parameters.contains(key)) {
            return true;
        }
        if (!parameters[key].is_string()) {
            return false;
        }
        out = parameters[key].get<std::string>();
        return true;
    };
    auto read_int64 = [&](char const * const key, std::int64_t & out) -> bool {
        if (!parameters.contains(key)) {
            return true;
        }
        auto const & val = parameters[key];
        if (val.is_number_unsigned()) {
            auto const u = val.get<std::uint64_t>();
            if (u > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                return false;
            }
            out = static_cast<std::int64_t>(u);
            return true;
        }
        if (val.is_number_integer()) {
            out = val.get<std::int64_t>();
            return true;
        }
        return false;
    };

    if (parameters.contains("row_source_key")) {
        if (!read_string("row_source_key", args.row_source_key)) {
            return std::nullopt;
        }
    } else if (!read_string("row_source", args.row_source_key)) {
        return std::nullopt;
    }
    if (!read_string("curvature_source_key", args.curvature_source_key) ||
        !read_string("spike_source_key", args.spike_source_key) ||
        !read_string("angle_source_key", args.angle_source_key) ||
        !read_int64("onset_pre", args.onset_pre) ||
        !read_int64("onset_post", args.onset_post)) {
        return std::nullopt;
    }

    if (parameters.contains("keypoint_source_keys")) {
        if (!parameters["keypoint_source_keys"].is_array()) {
            return std::nullopt;
        }
        for (auto const & source_key: parameters["keypoint_source_keys"]) {
            if (!source_key.is_string()) {
                return std::nullopt;
            }
            args.keypoint_source_keys.push_back(source_key.get<std::string>());
        }
    }

    return args;
}

}// namespace Neuralyzer::TensorDesign

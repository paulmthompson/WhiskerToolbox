/**
 * @file ColumnRecipePresetRegistry.cpp
 * @brief Built-in `TensorDesign` column preset registry implementation
 */

#include "ColumnRecipePresetRegistry.hpp"
#include "Presets/BuiltInPresets.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace Neuralyzer::TensorDesign {

namespace {

[[nodiscard]] bool tryReadStringField(
        nlohmann::json const & obj,
        char const * const key,
        std::string & out) {
    if (!obj.contains(key)) {
        return true;
    }
    auto const & val = obj[key];
    if (!val.is_string()) {
        return false;
    }
    out = val.get<std::string>();
    return true;
}

[[nodiscard]] bool tryReadInt64Field(
        nlohmann::json const & obj,
        char const * const key,
        std::int64_t & out) {
    if (!obj.contains(key)) {
        return true;
    }
    auto const & val = obj[key];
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
}

[[nodiscard]] bool tryReadDoubleField(
        nlohmann::json const & obj,
        char const * const key,
        double & out) {
    if (!obj.contains(key)) {
        return true;
    }
    auto const & val = obj[key];
    if (!val.is_number()) {
        return false;
    }
    out = val.get<double>();
    return true;
}

}// namespace

bool ColumnRecipePresetRegistry::registerPreset(std::unique_ptr<IColumnAggregator> aggregator) {
    if (!aggregator) {
        return false;
    }
    auto const duplicate = std::ranges::any_of(
            _aggregators,
            [&aggregator](std::unique_ptr<IColumnAggregator> const & existing) {
                return existing->id() == aggregator->id();
            });
    if (duplicate) {
        return false;
    }
    _aggregators.push_back(std::move(aggregator));
    return true;
}

IColumnAggregator const * ColumnRecipePresetRegistry::find(std::string_view const id) const {
    auto const iter = std::ranges::find_if(
            _aggregators,
            [id](std::unique_ptr<IColumnAggregator> const & descriptor) {
                return descriptor->id() == id;
            });
    if (iter == _aggregators.end()) {
        return nullptr;
    }
    return iter->get();
}

std::optional<std::vector<ColumnSpec>> ColumnRecipePresetRegistry::expand(
        std::string_view const id,
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) const {
    auto const * descriptor = find(id);
    if (descriptor == nullptr) {
        return std::nullopt;
    }
    return descriptor->expand(args, row_modifier_id);
}

std::optional<std::vector<ColumnSpec>> ColumnRecipePresetRegistry::expandJson(
        std::string_view const id,
        nlohmann::json const & parameters,
        std::string_view const row_modifier_id) const {
    auto const args = parseColumnRecipePresetArgs(parameters);
    if (!args.has_value()) {
        return std::nullopt;
    }
    return expand(id, *args, row_modifier_id);
}

std::vector<IColumnAggregator const *> ColumnRecipePresetRegistry::descriptors() const {
    std::vector<IColumnAggregator const *> result;
    result.reserve(_aggregators.size());
    for (auto const & descriptor: _aggregators) {
        result.push_back(descriptor.get());
    }
    return result;
}

ColumnRecipePresetRegistry createBuiltInColumnRecipePresetRegistry() {
    ColumnRecipePresetRegistry registry;
    registry.registerPreset(std::make_unique<MeanValueAggregator>());
    registry.registerPreset(std::make_unique<EventCountAggregator>());
    registry.registerPreset(std::make_unique<EventPresenceAggregator>());
    registry.registerPreset(std::make_unique<AnalogSampleAggregator>());
    registry.registerPreset(std::make_unique<PointXyAggregator>());
    registry.registerPreset(std::make_unique<MultiPointXyAggregator>());
    registry.registerPreset(std::make_unique<TrialRelativeEventCountAggregator>());
    return registry;
}

std::optional<ColumnRecipePresetArgs> parseColumnRecipePresetArgs(nlohmann::json const & parameters) {
    if (!parameters.is_object()) {
        return std::nullopt;
    }

    ColumnRecipePresetArgs args;
    if (parameters.contains("output_name")) {
        if (!tryReadStringField(parameters, "output_name", args.output_name)) {
            return std::nullopt;
        }
    } else if (!tryReadStringField(parameters, "name", args.output_name)) {
        return std::nullopt;
    }
    if (!tryReadStringField(parameters, "source_key", args.source_key) ||
        !tryReadStringField(parameters, "name_prefix", args.name_prefix) ||
        !tryReadInt64Field(parameters, "pre", args.pre) ||
        !tryReadInt64Field(parameters, "post", args.post) ||
        !tryReadDoubleField(parameters, "window_start", args.window_start) ||
        !tryReadDoubleField(parameters, "window_end", args.window_end)) {
        return std::nullopt;
    }

    if (parameters.contains("source_keys")) {
        if (!parameters["source_keys"].is_array()) {
            return std::nullopt;
        }
        for (auto const & source_key: parameters["source_keys"]) {
            if (!source_key.is_string()) {
                return std::nullopt;
            }
            args.source_keys.push_back(source_key.get<std::string>());
        }
    }

    return args;
}

std::optional<std::vector<ColumnSpec>> expandPresetToColumnSpecs(
        std::string_view const preset_id,
        ColumnRecipePresetArgs const & args,
        std::string_view const row_modifier_id) {
    return createBuiltInColumnRecipePresetRegistry().expand(preset_id, args, row_modifier_id);
}

std::optional<std::vector<ColumnSpec>> expandPresetJsonToColumnSpecs(
        std::string_view const preset_id,
        nlohmann::json const & parameters,
        std::string_view const row_modifier_id) {
    return createBuiltInColumnRecipePresetRegistry().expandJson(
            preset_id, parameters, row_modifier_id);
}

}// namespace Neuralyzer::TensorDesign

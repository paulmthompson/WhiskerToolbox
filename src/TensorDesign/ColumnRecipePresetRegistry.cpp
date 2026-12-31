/**
 * @file ColumnRecipePresetRegistry.cpp
 * @brief Built-in `TensorDesign` column preset registry implementation
 */

#include "ColumnRecipePresetRegistry.hpp"
#include "Presets/BuiltInPresets.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace Neuralyzer::TensorDesign {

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
    args.output_name = parameters.value("output_name", parameters.value("name", std::string{}));
    args.source_key = parameters.value("source_key", std::string{});
    args.name_prefix = parameters.value("name_prefix", std::string{});
    args.pre = parameters.value("pre", int64_t{0});
    args.post = parameters.value("post", int64_t{0});
    args.window_start = parameters.value("window_start", 0.0);
    args.window_end = parameters.value("window_end", 0.0);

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

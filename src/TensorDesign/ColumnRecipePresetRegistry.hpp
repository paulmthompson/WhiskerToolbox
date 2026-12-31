/**
 * @file ColumnRecipePresetRegistry.hpp
 * @brief Catalog and lowering helpers for reusable `TensorDesign` column presets
 *
 * Maps parameterized column authoring templates (such as interval mean, event count, onset analog
 * sample, and 2D keypoint expansion) together with optional onset/window row alignment modifiers
 * directly into typed `ColumnSpec` pipeline descriptors.
 *
 * @note Owns pure preset metadata and `ColumnSpec` lowering; runtime pipeline compilation and
 *       workspace evaluation live in `CompiledTensorDesignPlan` and `TensorDesignBuilder`.
 */
#ifndef COLUMN_RECIPE_PRESET_REGISTRY_HPP
#define COLUMN_RECIPE_PRESET_REGISTRY_HPP

#include "ParameterSchema/ParameterSchema.hpp"
#include "Presets/PresetInterfaces.hpp"
#include "TensorDesignSpec.hpp"

#include <nlohmann/json_fwd.hpp>

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace Neuralyzer::TensorDesign {

class ColumnRecipePresetRegistry {
public:
    bool registerPreset(std::unique_ptr<IColumnAggregator> aggregator);

    [[nodiscard]] IColumnAggregator const * find(std::string_view id) const;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            std::string_view id,
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id = {}) const;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expandJson(
            std::string_view id,
            nlohmann::json const & parameters,
            std::string_view row_modifier_id = {}) const;
    [[nodiscard]] std::vector<IColumnAggregator const *> descriptors() const;

private:
    std::vector<std::unique_ptr<IColumnAggregator>> _aggregators;
};

[[nodiscard]] ColumnRecipePresetRegistry createBuiltInColumnRecipePresetRegistry();

[[nodiscard]] std::optional<ColumnRecipePresetArgs> parseColumnRecipePresetArgs(
        nlohmann::json const & parameters);

/**
 * @brief Lower a built-in column preset (with optional @p row_modifier_id) directly into
 *        declarative `ColumnSpec` entries.
 */
[[nodiscard]] std::optional<std::vector<ColumnSpec>> expandPresetToColumnSpecs(
        std::string_view preset_id,
        ColumnRecipePresetArgs const & args,
        std::string_view row_modifier_id = {});

/**
 * @brief Parse @p parameters and lower @p preset_id (with optional @p row_modifier_id) into `ColumnSpec` entries.
 */
[[nodiscard]] std::optional<std::vector<ColumnSpec>> expandPresetJsonToColumnSpecs(
        std::string_view preset_id,
        nlohmann::json const & parameters,
        std::string_view row_modifier_id = {});

}// namespace Neuralyzer::TensorDesign

#endif// COLUMN_RECIPE_PRESET_REGISTRY_HPP

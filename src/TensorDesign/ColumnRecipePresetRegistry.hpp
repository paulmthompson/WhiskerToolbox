/**
 * @file ColumnRecipePresetRegistry.hpp
 * @brief Catalogs and lowering helpers for reusable `TensorDesign` column-recipe presets
 *
 * Maps high-level parameterized column authoring templates (such as interval mean, event count,
 * onset analog sample, and 2D keypoint expansion) together with optional row-window modifiers into
 * concrete `ColumnSpec` pipeline descriptors (and legacy `ColumnRecipe` expansions).
 *
 * @note Owns pure preset metadata and specification lowering; runtime pipeline compilation and
 *       workspace evaluation live in `CompiledTensorDesignPlan` and `TensorDesignBuilder`.
 */
#ifndef COLUMN_RECIPE_PRESET_REGISTRY_HPP
#define COLUMN_RECIPE_PRESET_REGISTRY_HPP

#include "ParameterSchema/ParameterSchema.hpp"
#include "Presets/PresetInterfaces.hpp"
#include "TensorDesignSpec.hpp"
#include "TransformsV2/core/TensorColumnBuilders.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Neuralyzer::TensorDesign {

class ColumnRecipePresetRegistry {
public:
    bool registerPreset(std::unique_ptr<IColumnAggregator> aggregator);

    [[nodiscard]] IColumnAggregator const * find(std::string const & id) const;
    [[nodiscard]] std::optional<ColumnAggregatorExpansion> expand(
            std::string const & id,
            ColumnRecipePresetArgs const & args) const;
    [[nodiscard]] std::optional<ColumnAggregatorExpansion> expandJson(
            std::string const & id,
            nlohmann::json const & parameters) const;
    [[nodiscard]] std::vector<IColumnAggregator const *> descriptors() const;

private:
    std::vector<std::unique_ptr<IColumnAggregator>> _aggregators;
};

class RowModifierRegistry {
public:
    bool registerModifier(std::unique_ptr<IRowModifier> modifier);
    [[nodiscard]] IRowModifier const * find(std::string const & id) const;
    [[nodiscard]] std::vector<IRowModifier const *> descriptors() const;
    [[nodiscard]] std::vector<IRowModifier const *> getModifiersFor(EffectiveRowType row_type) const;

private:
    std::vector<std::unique_ptr<IRowModifier>> _modifiers;
};

class ColumnAggregatorRegistry {
public:
    bool registerAggregator(std::unique_ptr<IColumnAggregator> aggregator);
    [[nodiscard]] IColumnAggregator const * find(std::string const & id) const;
    [[nodiscard]] std::vector<IColumnAggregator const *> descriptors() const;
    [[nodiscard]] std::vector<IColumnAggregator const *> getAggregatorsFor(EffectiveRowType row_type) const;
    [[nodiscard]] std::vector<IColumnAggregator const *> getAggregatorsFor(
            AggregatorQueryContext const & ctx) const;
    [[nodiscard]] static bool isCompatibleComposition(
            IRowModifier const * modifier,
            IColumnAggregator const & aggregator);

private:
    std::vector<std::unique_ptr<IColumnAggregator>> _aggregators;
};

[[nodiscard]] ColumnRecipePresetRegistry createBuiltInColumnRecipePresetRegistry();
[[nodiscard]] RowModifierRegistry createBuiltInRowModifierRegistry();
[[nodiscard]] ColumnAggregatorRegistry createBuiltInColumnAggregatorRegistry();

[[nodiscard]] std::optional<ColumnRecipePresetArgs> parseColumnRecipePresetArgs(
        nlohmann::json const & parameters);

/**
 * @brief Lower a built-in column preset (with optional @p row_modifier_id) directly into
 *        declarative `ColumnSpec` entries without string-escaped sub-pipelines.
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

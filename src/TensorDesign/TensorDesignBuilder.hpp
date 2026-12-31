/**
 * @file TensorDesignBuilder.hpp
 * @brief Declarative builder and bound `DataManager` registrar for `DesignSpec`-defined `TensorData` tables
 *
 * Expands optional top-level design presets and per-column preset entries into canonical
 * `DesignSpec` specifications, compiles them through `CompiledTensorDesignPlan` into lazy or
 * materialized `TensorData` objects, and registers derived outputs in `DataManager` while
 * committing slot-indexed `"TensorDesign"` `OpNode`s (`slot 0` row source, `slots 1..k` external
 * column sources).
 *
 * @note Owns declarative preset-expanding `DesignSpec` construction and `DataManager` registration;
 *       plan compilation lives in `CompiledTensorDesignPlan`, preset catalogs live in
 *       `ColumnRecipePresetRegistry` and `DesignPresetRegistry`, and analog column-view bridges
 *       live in `TensorColumnViews`.
 */
#ifndef TENSOR_DESIGN_BUILDER_HPP
#define TENSOR_DESIGN_BUILDER_HPP

#include "TensorDesignSpec.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"

#include <memory>
#include <optional>
#include <string_view>

class DataManager;
class TensorData;

namespace Neuralyzer::TensorDesign {

/**
 * @brief Parse a declarative `DesignSpec` JSON document, expanding optional top-level design
 *        presets (`"preset"`) and per-column preset entries (`"columns[i].preset"`).
 */
[[nodiscard]] std::optional<DesignSpec> parseAndExpandDesignSpecJson(std::string_view json);

/**
 * @brief Resolve the `TimeKey` under which a `DesignSpec` tensor should be registered in @p dm.
 */
[[nodiscard]] std::optional<TimeKey> resolveOutputTimeKey(
        DataManager const & dm,
        DesignSpec const & spec);

/**
 * @brief Compile @p spec via `CompiledTensorDesignPlan` and build an unregistered lazy `TensorData`.
 */
[[nodiscard]] std::optional<TensorData> buildTensor(
        DataManager & dm,
        DesignSpec const & spec);

/**
 * @brief Parse (and preset-expand) @p json into a `DesignSpec` and build an unregistered lazy `TensorData`.
 */
[[nodiscard]] std::optional<TensorData> buildTensorFromDesignSpecJson(
        DataManager & dm,
        std::string_view json);

/**
 * @brief Register @p tensor in @p dm under `spec.tensor_key` with `ContainerOrigin::Derived` and
 *        commit its slot-indexed `"TensorDesign"` `OpNode` resolved by `CompiledTensorDesignPlan`.
 */
bool registerDesignedTensor(
        DataManager & dm,
        std::shared_ptr<TensorData> tensor,
        DesignSpec const & spec,
        TimeKey const & output_time_key);

/**
 * @brief Compile, build (lazy or materialized when @p materialize is `true`), and register @p spec in @p dm.
 */
bool populateDataManager(
        DataManager & dm,
        DesignSpec const & spec,
        bool materialize = false);

}// namespace Neuralyzer::TensorDesign

#endif// TENSOR_DESIGN_BUILDER_HPP

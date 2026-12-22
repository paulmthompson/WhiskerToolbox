#ifndef TENSOR_DESIGN_BUILDER_HPP
#define TENSOR_DESIGN_BUILDER_HPP

/**
 * @file TensorDesignBuilder.hpp
 * @brief Declarative builder and bound DataManager registrar for JSON-specified lazy-column tensors
 *
 * Compiles declarative `TensorDesignSpec` envelopes (row axis source plus per-column `TransformPipeline`
 * recipes and interval/offset bindings) into lazy-column `TensorData` objects. Unbound `buildTensor`
 * produces pure in-memory tensors with zero `EntityRegistry` overhead, while `registerDesignedTensor`
 * and `populateDataManager` write `ContainerOrigin::Derived` outputs and commit slot-indexed
 * `"TensorDesign"` `OpNode`s (`slot 0` row source, `slots 1..k` column sources).
 *
 * @note Owns declarative `TensorData` assembly and bound `DataManager` registration; reusable
 *       recipe/design catalogs and analog column-view bridges live in `ColumnRecipePresetRegistry`,
 *       `DesignPresetRegistry`, and `TensorColumnViews`.
 */

#include "TensorDesignSpec.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"

#include <memory>
#include <optional>
#include <string>

class DataManager;
class TensorData;

namespace Neuralyzer::TensorDesign {

/**
 * @brief Parse a declarative tensor-design JSON envelope into a design spec.
 * @param json JSON string with row_source and columns fields
 * @return Parsed spec, or nullopt if parsing fails
 */
[[nodiscard]] std::optional<TensorDesignSpec> parseDesignJson(std::string const & json);

/**
 * @brief Serialize a design spec to a declarative tensor-design JSON envelope.
 * @param spec Design specification to serialize
 * @return JSON string (pretty-printed with 2-space indent)
 */
[[nodiscard]] std::string serializeDesignJson(TensorDesignSpec const & spec);

/**
 * @brief Build a lazy TensorData from a design spec without registering it.
 * @pre spec.row_type must not be None or Ordinal
 * @pre spec.columns must not be empty
 * @param dm DataManager containing row source and column source data
 * @param spec Design specification
 * @return Built tensor, or nullopt on failure
 */
[[nodiscard]] std::optional<TensorData> buildTensor(
        DataManager & dm,
        TensorDesignSpec const & spec);

/**
 * @brief Parse JSON and build a lazy TensorData.
 * @param dm DataManager containing source data
 * @param json Declarative tensor-design JSON envelope
 * @return Built tensor, or nullopt on failure
 */
[[nodiscard]] std::optional<TensorData> buildTensorFromDesignJson(
        DataManager & dm,
        std::string const & json);

/**
 * @brief Register a pre-built designed tensor in DataManager under `spec.tensor_key`
 *        with `ContainerOrigin::Derived` and commit its `TensorDesign` `OpNode` when bound.
 *
 * @pre tensor != nullptr && !spec.tensor_key.empty()
 * @return true if registration succeeded
 */
bool registerDesignedTensor(
        DataManager & dm,
        std::shared_ptr<TensorData> tensor,
        TensorDesignSpec const & spec,
        TimeKey const & output_time_key);

/**
 * @brief Build a tensor from a design spec and register it in DataManager.
 * @pre spec.tensor_key must not be empty
 * @param dm DataManager to populate
 * @param spec Design specification (tensor_key required)
 * @return true if the tensor was built and registered
 */
bool populateDataManager(DataManager & dm, TensorDesignSpec const & spec);

/**
 * @brief Resolve the TimeKey under which a designed tensor should be registered.
 *
 * Uses an explicit non-default @c spec.output_time_key when present and valid,
 * otherwise the row source's TimeKey, then @c "time" or @c "default" if registered.
 *
 * @param dm DataManager containing row source and timeframe registrations
 * @param spec Design specification
 * @return Resolved TimeKey, or nullopt when no valid timeframe exists
 */
[[nodiscard]] std::optional<TimeKey> resolveOutputTimeKey(
        DataManager & dm,
        TensorDesignSpec const & spec);

}// namespace Neuralyzer::TensorDesign

#endif// TENSOR_DESIGN_BUILDER_HPP

/**
 * @file TensorColumnInvalidation.hpp
 * @brief `DataManager` observer-to-column cache invalidation wiring for `LazyColumnTensorStorage`
 *
 * Subscribes lazy tensor columns to `ObserverData` notifications on one or more upstream
 * `ContainerEntity` slots in `DataManager`, re-attaching automatically across in-place container
 * revisions and unregistering callbacks cleanly via `LazyInvalidationRelay` teardown hooks when
 * the owning `TensorData` is destroyed.
 *
 * @note Owns `DataManager` observer lifecycle wiring for lazy tensor columns only; carries zero
 *       `TransformPipeline` execution or column-recipe knowledge.
 */
#ifndef NEURALYZER_V2_TENSOR_COLUMN_INVALIDATION_HPP
#define NEURALYZER_V2_TENSOR_COLUMN_INVALIDATION_HPP

#include "Entity/EntityId.hpp"
#include "Tensors/InvalidationWiringFn.hpp"

#include <span>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::TensorBuilders {

/**
 * @brief Wire `LazyInvalidationRelay` observers when each column depends on zero or more
 *        `ContainerEntity` slots (e.g., row owner containers plus external column source containers).
 *
 * @pre @p dm must outlive the returned `InvalidationWiringFn` and any active observer callbacks
 *      attached to the target `TensorData`.
 */
[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFnForColumnEntities(
        DataManager & dm,
        std::span<std::vector<EntityId> const> per_column_source_ids);

/**
 * @brief Wire `LazyInvalidationRelay` observers when each column depends on at most one
 *        `ContainerEntity` slot (`EntityId{0}` skips observation for that column).
 *
 * @pre @p dm must outlive the returned `InvalidationWiringFn` and any active observer callbacks
 *      attached to the target `TensorData`.
 */
[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFnForEntities(
        DataManager & dm,
        std::span<EntityId const> source_ids);

/**
 * @brief Convenience overload resolving `DataManager` string keys to `ContainerEntity` IDs at
 *        wiring construction time.
 *
 * @pre @p dm must outlive the returned `InvalidationWiringFn` and any active observer callbacks
 *      attached to the target `TensorData`.
 */
[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFn(
        DataManager & dm,
        std::vector<std::string> const & source_keys);

}// namespace Neuralyzer::TensorBuilders

#endif// NEURALYZER_V2_TENSOR_COLUMN_INVALIDATION_HPP

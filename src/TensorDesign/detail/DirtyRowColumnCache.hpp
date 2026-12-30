/**
 * @file DirtyRowColumnCache.hpp
 * @brief Three-level `VersionedEntityId` and per-row `edit_version` cache for entity-backed lazy tensor columns
 *
 * Stores only row `EntityId` handles (`8 B/row`), parallel `EntitySlot::edit_version` integers
 * (`4 B/row`), and cached `float` outputs (`4 B/row`) without copying domain element payloads:
 * 1. **Level 1 (`VersionedEntityId` short-circuit):** Returns cached column floats in $O(1)$ when
 *    upstream row-owning containers, external target containers, and clocks match cached revisions.
 * 2. **Level 2 (Single-lock dirty-row partial recompute):** Calls `EntityRegistry::resolveBatchEditVersions`
 *    once to write `quiet_NaN` for tombstoned (`version == 0`) rows, retain cached floats for
 *    unchanged live rows, and evaluate only version-bumped rows (`O(\Delta N)`).
 * 3. **Level 3 (`rebuildLazy` row carryover):** Seeds a newly built table's column caches with
 *    surviving `(EntityId, edit_version)` floats from a previous tensor when recipes and external
 *    `VersionedEntityId` dependencies match.
 *
 * @note Internal `TensorDesign` lazy-column cache state; keeps Tier-1 `TensorData` and
 *       `LazyColumnTensorStorage` free of `EntityRegistry` dependencies via a weak sidecar table
 *       keyed by `LazyColumnTensorStorage const *` and cleaned up on `LazyInvalidationRelay` teardown.
 */
#ifndef NEURALYZER_TENSORDESIGN_DETAIL_DIRTY_ROW_COLUMN_CACHE_HPP
#define NEURALYZER_TENSORDESIGN_DETAIL_DIRTY_ROW_COLUMN_CACHE_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

class EntityRegistry;
class LazyColumnTensorStorage;
class TensorData;

namespace Neuralyzer::TensorDesign::detail {

/**
 * @brief Callback evaluating a scalar column strictly on @p dirty_row_ids (`1 <= size <= num_rows`).
 *
 * @param dirty_row_ids Ordered slice of live row `EntityId`s requiring recomputation
 * @param is_full_table `true` when every row `0..num_rows-1` in the snapshotted table is dirty
 */
using SubsetRowEvaluatorFn = std::function<
        std::expected<std::vector<float>, Transforms::V2::PipelineError>(
                std::span<EntityId const> dirty_row_ids,
                bool is_full_table)>;

/**
 * @brief Static upstream dependency descriptor for one entity-backed scalar lazy column.
 */
struct DirtyRowColumnDeps {
    std::string column_name;
    std::string recipe_signature;
    EntityId expected_single_owner_id{0};
    std::vector<EntityId> row_owner_ids;
    std::vector<EntityId> external_dep_ids;
};

/**
 * @brief Thread-safe per-column `(EntityId, edit_version) -> float` cache supporting partial
 *        dirty-row evaluation and cross-rebuild row carryover.
 */
class DirtyRowColumnCache {
public:
    /**
     * @brief Construct an initially unpopulated cache for @p row_entity_ids and @p deps.
     */
    DirtyRowColumnCache(
            std::shared_ptr<std::vector<EntityId> const> row_entity_ids,
            DirtyRowColumnDeps deps);

    /**
     * @brief Evaluate or incrementally refresh the column against @p registry using @p evaluator.
     */
    [[nodiscard]] std::vector<float> evaluate(
            EntityRegistry const & registry,
            SubsetRowEvaluatorFn const & evaluator);

    /**
     * @brief Return the static dependency descriptor for this column.
     */
    [[nodiscard]] DirtyRowColumnDeps const & deps() const noexcept { return _deps; }

    /**
     * @brief Seed matching `(EntityId, edit_version)` row values from @p prev_cache when external
     *        dependencies match current live revisions in @p registry.
     */
    void seedFromPreviousCache(
            DirtyRowColumnCache const & prev_cache,
            std::span<EntityId const> prev_row_ids,
            EntityRegistry const & registry);

    /**
     * @brief Seed matching `EntityId` row values from a materialized column vector @p prev_values
     *        captured at @p prev_row_versions and @p live_external_vids.
     */
    void seedFromMaterializedColumn(
            std::span<EntityId const> prev_row_ids,
            std::span<std::uint32_t const> prev_row_versions,
            std::span<float const> prev_values,
            std::vector<VersionedEntityId> live_external_vids);

private:
    std::shared_ptr<std::vector<EntityId> const> _row_entity_ids;
    DirtyRowColumnDeps _deps;

    mutable std::mutex _mutex;
    std::vector<VersionedEntityId> _cached_owner_vids;
    std::vector<VersionedEntityId> _cached_external_vids;
    std::vector<std::uint32_t> _cached_row_versions;
    std::vector<float> _cached_values;
    bool _has_any_seed = false;
    bool _fully_populated = false;
};

/**
 * @brief Table-level bundle of row `EntityId`s and per-column `DirtyRowColumnCache` instances
 *        associated with a lazy `TensorData` instance.
 */
struct TableDirtyRowState {
    std::shared_ptr<std::vector<EntityId> const> row_entity_ids;
    std::vector<std::shared_ptr<DirtyRowColumnCache>> column_caches;
};

/**
 * @brief Register @p state in the weak sidecar table under @p storage_key.
 */
void registerTableDirtyRowState(
        LazyColumnTensorStorage const * storage_key,
        std::shared_ptr<TableDirtyRowState> const & state);

/**
 * @brief Remove @p storage_key from the weak sidecar table on `LazyInvalidationRelay` teardown.
 */
void unregisterTableDirtyRowState(LazyColumnTensorStorage const * storage_key) noexcept;

/**
 * @brief Look up the `TableDirtyRowState` attached to @p tensor (`nullptr` if none or not lazy).
 */
[[nodiscard]] std::shared_ptr<TableDirtyRowState> findTableDirtyRowState(
        TensorData const & tensor);

/**
 * @brief Seed @p new_state's column caches from @p previous_tensor (via its `TableDirtyRowState`
 *        sidecar when lazy, or via @p previous_op / `EntityRegistry::findProducerOp` when materialized).
 */
void seedTableStateFromPrevious(
        TableDirtyRowState & new_state,
        EntityRegistry const & registry,
        TensorData const & previous_tensor,
        Entity::Lineage::OpNode const * previous_op = nullptr);

}// namespace Neuralyzer::TensorDesign::detail

#endif// NEURALYZER_TENSORDESIGN_DETAIL_DIRTY_ROW_COLUMN_CACHE_HPP

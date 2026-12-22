/**
 * @file CommandProvenanceHelpers.hpp
 * @brief Shared flat-index mapping builders and ProvenanceDag OpNode helpers for data commands
 *
 * Translates container-level and discrete element-level command mutations (clones, subset copies,
 * partition transfers, deletions, clock rebinds, and interval merges or splits) into compact
 * `MappingDescriptor` values (`AffineBijection1To1`, `BitmaskSurvivor1To1`, `PiecewiseRunMap`)
 * and commits versioned `OpNode` records into `EntityRegistry` whenever a bound container or
 * clock revision advances.
 *
 * @note Owns command-to-`ProvenanceDag` translation inside `Commands`; container payload storage
 *       and `OpNode` arena indexing belong to `DataManager` and `EntityRegistry`.
 */

#ifndef COMMAND_PROVENANCE_HELPERS_HPP
#define COMMAND_PROVENANCE_HELPERS_HPP

#include "Commands/MutationGuard.hpp"
#include "Core/CommandResult.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

class DigitalIntervalSeries;

namespace commands::detail {

/**
 * @brief Snapshot the current `VersionedEntityId` of a hosted container in @p dm.
 */
[[nodiscard]] VersionedEntityId snapshotContainerVersion(
        DataManager const & dm,
        EntityId container_id);

/**
 * @brief Snapshot the current `VersionedEntityId` of a hosted `TimeFrame` clock in @p dm.
 */
[[nodiscard]] VersionedEntityId snapshotClockVersion(
        DataManager const & dm,
        EntityId clock_id);

/**
 * @brief Return the element, sample, or row count of a hosted container variant.
 */
[[nodiscard]] std::size_t countContainerElementsOrRows(DataTypeVariant const & var);

/**
 * @brief Snapshot the flat-ordered discrete element `EntityId` sequence (`0 .. N-1`) of @p var.
 *
 * Returns an empty vector for non-discrete containers or non-owning view/lazy storage.
 */
[[nodiscard]] std::vector<EntityId> snapshotOrderedDiscreteIds(DataTypeVariant const & var);

/**
 * @brief Snapshot the flat-ordered stored `TimeFrameInterval` sequence (`0 .. N-1`) of @p series.
 */
[[nodiscard]] std::vector<TimeFrameInterval> snapshotStoredIntervals(
        DigitalIntervalSeries const & series);

/**
 * @brief Coalesce `(dst_idx, src_idx)` pairs (sorted by `(dst_idx, src_idx)`) into a compact
 *        `PiecewiseRunMap` of maximal `ContiguousIndexRun`s plus `SparseIndexOutlier`s.
 */
[[nodiscard]] Neuralyzer::Entity::Lineage::PiecewiseRunMap buildPiecewiseRunMapFromPairs(
        std::span<std::pair<std::size_t, std::size_t> const> dst_src_pairs);

/**
 * @brief Commit a discrete element-copy `OpNode` (`CopyByEntityIds` or `CopyByTimeRange`)
 *        recording `PiecewiseRunMap` edges from @p src_before_vid (`slot 0`) and, when
 *        `src_before_vid.id != dst_before_vid.id`, retained/absorbed edges from @p dst_before_vid (`slot 1`).
 */
Neuralyzer::Entity::Lineage::OpNodeId commitCopyElementsOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        VersionedEntityId dst_before_vid,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        std::span<std::pair<std::size_t, std::size_t> const> copied_from_src_pairs,
        std::span<Neuralyzer::Entity::Lineage::SparseIndexOutlier const> copied_src_outliers,
        std::span<std::pair<std::size_t, std::size_t> const> retained_dst_pairs,
        std::span<Neuralyzer::Entity::Lineage::SparseIndexOutlier const> absorbed_dst_outliers,
        std::string const & operation_name,
        std::string const & params_json);

/**
 * @brief Commit a partition-transfer `OpNode` (`MoveByEntityIds`, `MoveByTimeRange`, or `undo()`)
 *        recording a `BitmaskSurvivor1To1` edge on the mutated source container and dual
 *        `PiecewiseRunMap` edges (`slot 0` = moved from source, `slot 1` = retained in destination)
 *        on the mutated destination container.
 */
Neuralyzer::Entity::Lineage::OpNodeId commitPartitionTransferOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        std::span<EntityId const> src_before_ids,
        VersionedEntityId dst_before_vid,
        std::span<EntityId const> dst_before_ids,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        std::string const & operation_name,
        std::string const & params_json);

/**
 * @brief Commit a single-container in-place revision `OpNode` (`before_vid -> current_vid`)
 *        when the hosted container's `edit_version` advanced.
 */
Neuralyzer::Entity::Lineage::OpNodeId commitSingleContainerInPlaceOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        Neuralyzer::Entity::Lineage::MappingDescriptor mapping,
        Neuralyzer::Entity::Lineage::StepRecipe recipe,
        Neuralyzer::Entity::Lineage::CouplingStencil stencil =
                Neuralyzer::Entity::Lineage::PointwiseCoupling{});

/**
 * @brief Guarded single-container in-place command transaction:
 *        1. Resolves @p data_key to a hosted owning container of type `T` (rejecting missing,
 *           mismatched-type, view, lazy, or relative-time storage).
 *        2. Snapshots `before_vid = snapshotContainerVersion(dm, cid)`.
 *        3. Invokes `mutator(T &)` under `CommandGuard`, expecting
 *           `std::expected<std::optional<MappingDescriptor>, std::string>`.
 *        4. Commits a single `OpNode` whenever `edit_version` advanced and a mapping receipt was returned.
 */
template<typename T, typename MutatorFn>
CommandResult mutateContainerInPlace(
        DataManager & dm,
        std::string const & data_key,
        Neuralyzer::Entity::Lineage::StepRecipe recipe,
        MutatorFn && mutator) {
    if (data_key.empty()) {
        return CommandResult::error(recipe.operation_name + " requires a non-empty data_key");
    }
    EntityId const cid = dm.resolveDataKey(data_key);
    auto ptr = dm.getData<T>(cid);
    if (!cid.isValid() || !ptr) {
        return CommandResult::error(
                recipe.operation_name + ": target container '" + data_key + "' not found");
    }
    if constexpr (requires { ptr->isStorageContiguous(); }) {
        if (!ptr->isStorageContiguous() || ptr->isLazy()) {
            return CommandResult::error(
                    recipe.operation_name + ": cannot mutate view or lazy storage on '" +
                    data_key + "'");
        }
    } else if constexpr (requires {
                             ptr->isView();
                             ptr->isLazy();
                         }) {
        if (ptr->isView() || ptr->isLazy()) {
            return CommandResult::error(
                    recipe.operation_name + ": cannot mutate view or lazy storage on '" +
                    data_key + "'");
        }
    }
    if constexpr (requires { ptr->storesRelativeTimes(); }) {
        if (ptr->storesRelativeTimes()) {
            return CommandResult::error(
                    recipe.operation_name + ": cannot mutate relative-time storage on '" +
                    data_key + "'");
        }
    }

    VersionedEntityId const before_vid = snapshotContainerVersion(dm, cid);
    CommandGuard const guard;
    auto outcome = std::forward<MutatorFn>(mutator)(*ptr);
    if (!outcome.has_value()) {
        return CommandResult::error(outcome.error());
    }
    if (outcome->has_value()) {
        static_cast<void>(commitSingleContainerInPlaceOpNode(
                dm, before_vid, std::move(**outcome), std::move(recipe)));
    }
    return CommandResult::ok({data_key});
}

/**
 * @brief Commit an in-place element-deletion `OpNode` (`DeleteByEntityIds`, `ClearLineDataAtTime`,
 *        or `Undo(CopyByEntityIds)` without interval absorption) using `BitmaskSurvivor1To1`.
 */
Neuralyzer::Entity::Lineage::OpNodeId commitSurvivorDeletionOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        std::span<EntityId const> before_ids,
        std::string const & operation_name,
        std::string const & params_json);

/**
 * @brief Commit an in-place element-restoration `OpNode` (`Undo(DeleteByEntityIds)`) mapping
 *        retained elements via `PiecewiseRunMap` back to @p before_vid.
 */
Neuralyzer::Entity::Lineage::OpNodeId commitElementRestorationOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        std::span<EntityId const> before_ids,
        std::string const & operation_name,
        std::string const & params_json);

}// namespace commands::detail

#endif// COMMAND_PROVENANCE_HELPERS_HPP

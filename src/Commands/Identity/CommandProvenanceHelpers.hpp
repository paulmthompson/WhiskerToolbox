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

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <utility>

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
 * @brief Commit a zero-snapshot discrete element-copy `OpNode` (`CopyByEntityIds` or
 *        `CopyByTimeRange`) directly from a container-produced @ref Neuralyzer::Entity::Lineage::CopyReceipt.
 *
 * Emits a single `PiecewiseRunMap` edge (`CopyReceipt::toSelfCopyRunMap()`) when
 * `src_before_vid.id == dst_before_vid.id`, or dual `slot 0` (copied/coalesced from source) and
 * `slot 1` (retained/absorbed in destination) edges otherwise.
 */
Neuralyzer::Entity::Lineage::OpNodeId commitCopyReceiptOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        VersionedEntityId dst_before_vid,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        Neuralyzer::Entity::Lineage::CopyReceipt receipt,
        Neuralyzer::Entity::Lineage::StepRecipe recipe);

/**
 * @brief Commit a zero-snapshot partition-transfer `OpNode` (`MoveByEntityIds`, `MoveByTimeRange`,
 *        or `undo()`) directly from a container-produced @ref Neuralyzer::Entity::Lineage::TransferReceipt.
 */
Neuralyzer::Entity::Lineage::OpNodeId commitTransferReceiptOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        VersionedEntityId dst_before_vid,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        Neuralyzer::Entity::Lineage::TransferReceipt receipt,
        Neuralyzer::Entity::Lineage::StepRecipe recipe);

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

}// namespace commands::detail

#endif// COMMAND_PROVENANCE_HELPERS_HPP

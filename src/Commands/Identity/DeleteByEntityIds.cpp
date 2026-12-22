/**
 * @file DeleteByEntityIds.cpp
 * @brief Implementation of the DeleteByEntityIds command
 */

#include "DeleteByEntityIds.hpp"

#include "CommandProvenanceHelpers.hpp"
#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"

#include <rfl/json.hpp>

#include <optional>
#include <string>
#include <type_traits>
#include <unordered_set>

namespace commands {

namespace {

[[nodiscard]] bool collectDeleteEntityIds(
        std::optional<std::vector<std::uint64_t>> const & raw_ids,
        std::optional<std::uint64_t> const & group_id,
        DataManager const & dm,
        std::unordered_set<EntityId> & out_ids,
        std::string & out_error) {
    out_ids.clear();
    if (!raw_ids.has_value() && !group_id.has_value()) {
        out_error = "Must specify entity_ids and/or group_id";
        return false;
    }

    if (group_id.has_value()) {
        GroupId const gid{*group_id};
        auto const * gm = dm.getEntityGroupManager();
        if (!gm || !gm->hasGroup(gid)) {
            out_error = "Group ID " + std::to_string(*group_id) +
                        " not found in EntityGroupManager";
            return false;
        }
        auto const group_members = gm->getEntitiesInGroup(gid);
        out_ids.reserve(group_members.size());
        for (EntityId const eid: group_members) {
            if (eid.isValid()) {
                out_ids.insert(eid);
            }
        }
    }

    if (raw_ids.has_value()) {
        out_ids.reserve(out_ids.size() + raw_ids->size());
        for (std::uint64_t const raw: *raw_ids) {
            if (raw != 0U) {
                out_ids.insert(EntityId{raw});
            }
        }
    }

    return true;
}

}// namespace

DeleteByEntityIds::DeleteByEntityIds(DeleteByEntityIdsParams p)
    : _params(std::move(p)) {}

std::string DeleteByEntityIds::commandName() const { return "DeleteByEntityIds"; }

std::string DeleteByEntityIds::toJson() const { return rfl::json::write(_params); }

bool DeleteByEntityIds::isUndoable() const { return true; }

CommandResult DeleteByEntityIds::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    if (_params.data_key.empty()) {
        return CommandResult::error("data_key must be non-empty");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "Data key '" + _params.data_key + "' not found in DataManager");
    }

    auto var_opt = ctx.data_manager->getDataVariant(cid);
    if (!var_opt.has_value()) {
        return CommandResult::error("Container variant not found in DataManager");
    }

    std::unordered_set<EntityId> requested_ids;
    std::string id_error;
    if (!collectDeleteEntityIds(
                _params.entity_ids, _params.group_id, *ctx.data_manager, requested_ids, id_error)) {
        return CommandResult::error(id_error);
    }

    _saved_elements = std::monostate{};
    _container_id = cid;

    return std::visit(
            [&](auto & ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*ptr)>;
                if (!ptr) {
                    return CommandResult::error("Container pointer is null");
                }

                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (!ptr->isStorageContiguous() || ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot delete entities from view or lazy storage");
                    }
                    using ElemT = std::conditional_t<
                            std::is_same_v<DataT, PointData>,
                            Point2D<float>,
                            std::conditional_t<std::is_same_v<DataT, LineData>, Line2D, Mask2D>>;
                    std::vector<std::pair<TimeFrameIndex, ElemT>> saved;
                    if (!requested_ids.empty()) {
                        auto const & cache = ptr->getStorageCache();
                        for (std::size_t i = 0U; i < cache.cache_size; ++i) {
                            EntityId const eid = cache.getEntityId(i);
                            if (requested_ids.contains(eid)) {
                                saved.emplace_back(cache.getTime(i), cache.getData(i));
                            }
                        }
                        if (!saved.empty()) {
                            VersionedEntityId const before_vid =
                                    detail::snapshotContainerVersion(*ctx.data_manager, cid);
                            if (auto receipt = ptr->clearByEntityIdsWithReceipt(
                                        requested_ids, NotifyObservers::Yes)) {
                                static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                                        *ctx.data_manager,
                                        before_vid,
                                        std::move(receipt).toMappingDescriptor(),
                                        Neuralyzer::Entity::Lineage::StepRecipe{
                                                .operation_name = "DeleteByEntityIds",
                                                .params_json = toJson()}));
                            }
                        }
                    }
                    _saved_elements = std::move(saved);
                    _executed = true;
                    return CommandResult::ok({_params.data_key});
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (ptr->isView() || ptr->isLazy() || ptr->storesRelativeTimes()) {
                        return CommandResult::error(
                                "Cannot delete events from view, lazy, or relative-time storage");
                    }
                    SavedEvents saved;
                    if (!requested_ids.empty()) {
                        for (std::size_t i = 0U; i < ptr->size(); ++i) {
                            EntityId const eid = ptr->getStoredEntityId(i);
                            if (requested_ids.contains(eid)) {
                                saved.push_back(ptr->getStoredEvent(i));
                            }
                        }
                        if (!saved.empty()) {
                            VersionedEntityId const before_vid =
                                    detail::snapshotContainerVersion(*ctx.data_manager, cid);
                            if (auto receipt = ptr->deleteByEntityIdsWithReceipt(
                                        requested_ids, NotifyObservers::Yes)) {
                                static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                                        *ctx.data_manager,
                                        before_vid,
                                        std::move(receipt).toMappingDescriptor(),
                                        Neuralyzer::Entity::Lineage::StepRecipe{
                                                .operation_name = "DeleteByEntityIds",
                                                .params_json = toJson()}));
                            }
                        }
                    }
                    _saved_elements = std::move(saved);
                    _executed = true;
                    return CommandResult::ok({_params.data_key});
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (ptr->isView() || ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot delete intervals from view or lazy storage");
                    }
                    SavedIntervals saved;
                    if (!requested_ids.empty()) {
                        for (std::size_t i = 0U; i < ptr->size(); ++i) {
                            EntityId const eid = ptr->getStoredEntityId(i);
                            if (requested_ids.contains(eid)) {
                                saved.push_back(ptr->getStoredInterval(i));
                            }
                        }
                        if (!saved.empty()) {
                            VersionedEntityId const before_vid =
                                    detail::snapshotContainerVersion(*ctx.data_manager, cid);
                            if (auto receipt = ptr->deleteByEntityIdsWithReceipt(
                                        requested_ids, NotifyObservers::Yes)) {
                                static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                                        *ctx.data_manager,
                                        before_vid,
                                        std::move(receipt).toMappingDescriptor(),
                                        Neuralyzer::Entity::Lineage::StepRecipe{
                                                .operation_name = "DeleteByEntityIds",
                                                .params_json = toJson()}));
                            }
                        }
                    }
                    _saved_elements = std::move(saved);
                    _executed = true;
                    return CommandResult::ok({_params.data_key});
                } else {
                    return CommandResult::error("Data type does not support DeleteByEntityIds");
                }
            },
            *var_opt);
}

CommandResult DeleteByEntityIds::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("DeleteByEntityIds::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.data_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "Target container '" + _params.data_key + "' not found during undo");
    }

    auto var_opt = ctx.data_manager->getDataVariant(target_cid);
    if (!var_opt.has_value()) {
        return CommandResult::error("Target container variant not found during undo");
    }

    auto const error_msg = std::visit(
            [&](auto & ptr) -> std::optional<std::string> {
                using DataT = std::decay_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::string("Container pointer is null during undo");
                }

                if constexpr (std::is_same_v<DataT, PointData>) {
                    auto const * saved = std::get_if<SavedPoints>(&_saved_elements);
                    if (saved != nullptr && !saved->empty()) {
                        VersionedEntityId const before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
                        std::vector<EntityId> const before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{ptr});
                        for (auto const & [t, pt]: *saved) {
                            (void) ptr->addAtTime(t, pt, NotifyObservers::No);
                        }
                        ptr->notifyObservers();
                        static_cast<void>(detail::commitElementRestorationOpNode(
                                *ctx.data_manager,
                                before_vid,
                                before_ids,
                                "Undo(DeleteByEntityIds)",
                                toJson()));
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, LineData>) {
                    auto const * saved = std::get_if<SavedLines>(&_saved_elements);
                    if (saved != nullptr && !saved->empty()) {
                        VersionedEntityId const before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
                        std::vector<EntityId> const before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{ptr});
                        for (auto const & [t, line]: *saved) {
                            (void) ptr->addAtTime(t, line, NotifyObservers::No);
                        }
                        ptr->notifyObservers();
                        static_cast<void>(detail::commitElementRestorationOpNode(
                                *ctx.data_manager,
                                before_vid,
                                before_ids,
                                "Undo(DeleteByEntityIds)",
                                toJson()));
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, MaskData>) {
                    auto const * saved = std::get_if<SavedMasks>(&_saved_elements);
                    if (saved != nullptr && !saved->empty()) {
                        VersionedEntityId const before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
                        std::vector<EntityId> const before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{ptr});
                        for (auto const & [t, mask]: *saved) {
                            (void) ptr->addAtTime(t, mask, NotifyObservers::No);
                        }
                        ptr->notifyObservers();
                        static_cast<void>(detail::commitElementRestorationOpNode(
                                *ctx.data_manager,
                                before_vid,
                                before_ids,
                                "Undo(DeleteByEntityIds)",
                                toJson()));
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    auto const * saved = std::get_if<SavedEvents>(&_saved_elements);
                    if (saved != nullptr && !saved->empty()) {
                        VersionedEntityId const before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
                        std::vector<EntityId> const before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{ptr});
                        for (TimeFrameIndex const t: *saved) {
                            ptr->addEvent(t);
                        }
                        static_cast<void>(detail::commitElementRestorationOpNode(
                                *ctx.data_manager,
                                before_vid,
                                before_ids,
                                "Undo(DeleteByEntityIds)",
                                toJson()));
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto const * saved = std::get_if<SavedIntervals>(&_saved_elements);
                    if (saved != nullptr && !saved->empty()) {
                        using Neuralyzer::Entity::Lineage::composeFlatIndexMappings;
                        using Neuralyzer::Entity::Lineage::MappingDescriptor;
                        using Neuralyzer::Entity::Lineage::StepRecipe;

                        VersionedEntityId const before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
                        std::optional<MappingDescriptor> composed;
                        for (TimeFrameInterval const & iv: *saved) {
                            if (auto const r = ptr->addEvent(iv)) {
                                MappingDescriptor step_map = r.toMappingDescriptor();
                                composed = composed.has_value()
                                                   ? composeFlatIndexMappings(*composed, step_map)
                                                   : std::move(step_map);
                            }
                        }
                        if (composed.has_value()) {
                            static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                                    *ctx.data_manager,
                                    before_vid,
                                    std::move(*composed),
                                    StepRecipe{
                                            .operation_name = "Undo(DeleteByEntityIds)",
                                            .params_json = toJson()}));
                        }
                    }
                    return std::nullopt;
                } else {
                    return std::string("Data type does not support DeleteByEntityIds");
                }
            },
            *var_opt);

    if (error_msg.has_value()) {
        return CommandResult::error(*error_msg);
    }

    _saved_elements = std::monostate{};
    _executed = false;
    return CommandResult::ok({_params.data_key});
}

}// namespace commands

/**
 * @file CopyByEntityIds.cpp
 * @brief Implementation of the CopyByEntityIds command
 */

#include "CopyByEntityIds.hpp"

#include "CommandProvenanceHelpers.hpp"
#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace commands {

namespace {

[[nodiscard]] bool collectCopyEntityIds(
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

CopyByEntityIds::CopyByEntityIds(CopyByEntityIdsParams p)
    : _params(std::move(p)) {}

std::string CopyByEntityIds::commandName() const { return "CopyByEntityIds"; }

std::string CopyByEntityIds::toJson() const { return rfl::json::write(_params); }

bool CopyByEntityIds::isUndoable() const { return true; }

CommandResult CopyByEntityIds::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    if (_params.source_key.empty() || _params.destination_key.empty()) {
        return CommandResult::error("source_key and destination_key must be non-empty");
    }

    EntityId const src_cid = ctx.data_manager->resolveDataKey(_params.source_key);
    EntityId const dst_cid = ctx.data_manager->resolveDataKey(_params.destination_key);
    if (!src_cid.isValid() || !dst_cid.isValid()) {
        return CommandResult::error("Source or destination key not found in DataManager");
    }

    auto src_var = ctx.data_manager->getDataVariant(src_cid);
    auto dst_var = ctx.data_manager->getDataVariant(dst_cid);
    if (!src_var || !dst_var) {
        return CommandResult::error("Source or destination variant not found");
    }
    if (src_var->index() != dst_var->index()) {
        return CommandResult::error("Source and destination must be the same data type");
    }

    std::unordered_set<EntityId> requested_ids;
    std::string id_error;
    if (!collectCopyEntityIds(
                _params.entity_ids, _params.group_id, *ctx.data_manager, requested_ids, id_error)) {
        return CommandResult::error(id_error);
    }

    _minted_dst_ids.clear();
    _absorbed_dst_intervals.clear();
    _dst_container_id = dst_cid;

    EntityId const src_clock_id = ctx.data_manager->getClockId(src_cid);
    EntityId const dst_clock_id = ctx.data_manager->getClockId(dst_cid);
    bool const clocks_differ = (src_clock_id != dst_clock_id);

    auto validate_cross_clock = [&](std::shared_ptr<TimeFrame> & out_src_tf,
                                    std::shared_ptr<TimeFrame> & out_dst_tf) -> std::optional<std::string> {
        if (!clocks_differ) {
            return std::nullopt;
        }
        if (!_params.convert_clock) {
            return std::string(
                    "Source and destination have different TimeFrames; set convert_clock=true to convert timestamps");
        }
        out_src_tf = ctx.data_manager->getTime(src_clock_id);
        out_dst_tf = ctx.data_manager->getTime(dst_clock_id);
        if (!out_src_tf || !out_dst_tf || out_src_tf->getTotalFrameCount() <= 0 ||
            out_dst_tf->getTotalFrameCount() <= 0) {
            return std::string(
                    "Cross-clock CopyByEntityIds requires non-empty source and destination TimeFrames");
        }
        return std::nullopt;
    };

    VersionedEntityId const src_before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
    VersionedEntityId const dst_before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);

    return std::visit(
            [&](auto & src_ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*src_ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto dst_ptr = ctx.data_manager->getData<DataT>(dst_cid);
                    if (!src_ptr || !dst_ptr) {
                        return CommandResult::error("Source or destination data is null");
                    }
                    if (!dst_ptr->isStorageContiguous() || dst_ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot copy entities into view or lazy storage");
                    }
                    std::shared_ptr<TimeFrame> src_tf;
                    std::shared_ptr<TimeFrame> dst_tf;
                    if (auto const clk_err = validate_cross_clock(src_tf, dst_tf)) {
                        return CommandResult::error(*clk_err);
                    }
                    if (requested_ids.empty()) {
                        _executed = true;
                        return CommandResult::ok({_params.destination_key});
                    }

                    if (auto receipt = src_ptr->copyByEntityIdsWithReceipt(
                                *dst_ptr,
                                requested_ids,
                                NotifyObservers::Yes,
                                src_tf.get(),
                                dst_tf.get(),
                                &_minted_dst_ids)) {
                        static_cast<void>(detail::commitCopyReceiptOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                dst_before_vid,
                                src_clock_id,
                                dst_clock_id,
                                std::move(receipt),
                                Neuralyzer::Entity::Lineage::StepRecipe{
                                        .operation_name = "CopyByEntityIds",
                                        .params_json = toJson()}));
                    }

                    _executed = true;
                    return CommandResult::ok({_params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    auto dst_ptr = ctx.data_manager->getData<DigitalEventSeries>(dst_cid);
                    if (!src_ptr || !dst_ptr) {
                        return CommandResult::error("Source or destination data is null");
                    }
                    if (src_ptr->storesRelativeTimes() || dst_ptr->isView() ||
                        dst_ptr->isLazy() || dst_ptr->storesRelativeTimes()) {
                        return CommandResult::error(
                                "Cannot copy events to or from view, lazy, or relative-time storage");
                    }
                    std::shared_ptr<TimeFrame> src_tf;
                    std::shared_ptr<TimeFrame> dst_tf;
                    if (auto const clk_err = validate_cross_clock(src_tf, dst_tf)) {
                        return CommandResult::error(*clk_err);
                    }
                    if (requested_ids.empty()) {
                        _executed = true;
                        return CommandResult::ok({_params.destination_key});
                    }

                    if (auto receipt = src_ptr->copyByEntityIdsWithReceipt(
                                *dst_ptr,
                                requested_ids,
                                NotifyObservers::Yes,
                                src_tf.get(),
                                dst_tf.get(),
                                &_minted_dst_ids)) {
                        static_cast<void>(detail::commitCopyReceiptOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                dst_before_vid,
                                src_clock_id,
                                dst_clock_id,
                                std::move(receipt),
                                Neuralyzer::Entity::Lineage::StepRecipe{
                                        .operation_name = "CopyByEntityIds",
                                        .params_json = toJson()}));
                    }

                    _executed = true;
                    return CommandResult::ok({_params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto dst_ptr = ctx.data_manager->getData<DigitalIntervalSeries>(dst_cid);
                    if (!src_ptr || !dst_ptr) {
                        return CommandResult::error("Source or destination data is null");
                    }
                    if (dst_ptr->isView() || dst_ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot copy intervals into view or lazy storage");
                    }
                    std::shared_ptr<TimeFrame> src_tf;
                    std::shared_ptr<TimeFrame> dst_tf;
                    if (auto const clk_err = validate_cross_clock(src_tf, dst_tf)) {
                        return CommandResult::error(*clk_err);
                    }
                    if (requested_ids.empty()) {
                        _executed = true;
                        return CommandResult::ok({_params.destination_key});
                    }

                    if (auto receipt = src_ptr->copyByEntityIdsWithReceipt(
                                *dst_ptr,
                                requested_ids,
                                NotifyObservers::Yes,
                                src_tf.get(),
                                dst_tf.get(),
                                &_minted_dst_ids,
                                &_absorbed_dst_intervals)) {
                        static_cast<void>(detail::commitCopyReceiptOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                dst_before_vid,
                                src_clock_id,
                                dst_clock_id,
                                std::move(receipt),
                                Neuralyzer::Entity::Lineage::StepRecipe{
                                        .operation_name = "CopyByEntityIds",
                                        .params_json = toJson()}));
                    }

                    _executed = true;
                    return CommandResult::ok({_params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support CopyByEntityIds");
                }
            },
            *src_var);
}

CommandResult CopyByEntityIds::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("CopyByEntityIds::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }

    if (_minted_dst_ids.empty() && _absorbed_dst_intervals.empty()) {
        _executed = false;
        return CommandResult::ok({_params.destination_key});
    }

    EntityId const target_cid = ctx.data_manager->hasData(_dst_container_id)
                                        ? _dst_container_id
                                        : ctx.data_manager->resolveDataKey(_params.destination_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "Destination container '" + _params.destination_key + "' not found during undo");
    }

    auto var_opt = ctx.data_manager->getDataVariant(target_cid);
    if (!var_opt.has_value()) {
        return CommandResult::error("Destination container variant not found during undo");
    }

    VersionedEntityId const before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, target_cid);

    return std::visit(
            [&](auto & dst_ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*dst_ptr)>;
                if (!dst_ptr) {
                    return CommandResult::error("Destination container pointer is null during undo");
                }
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (!_minted_dst_ids.empty()) {
                        if (auto receipt = dst_ptr->clearByEntityIdsWithReceipt(
                                    _minted_dst_ids, NotifyObservers::Yes)) {
                            static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                                    *ctx.data_manager,
                                    before_vid,
                                    std::move(receipt).toMappingDescriptor(),
                                    Neuralyzer::Entity::Lineage::StepRecipe{
                                            .operation_name = "Undo(CopyByEntityIds)",
                                            .params_json = toJson()}));
                        }
                    }
                    _minted_dst_ids.clear();
                    _executed = false;
                    return CommandResult::ok({_params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (!_minted_dst_ids.empty()) {
                        if (auto receipt = dst_ptr->deleteByEntityIdsWithReceipt(
                                    _minted_dst_ids, NotifyObservers::Yes)) {
                            static_cast<void>(detail::commitSingleContainerInPlaceOpNode(
                                    *ctx.data_manager,
                                    before_vid,
                                    std::move(receipt).toMappingDescriptor(),
                                    Neuralyzer::Entity::Lineage::StepRecipe{
                                            .operation_name = "Undo(CopyByEntityIds)",
                                            .params_json = toJson()}));
                        }
                    }
                    _minted_dst_ids.clear();
                    _executed = false;
                    return CommandResult::ok({_params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    using Neuralyzer::Entity::Lineage::composeFlatIndexMappings;
                    using Neuralyzer::Entity::Lineage::MappingDescriptor;
                    using Neuralyzer::Entity::Lineage::StepRecipe;

                    std::optional<MappingDescriptor> composed;
                    if (!_minted_dst_ids.empty()) {
                        if (auto receipt = dst_ptr->deleteByEntityIdsWithReceipt(
                                    _minted_dst_ids, NotifyObservers::Yes)) {
                            composed = std::move(receipt).toMappingDescriptor();
                        }
                    }
                    for (TimeFrameInterval const & iv: _absorbed_dst_intervals) {
                        if (auto const r = dst_ptr->addEvent(iv)) {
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
                                        .operation_name = "Undo(CopyByEntityIds)",
                                        .params_json = toJson()}));
                    }
                    _minted_dst_ids.clear();
                    _absorbed_dst_intervals.clear();
                    _executed = false;
                    return CommandResult::ok({_params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support CopyByEntityIds");
                }
            },
            *var_opt);
}

}// namespace commands

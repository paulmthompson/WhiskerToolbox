/**
 * @file MoveByEntityIds.cpp
 * @brief Implementation of the MoveByEntityIds command
 */

#include "MoveByEntityIds.hpp"

#include "CommandProvenanceHelpers.hpp"
#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>

#include <type_traits>

namespace commands {

namespace {

[[nodiscard]] bool collectTargetEntityIds(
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

MoveByEntityIds::MoveByEntityIds(MoveByEntityIdsParams p)
    : _params(std::move(p)) {}

std::string MoveByEntityIds::commandName() const { return "MoveByEntityIds"; }

std::string MoveByEntityIds::toJson() const { return rfl::json::write(_params); }

bool MoveByEntityIds::isUndoable() const { return true; }

CommandResult MoveByEntityIds::execute(CommandContext const & ctx) {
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
    if (!collectTargetEntityIds(
                _params.entity_ids, _params.group_id, *ctx.data_manager, requested_ids, id_error)) {
        return CommandResult::error(id_error);
    }

    _moved_ids.clear();
    _original_src_times_by_id.clear();
    _src_container_id = src_cid;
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
                    "Cross-clock MoveByEntityIds requires non-empty source and destination TimeFrames");
        }
        return std::nullopt;
    };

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
                    if (!src_ptr->isStorageContiguous() || src_ptr->isLazy() ||
                        !dst_ptr->isStorageContiguous() || dst_ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot move entities to or from view or lazy storage");
                    }
                    std::shared_ptr<TimeFrame> src_tf;
                    std::shared_ptr<TimeFrame> dst_tf;
                    if (auto const clk_err = validate_cross_clock(src_tf, dst_tf)) {
                        return CommandResult::error(*clk_err);
                    }
                    if (src_cid == dst_cid || requested_ids.empty()) {
                        _executed = true;
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }

                    VersionedEntityId const src_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
                    VersionedEntityId const dst_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);
                    std::vector<EntityId> const src_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{src_ptr});
                    std::vector<EntityId> const dst_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});

                    if (!clocks_differ) {
                        std::unordered_set<EntityId> candidates;
                        for (EntityId const eid: requested_ids) {
                            if (src_ptr->getTimeByEntityId(eid).has_value()) {
                                candidates.insert(eid);
                            }
                        }
                        if (!candidates.empty()) {
                            src_ptr->moveByEntityIds(*dst_ptr, candidates, NotifyObservers::Yes);
                            for (EntityId const eid: candidates) {
                                if (dst_ptr->getTimeByEntityId(eid).has_value()) {
                                    _moved_ids.insert(eid);
                                }
                            }
                        }
                    } else {
                        std::unordered_map<EntityId, TimeFrameIndex> target_times;
                        std::unordered_map<EntityId, TimeFrameIndex> orig_src_times;
                        for (EntityId const eid: requested_ids) {
                            if (auto const src_t = src_ptr->getTimeByEntityId(eid)) {
                                TimeFrameIndex const dst_t =
                                        convert_time_index(*src_t, src_tf.get(), dst_tf.get());
                                target_times.emplace(eid, dst_t);
                                orig_src_times.emplace(eid, *src_t);
                            }
                        }
                        if (!target_times.empty()) {
                            src_ptr->moveByEntityIdsAtTimes(
                                    *dst_ptr, target_times, NotifyObservers::Yes);
                            for (auto const & [eid, src_t]: orig_src_times) {
                                if (dst_ptr->getTimeByEntityId(eid).has_value()) {
                                    _original_src_times_by_id.emplace(eid, src_t);
                                }
                            }
                        }
                    }
                    static_cast<void>(detail::commitPartitionTransferOpNode(
                            *ctx.data_manager,
                            src_before_vid,
                            src_before_ids,
                            dst_before_vid,
                            dst_before_ids,
                            src_clock_id,
                            dst_clock_id,
                            "MoveByEntityIds",
                            toJson()));
                    _executed = true;
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    auto dst_ptr = ctx.data_manager->getData<DigitalEventSeries>(dst_cid);
                    if (!src_ptr || !dst_ptr) {
                        return CommandResult::error("Source or destination data is null");
                    }
                    if (src_ptr->isView() || src_ptr->isLazy() || src_ptr->storesRelativeTimes() ||
                        dst_ptr->isView() || dst_ptr->isLazy() || dst_ptr->storesRelativeTimes()) {
                        return CommandResult::error(
                                "Cannot move events to or from view, lazy, or relative-time storage");
                    }
                    std::shared_ptr<TimeFrame> src_tf;
                    std::shared_ptr<TimeFrame> dst_tf;
                    if (auto const clk_err = validate_cross_clock(src_tf, dst_tf)) {
                        return CommandResult::error(*clk_err);
                    }
                    if (src_cid == dst_cid || requested_ids.empty()) {
                        _executed = true;
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }

                    VersionedEntityId const src_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
                    VersionedEntityId const dst_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);
                    std::vector<EntityId> const src_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{src_ptr});
                    std::vector<EntityId> const dst_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});

                    if (!clocks_differ) {
                        std::unordered_set<EntityId> candidates;
                        for (std::size_t i = 0U; i < src_ptr->size(); ++i) {
                            EntityId const eid = src_ptr->getStoredEntityId(i);
                            if (requested_ids.contains(eid)) {
                                candidates.insert(eid);
                            }
                        }
                        if (!candidates.empty()) {
                            src_ptr->moveByEntityIds(*dst_ptr, candidates, NotifyObservers::Yes);
                            for (std::size_t i = 0U; i < dst_ptr->size(); ++i) {
                                EntityId const eid = dst_ptr->getStoredEntityId(i);
                                if (candidates.contains(eid)) {
                                    _moved_ids.insert(eid);
                                }
                            }
                        }
                    } else {
                        std::unordered_map<EntityId, TimeFrameIndex> target_times;
                        std::unordered_map<EntityId, TimeFrameIndex> orig_src_times;
                        for (std::size_t i = 0U; i < src_ptr->size(); ++i) {
                            EntityId const eid = src_ptr->getStoredEntityId(i);
                            if (requested_ids.contains(eid)) {
                                TimeFrameIndex const src_t = src_ptr->getStoredEvent(i);
                                TimeFrameIndex const dst_t =
                                        convert_time_index(src_t, src_tf.get(), dst_tf.get());
                                target_times.emplace(eid, dst_t);
                                orig_src_times.emplace(eid, src_t);
                            }
                        }
                        if (!target_times.empty()) {
                            src_ptr->moveByEntityIdsAtTimes(
                                    *dst_ptr, target_times, NotifyObservers::Yes);
                            for (std::size_t i = 0U; i < dst_ptr->size(); ++i) {
                                EntityId const eid = dst_ptr->getStoredEntityId(i);
                                auto const it = orig_src_times.find(eid);
                                if (it != orig_src_times.end()) {
                                    _original_src_times_by_id.emplace(eid, it->second);
                                }
                            }
                        }
                    }
                    static_cast<void>(detail::commitPartitionTransferOpNode(
                            *ctx.data_manager,
                            src_before_vid,
                            src_before_ids,
                            dst_before_vid,
                            dst_before_ids,
                            src_clock_id,
                            dst_clock_id,
                            "MoveByEntityIds",
                            toJson()));
                    _executed = true;
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support MoveByEntityIds");
                }
            },
            *src_var);
}

CommandResult MoveByEntityIds::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("MoveByEntityIds::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    if (_moved_ids.empty() && _original_src_times_by_id.empty()) {
        _executed = false;
        return CommandResult::ok({_params.source_key, _params.destination_key});
    }

    EntityId const src_cid = ctx.data_manager->hasData(_src_container_id)
                                     ? _src_container_id
                                     : ctx.data_manager->resolveDataKey(_params.source_key);
    EntityId const dst_cid = ctx.data_manager->hasData(_dst_container_id)
                                     ? _dst_container_id
                                     : ctx.data_manager->resolveDataKey(_params.destination_key);
    if (!src_cid.isValid() || !dst_cid.isValid()) {
        return CommandResult::error("Source or destination container not found during undo");
    }

    auto dst_var = ctx.data_manager->getDataVariant(dst_cid);
    if (!dst_var) {
        return CommandResult::error("Destination container variant not found during undo");
    }

    return std::visit(
            [&](auto & dst_ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*dst_ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData> ||
                              std::is_same_v<DataT, DigitalEventSeries>) {
                    auto src_ptr = ctx.data_manager->getData<DataT>(src_cid);
                    if (!src_ptr || !dst_ptr) {
                        return CommandResult::error("Source or destination data is null during undo");
                    }
                    VersionedEntityId const dst_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);
                    VersionedEntityId const src_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
                    std::vector<EntityId> const dst_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                    std::vector<EntityId> const src_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{src_ptr});
                    EntityId const dst_clk = ctx.data_manager->getClockId(dst_cid);
                    EntityId const src_clk = ctx.data_manager->getClockId(src_cid);

                    if (!_original_src_times_by_id.empty()) {
                        dst_ptr->moveByEntityIdsAtTimes(
                                *src_ptr, _original_src_times_by_id, NotifyObservers::Yes);
                    } else {
                        dst_ptr->moveByEntityIds(*src_ptr, _moved_ids, NotifyObservers::Yes);
                    }
                    static_cast<void>(detail::commitPartitionTransferOpNode(
                            *ctx.data_manager,
                            dst_before_vid,
                            dst_before_ids,
                            src_before_vid,
                            src_before_ids,
                            dst_clk,
                            src_clk,
                            "Undo(MoveByEntityIds)",
                            toJson()));
                    _moved_ids.clear();
                    _original_src_times_by_id.clear();
                    _executed = false;
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support MoveByEntityIds");
                }
            },
            *dst_var);
}

}// namespace commands

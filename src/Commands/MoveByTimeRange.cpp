/**
 * @file MoveByTimeRange.cpp
 * @brief Implementation of the MoveByTimeRange command
 */

#include "MoveByTimeRange.hpp"

#include "Core/CommandContext.hpp"
#include "GetEntityIdsInRange.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

namespace commands {

MoveByTimeRange::MoveByTimeRange(MoveByTimeRangeParams p)
    : _params(std::move(p)) {}

std::string MoveByTimeRange::commandName() const { return "MoveByTimeRange"; }

std::string MoveByTimeRange::toJson() const { return rfl::json::write(_params); }

bool MoveByTimeRange::isUndoable() const { return true; }

CommandResult MoveByTimeRange::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("MoveByTimeRange requires CommandContext::data_manager");
    }

    EntityId const src_cid = ctx.data_manager->resolveDataKey(_params.source_key);
    EntityId const dst_cid = ctx.data_manager->resolveDataKey(_params.destination_key);
    auto src_var = ctx.data_manager->getDataVariant(_params.source_key);
    auto dst_var = ctx.data_manager->getDataVariant(_params.destination_key);
    if (!src_var || !dst_var) {
        return CommandResult::error("Key not found");
    }
    if (src_var->index() != dst_var->index()) {
        return CommandResult::error("Source and destination must be the same data type");
    }
    if (_params.start_frame > _params.end_frame) {
        return CommandResult::error("MoveByTimeRange requires start_frame <= end_frame");
    }

    _moved_ids.clear();
    _src_container_id = src_cid;
    _dst_container_id = dst_cid;

    auto const start = TimeFrameIndex(_params.start_frame);
    auto const end = TimeFrameIndex(_params.end_frame);

    return std::visit(
            [&](auto & src_ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*src_ptr)>;
                auto dst_ptr = ctx.data_manager->getData<DataT>(_params.destination_key);
                if (!src_ptr || !dst_ptr) {
                    return CommandResult::error("Source or destination data is null");
                }

                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (!src_ptr->isStorageContiguous() || src_ptr->isLazy() ||
                        !dst_ptr->isStorageContiguous() || dst_ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot move entities to or from view or lazy storage");
                    }
                    if (src_ptr.get() == dst_ptr.get()) {
                        _executed = true;
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }
                    auto const candidates = getEntityIdsInRange(*src_ptr, start, end);
                    if (!candidates.empty()) {
                        VersionedEntityId const src_before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
                        VersionedEntityId const dst_before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);
                        std::vector<EntityId> const src_before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{src_ptr});
                        std::vector<EntityId> const dst_before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});

                        src_ptr->moveByEntityIds(*dst_ptr, candidates, NotifyObservers::Yes);
                        for (EntityId const eid: candidates) {
                            if (eid.isValid() && dst_ptr->getTimeByEntityId(eid).has_value()) {
                                _moved_ids.insert(eid);
                            }
                        }
                        static_cast<void>(detail::commitPartitionTransferOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                src_before_ids,
                                dst_before_vid,
                                dst_before_ids,
                                ctx.data_manager->getClockId(src_cid),
                                ctx.data_manager->getClockId(dst_cid),
                                "MoveByTimeRange",
                                toJson()));
                    }
                    _executed = true;
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (src_ptr->isView() || src_ptr->isLazy() || src_ptr->storesRelativeTimes() ||
                        dst_ptr->isView() || dst_ptr->isLazy() || dst_ptr->storesRelativeTimes()) {
                        return CommandResult::error(
                                "Cannot move events to or from view, lazy, or relative-time storage");
                    }
                    if (src_ptr.get() == dst_ptr.get()) {
                        _executed = true;
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }
                    auto const candidates = getEntityIdsInRange(*src_ptr, start, end);
                    if (!candidates.empty()) {
                        VersionedEntityId const src_before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
                        VersionedEntityId const dst_before_vid =
                                detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);
                        std::vector<EntityId> const src_before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{src_ptr});
                        std::vector<EntityId> const dst_before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});

                        src_ptr->moveByEntityIds(*dst_ptr, candidates, NotifyObservers::Yes);
                        for (std::size_t i = 0U; i < dst_ptr->size(); ++i) {
                            EntityId const eid = dst_ptr->getStoredEntityId(i);
                            if (eid.isValid() && candidates.contains(eid)) {
                                _moved_ids.insert(eid);
                            }
                        }
                        static_cast<void>(detail::commitPartitionTransferOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                src_before_ids,
                                dst_before_vid,
                                dst_before_ids,
                                ctx.data_manager->getClockId(src_cid),
                                ctx.data_manager->getClockId(dst_cid),
                                "MoveByTimeRange",
                                toJson()));
                    }
                    _executed = true;
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support move operations");
                }
            },
            *src_var);
}

CommandResult MoveByTimeRange::undo(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("MoveByTimeRange::undo requires CommandContext::data_manager");
    }
    if (_moved_ids.empty()) {
        _executed = false;
        return CommandResult::ok({_params.source_key, _params.destination_key});
    }

    EntityId const src_cid = ctx.data_manager->hasData(_src_container_id)
                                     ? _src_container_id
                                     : ctx.data_manager->resolveDataKey(_params.source_key);
    EntityId const dst_cid = ctx.data_manager->hasData(_dst_container_id)
                                     ? _dst_container_id
                                     : ctx.data_manager->resolveDataKey(_params.destination_key);
    auto dst_var = dst_cid.isValid()
                           ? ctx.data_manager->getDataVariant(dst_cid)
                           : ctx.data_manager->getDataVariant(_params.destination_key);
    if (!dst_var) {
        return CommandResult::error("Destination key not found during undo");
    }

    return std::visit(
            [&](auto & dst_ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*dst_ptr)>;
                auto src_ptr = src_cid.isValid()
                                       ? ctx.data_manager->getData<DataT>(src_cid)
                                       : ctx.data_manager->getData<DataT>(_params.source_key);
                if (!src_ptr || !dst_ptr) {
                    return CommandResult::error("Source key not found during undo");
                }

                if constexpr (requires(DataT & s, DataT & d,
                                       std::unordered_set<EntityId> const & ids) {
                                  s.moveByEntityIds(d, ids, NotifyObservers::Yes);
                              }) {
                    EntityId const live_dst_cid =
                            dst_cid.isValid()
                                    ? dst_cid
                                    : ctx.data_manager->resolveDataKey(_params.destination_key);
                    EntityId const live_src_cid =
                            src_cid.isValid()
                                    ? src_cid
                                    : ctx.data_manager->resolveDataKey(_params.source_key);
                    VersionedEntityId const dst_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, live_dst_cid);
                    VersionedEntityId const src_before_vid =
                            detail::snapshotContainerVersion(*ctx.data_manager, live_src_cid);
                    std::vector<EntityId> const dst_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                    std::vector<EntityId> const src_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{src_ptr});

                    dst_ptr->moveByEntityIds(*src_ptr, _moved_ids, NotifyObservers::Yes);
                    static_cast<void>(detail::commitPartitionTransferOpNode(
                            *ctx.data_manager,
                            dst_before_vid,
                            dst_before_ids,
                            src_before_vid,
                            src_before_ids,
                            ctx.data_manager->getClockId(live_dst_cid),
                            ctx.data_manager->getClockId(live_src_cid),
                            "Undo(MoveByTimeRange)",
                            toJson()));
                    _moved_ids.clear();
                    _executed = false;
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support move operations");
                }
            },
            *dst_var);
}

}// namespace commands

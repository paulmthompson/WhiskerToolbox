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

                    using ElemT = std::conditional_t<
                            std::is_same_v<DataT, PointData>,
                            Point2D<float>,
                            std::conditional_t<std::is_same_v<DataT, LineData>, Line2D, Mask2D>>;

                    struct StagedCopy {
                        TimeFrameIndex dst_time{0};
                        ElemT payload;
                        std::size_t src_flat_idx{0U};
                    };
                    std::vector<StagedCopy> staged;
                    std::size_t src_idx = 0U;
                    for (auto const elem: src_ptr->elementsView()) {
                        if (requested_ids.contains(elem.id())) {
                            TimeFrameIndex const dst_t =
                                    clocks_differ
                                            ? convert_time_index(
                                                      elem.time(), src_tf.get(), dst_tf.get())
                                            : elem.time();
                            staged.push_back(StagedCopy{
                                    .dst_time = dst_t,
                                    .payload = elem.data(),
                                    .src_flat_idx = src_idx});
                        }
                        ++src_idx;
                    }

                    if (!staged.empty()) {
                        std::vector<EntityId> const dst_before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                        std::unordered_map<EntityId, std::size_t> dst_before_pos;
                        dst_before_pos.reserve(dst_before_ids.size());
                        for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                            dst_before_pos.emplace(dst_before_ids[s], s);
                        }

                        std::unordered_map<EntityId, std::size_t> minted_to_src_idx;
                        minted_to_src_idx.reserve(staged.size());
                        for (auto const & item: staged) {
                            EntityId const minted = dst_ptr->addAtTime(
                                    item.dst_time, item.payload, NotifyObservers::No);
                            if (minted.isValid()) {
                                _minted_dst_ids.insert(minted);
                                minted_to_src_idx.emplace(minted, item.src_flat_idx);
                            }
                        }
                        dst_ptr->notifyObservers();

                        std::vector<EntityId> const dst_after_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                        std::vector<std::pair<std::size_t, std::size_t>> copied_pairs;
                        std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
                        for (std::size_t d = 0U; d < dst_after_ids.size(); ++d) {
                            EntityId const eid = dst_after_ids[d];
                            if (auto const it_m = minted_to_src_idx.find(eid);
                                it_m != minted_to_src_idx.end()) {
                                copied_pairs.emplace_back(d, it_m->second);
                            } else if (auto const it_r = dst_before_pos.find(eid);
                                       it_r != dst_before_pos.end()) {
                                retained_pairs.emplace_back(d, it_r->second);
                            }
                        }
                        static_cast<void>(detail::commitCopyElementsOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                dst_before_vid,
                                src_clock_id,
                                dst_clock_id,
                                copied_pairs,
                                {},
                                retained_pairs,
                                {},
                                "CopyByEntityIds",
                                toJson()));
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

                    std::unordered_map<EntityId, std::size_t> dst_before_pos;
                    std::unordered_set<std::int64_t> occupied_dst_frames;
                    dst_before_pos.reserve(dst_ptr->size());
                    occupied_dst_frames.reserve(dst_ptr->size());
                    for (std::size_t s = 0U; s < dst_ptr->size(); ++s) {
                        dst_before_pos.emplace(dst_ptr->getStoredEntityId(s), s);
                        occupied_dst_frames.insert(dst_ptr->getStoredEvent(s).getValue());
                    }

                    struct StagedEvent {
                        TimeFrameIndex dst_time{0};
                        std::size_t src_flat_idx{0U};
                    };
                    std::vector<StagedEvent> staged;
                    std::unordered_map<std::int64_t, std::size_t> claimed_time_to_src_idx;
                    if (src_ptr->isView() || src_ptr->isLazy()) {
                        auto const mat = src_ptr->materialize();
                        for (std::size_t s = 0U; s < mat->size(); ++s) {
                            // View/lazy events preserve source EntityIds in view()
                        }
                        std::size_t s = 0U;
                        for (auto const ev: src_ptr->view()) {
                            if (requested_ids.contains(ev.id())) {
                                // Resolve stored frame via materialized copy at matching ordinal s
                                TimeFrameIndex const src_t = mat->getStoredEvent(s);
                                TimeFrameIndex const dst_t =
                                        clocks_differ
                                                ? convert_time_index(
                                                          src_t, src_tf.get(), dst_tf.get())
                                                : src_t;
                                if (occupied_dst_frames.insert(dst_t.getValue()).second) {
                                    staged.push_back(
                                            StagedEvent{.dst_time = dst_t, .src_flat_idx = s});
                                    claimed_time_to_src_idx.emplace(dst_t.getValue(), s);
                                }
                            }
                            ++s;
                        }
                    } else {
                        for (std::size_t s = 0U; s < src_ptr->size(); ++s) {
                            if (requested_ids.contains(src_ptr->getStoredEntityId(s))) {
                                TimeFrameIndex const src_t = src_ptr->getStoredEvent(s);
                                TimeFrameIndex const dst_t =
                                        clocks_differ
                                                ? convert_time_index(
                                                          src_t, src_tf.get(), dst_tf.get())
                                                : src_t;
                                if (occupied_dst_frames.insert(dst_t.getValue()).second) {
                                    staged.push_back(
                                            StagedEvent{.dst_time = dst_t, .src_flat_idx = s});
                                    claimed_time_to_src_idx.emplace(dst_t.getValue(), s);
                                }
                            }
                        }
                    }

                    if (!staged.empty()) {
                        for (auto const & item: staged) {
                            dst_ptr->addEvent(item.dst_time);
                        }
                        std::vector<std::pair<std::size_t, std::size_t>> copied_pairs;
                        std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
                        for (std::size_t d = 0U; d < dst_ptr->size(); ++d) {
                            EntityId const eid = dst_ptr->getStoredEntityId(d);
                            if (auto const it_r = dst_before_pos.find(eid);
                                it_r != dst_before_pos.end()) {
                                retained_pairs.emplace_back(d, it_r->second);
                            } else {
                                _minted_dst_ids.insert(eid);
                                TimeFrameIndex const t = dst_ptr->getStoredEvent(d);
                                if (auto const it_c = claimed_time_to_src_idx.find(t.getValue());
                                    it_c != claimed_time_to_src_idx.end()) {
                                    copied_pairs.emplace_back(d, it_c->second);
                                }
                            }
                        }
                        static_cast<void>(detail::commitCopyElementsOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                dst_before_vid,
                                src_clock_id,
                                dst_clock_id,
                                copied_pairs,
                                {},
                                retained_pairs,
                                {},
                                "CopyByEntityIds",
                                toJson()));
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

                    struct StagedInterval {
                        TimeFrameInterval dst_iv{TimeFrameIndex{0}, TimeFrameIndex{0}};
                        std::size_t src_flat_idx{0U};
                    };
                    std::vector<StagedInterval> staged;
                    auto stage_interval = [&](TimeFrameInterval const & raw_iv, std::size_t s) {
                        TimeFrameInterval dst_iv = raw_iv;
                        if (clocks_differ) {
                            dst_iv.start =
                                    convert_time_index(raw_iv.start, src_tf.get(), dst_tf.get());
                            dst_iv.end =
                                    convert_time_index(raw_iv.end, src_tf.get(), dst_tf.get());
                            if (dst_iv.end < dst_iv.start) {
                                std::swap(dst_iv.start, dst_iv.end);
                            }
                        }
                        staged.push_back(StagedInterval{.dst_iv = dst_iv, .src_flat_idx = s});
                    };

                    if (src_ptr->isView() || src_ptr->isLazy()) {
                        auto const mat = src_ptr->materialize();
                        std::size_t s = 0U;
                        for (auto const iv_elem: src_ptr->view()) {
                            if (requested_ids.contains(iv_elem.id()) && s < mat->size()) {
                                stage_interval(mat->getStoredInterval(s), s);
                            }
                            ++s;
                        }
                    } else {
                        for (std::size_t s = 0U; s < src_ptr->size(); ++s) {
                            if (requested_ids.contains(src_ptr->getStoredEntityId(s))) {
                                stage_interval(src_ptr->getStoredInterval(s), s);
                            }
                        }
                    }

                    if (!staged.empty()) {
                        std::vector<EntityId> const dst_before_ids =
                                detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                        std::vector<TimeFrameInterval> const dst_before_ivs =
                                detail::snapshotStoredIntervals(*dst_ptr);
                        std::unordered_map<EntityId, std::size_t> dst_before_pos;
                        dst_before_pos.reserve(dst_before_ids.size());
                        for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                            dst_before_pos.emplace(dst_before_ids[s], s);
                        }

                        for (auto const & item: staged) {
                            dst_ptr->addEvent(item.dst_iv);
                        }

                        std::unordered_set<EntityId> dst_after_set;
                        dst_after_set.reserve(dst_ptr->size());
                        for (std::size_t d = 0U; d < dst_ptr->size(); ++d) {
                            dst_after_set.insert(dst_ptr->getStoredEntityId(d));
                        }
                        for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                            if (!dst_after_set.contains(dst_before_ids[s])) {
                                _absorbed_dst_intervals.push_back(dst_before_ivs[s]);
                            }
                        }

                        using Neuralyzer::Entity::Lineage::SparseIndexOutlier;
                        std::vector<std::pair<std::size_t, std::size_t>> copied_pairs;
                        std::vector<SparseIndexOutlier> copied_outliers;
                        std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
                        std::vector<SparseIndexOutlier> absorbed_outliers;
                        std::vector<bool> staged_claimed(staged.size(), false);

                        for (std::size_t d = 0U; d < dst_ptr->size(); ++d) {
                            EntityId const eid = dst_ptr->getStoredEntityId(d);
                            TimeFrameInterval const after_iv = dst_ptr->getStoredInterval(d);
                            auto const it_r = dst_before_pos.find(eid);
                            if (it_r != dst_before_pos.end() &&
                                dst_before_ivs[it_r->second] == after_iv) {
                                retained_pairs.emplace_back(d, it_r->second);
                                continue;
                            }

                            _minted_dst_ids.insert(eid);
                            if (it_r != dst_before_pos.end()) {
                                _absorbed_dst_intervals.push_back(dst_before_ivs[it_r->second]);
                            }

                            if (dst_ptr->layout() == IntervalLayout::Overlapping) {
                                for (std::size_t k = 0U; k < staged.size(); ++k) {
                                    if (!staged_claimed[k] && staged[k].dst_iv == after_iv) {
                                        staged_claimed[k] = true;
                                        copied_pairs.emplace_back(d, staged[k].src_flat_idx);
                                        break;
                                    }
                                }
                            } else {
                                std::vector<std::size_t> matching_src;
                                for (auto const & item: staged) {
                                    if (item.dst_iv.start <= after_iv.end &&
                                        after_iv.start <= item.dst_iv.end) {
                                        matching_src.push_back(item.src_flat_idx);
                                    }
                                }
                                bool any_absorbed_here = false;
                                if (it_r != dst_before_pos.end()) {
                                    any_absorbed_here = true;
                                    absorbed_outliers.push_back(SparseIndexOutlier{
                                            .dst_idx = d,
                                            .src_idx = it_r->second});
                                }
                                for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                                    if (!dst_after_set.contains(dst_before_ids[s]) &&
                                        dst_before_ivs[s].start <= after_iv.end &&
                                        after_iv.start <= dst_before_ivs[s].end) {
                                        any_absorbed_here = true;
                                        absorbed_outliers.push_back(SparseIndexOutlier{
                                                .dst_idx = d,
                                                .src_idx = s});
                                    }
                                }
                                if (matching_src.size() == 1U && !any_absorbed_here) {
                                    copied_pairs.emplace_back(d, matching_src.front());
                                } else {
                                    for (std::size_t const s_idx: matching_src) {
                                        copied_outliers.push_back(SparseIndexOutlier{
                                                .dst_idx = d,
                                                .src_idx = s_idx});
                                    }
                                }
                            }
                        }

                        static_cast<void>(detail::commitCopyElementsOpNode(
                                *ctx.data_manager,
                                src_before_vid,
                                dst_before_vid,
                                src_clock_id,
                                dst_clock_id,
                                copied_pairs,
                                copied_outliers,
                                retained_pairs,
                                absorbed_outliers,
                                "CopyByEntityIds",
                                toJson()));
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

/**
 * @file CopyByTimeRange.cpp
 * @brief Implementation of the CopyByTimeRange command
 */

#include "CopyByTimeRange.hpp"

#include "Core/CommandContext.hpp"
#include "GetEntityIdsInRange.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace commands {

CopyByTimeRange::CopyByTimeRange(CopyByTimeRangeParams p)
    : _params(std::move(p)) {}

std::string CopyByTimeRange::commandName() const { return "CopyByTimeRange"; }

std::string CopyByTimeRange::toJson() const { return rfl::json::write(_params); }

CommandResult CopyByTimeRange::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("CopyByTimeRange requires CommandContext::data_manager");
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
        return CommandResult::error("CopyByTimeRange requires start_frame <= end_frame");
    }

    auto const start = TimeFrameIndex(_params.start_frame);
    auto const end = TimeFrameIndex(_params.end_frame);
    VersionedEntityId const src_before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
    VersionedEntityId const dst_before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, dst_cid);
    EntityId const src_clock_id = ctx.data_manager->getClockId(src_cid);
    EntityId const dst_clock_id = ctx.data_manager->getClockId(dst_cid);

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
                    if (!dst_ptr->isStorageContiguous() || dst_ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot copy entities into view or lazy storage");
                    }
                    auto const ids = getEntityIdsInRange(*src_ptr, start, end);
                    if (ids.empty()) {
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }

                    using ElemT = std::conditional_t<
                            std::is_same_v<DataT, PointData>,
                            Point2D<float>,
                            std::conditional_t<std::is_same_v<DataT, LineData>, Line2D, Mask2D>>;
                    struct StagedCopy {
                        TimeFrameIndex time{0};
                        ElemT payload;
                        std::size_t src_flat_idx{0U};
                    };
                    std::vector<StagedCopy> staged;
                    std::size_t src_idx = 0U;
                    for (auto const elem: src_ptr->elementsView()) {
                        if (ids.contains(elem.id())) {
                            staged.push_back(StagedCopy{
                                    .time = elem.time(),
                                    .payload = elem.data(),
                                    .src_flat_idx = src_idx});
                        }
                        ++src_idx;
                    }

                    std::vector<EntityId> const dst_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                    std::unordered_map<EntityId, std::size_t> dst_before_pos;
                    dst_before_pos.reserve(dst_before_ids.size());
                    for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                        dst_before_pos.emplace(dst_before_ids[s], s);
                    }

                    std::unordered_map<EntityId, std::size_t> minted_to_src;
                    minted_to_src.reserve(staged.size());
                    for (auto const & item: staged) {
                        EntityId const minted = dst_ptr->addAtTime(
                                item.time, item.payload, NotifyObservers::No);
                        if (minted.isValid()) {
                            minted_to_src.emplace(minted, item.src_flat_idx);
                        }
                    }
                    dst_ptr->notifyObservers();

                    std::vector<EntityId> const dst_after_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                    std::vector<std::pair<std::size_t, std::size_t>> copied_pairs;
                    std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
                    for (std::size_t d = 0U; d < dst_after_ids.size(); ++d) {
                        EntityId const eid = dst_after_ids[d];
                        if (auto const it_m = minted_to_src.find(eid);
                            it_m != minted_to_src.end()) {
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
                            "CopyByTimeRange",
                            toJson()));
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (src_ptr->storesRelativeTimes() || dst_ptr->isView() ||
                        dst_ptr->isLazy() || dst_ptr->storesRelativeTimes()) {
                        return CommandResult::error(
                                "Cannot copy events to or from view, lazy, or relative-time storage");
                    }
                    auto const ids = getEntityIdsInRange(*src_ptr, start, end);
                    if (ids.empty()) {
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }

                    std::unordered_map<EntityId, std::size_t> dst_before_pos;
                    std::unordered_set<std::int64_t> occupied_dst_frames;
                    dst_before_pos.reserve(dst_ptr->size());
                    occupied_dst_frames.reserve(dst_ptr->size());
                    for (std::size_t s = 0U; s < dst_ptr->size(); ++s) {
                        dst_before_pos.emplace(dst_ptr->getStoredEntityId(s), s);
                        occupied_dst_frames.insert(dst_ptr->getStoredEvent(s).getValue());
                    }

                    std::unordered_map<std::int64_t, std::size_t> claimed_time_to_src;
                    auto const mat_src = (src_ptr->isView() || src_ptr->isLazy())
                                                 ? src_ptr->materialize()
                                                 : src_ptr;
                    std::size_t s = 0U;
                    for (auto const ev: src_ptr->view()) {
                        if (ids.contains(ev.id()) && s < mat_src->size()) {
                            TimeFrameIndex const t = mat_src->getStoredEvent(s);
                            if (occupied_dst_frames.insert(t.getValue()).second) {
                                claimed_time_to_src.emplace(t.getValue(), s);
                            }
                        }
                        ++s;
                    }

                    src_ptr->copyByEntityIds(*dst_ptr, ids, NotifyObservers::Yes);

                    std::vector<std::pair<std::size_t, std::size_t>> copied_pairs;
                    std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
                    for (std::size_t d = 0U; d < dst_ptr->size(); ++d) {
                        EntityId const eid = dst_ptr->getStoredEntityId(d);
                        if (auto const it_r = dst_before_pos.find(eid);
                            it_r != dst_before_pos.end()) {
                            retained_pairs.emplace_back(d, it_r->second);
                        } else if (auto const it_c = claimed_time_to_src.find(
                                           dst_ptr->getStoredEvent(d).getValue());
                                   it_c != claimed_time_to_src.end()) {
                            copied_pairs.emplace_back(d, it_c->second);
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
                            "CopyByTimeRange",
                            toJson()));
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (dst_ptr->isView() || dst_ptr->isLazy()) {
                        return CommandResult::error(
                                "Cannot copy intervals into view or lazy storage");
                    }
                    auto const ids = getEntityIdsInRange(*src_ptr, start, end);
                    if (ids.empty()) {
                        return CommandResult::ok({_params.source_key, _params.destination_key});
                    }

                    std::vector<EntityId> const dst_before_ids =
                            detail::snapshotOrderedDiscreteIds(DataTypeVariant{dst_ptr});
                    std::vector<TimeFrameInterval> const dst_before_ivs =
                            detail::snapshotStoredIntervals(*dst_ptr);
                    std::unordered_map<EntityId, std::size_t> dst_before_pos;
                    dst_before_pos.reserve(dst_before_ids.size());
                    for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                        dst_before_pos.emplace(dst_before_ids[s], s);
                    }

                    std::vector<std::pair<TimeFrameInterval, std::size_t>> staged;
                    auto const mat_src = (src_ptr->isView() || src_ptr->isLazy())
                                                 ? src_ptr->materialize()
                                                 : src_ptr;
                    std::size_t s_idx = 0U;
                    for (auto const iv_elem: src_ptr->view()) {
                        if (ids.contains(iv_elem.id()) && s_idx < mat_src->size()) {
                            staged.emplace_back(mat_src->getStoredInterval(s_idx), s_idx);
                        }
                        ++s_idx;
                    }

                    src_ptr->copyByEntityIds(*dst_ptr, ids, NotifyObservers::Yes);

                    std::unordered_set<EntityId> dst_after_set;
                    for (std::size_t d = 0U; d < dst_ptr->size(); ++d) {
                        dst_after_set.insert(dst_ptr->getStoredEntityId(d));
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
                        if (dst_ptr->layout() == IntervalLayout::Overlapping) {
                            for (std::size_t k = 0U; k < staged.size(); ++k) {
                                if (!staged_claimed[k] && staged[k].first == after_iv) {
                                    staged_claimed[k] = true;
                                    copied_pairs.emplace_back(d, staged[k].second);
                                    break;
                                }
                            }
                        } else {
                            std::vector<std::size_t> matching_src;
                            for (auto const & [st_iv, st_s]: staged) {
                                if (st_iv.start <= after_iv.end && after_iv.start <= st_iv.end) {
                                    matching_src.push_back(st_s);
                                }
                            }
                            bool any_absorbed = false;
                            if (it_r != dst_before_pos.end()) {
                                any_absorbed = true;
                                absorbed_outliers.push_back(
                                        SparseIndexOutlier{.dst_idx = d, .src_idx = it_r->second});
                            }
                            for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
                                if (!dst_after_set.contains(dst_before_ids[s]) &&
                                    dst_before_ivs[s].start <= after_iv.end &&
                                    after_iv.start <= dst_before_ivs[s].end) {
                                    any_absorbed = true;
                                    absorbed_outliers.push_back(
                                            SparseIndexOutlier{.dst_idx = d, .src_idx = s});
                                }
                            }
                            if (matching_src.size() == 1U && !any_absorbed) {
                                copied_pairs.emplace_back(d, matching_src.front());
                            } else {
                                for (std::size_t const ms: matching_src) {
                                    copied_outliers.push_back(
                                            SparseIndexOutlier{.dst_idx = d, .src_idx = ms});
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
                            "CopyByTimeRange",
                            toJson()));
                    return CommandResult::ok({_params.source_key, _params.destination_key});
                } else {
                    return CommandResult::error("Data type does not support copy operations");
                }
            },
            *src_var);
}

}// namespace commands

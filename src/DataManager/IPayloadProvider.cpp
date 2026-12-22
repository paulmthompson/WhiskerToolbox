/**
 * @file IPayloadProvider.cpp
 * @brief Container-authoritative coordinate, timestamp, flat-index, and root-EntityId resolution
 *        implementations on `IPayloadProvider` (shared by `DataManager` and `OverlayPayloadProvider`).
 */
#include "IPayloadProvider.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace {

[[nodiscard]] std::optional<TimeFrameIndex> findDiscreteElementFrameInPayload(
        DataTypeVariant const & payload,
        EntityId element_id,
        std::shared_ptr<TimeFrame> * out_fallback_tf = nullptr) {
    return std::visit(
            [element_id, out_fallback_tf](auto const & ptr) -> std::optional<TimeFrameIndex> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData> ||
                              std::is_same_v<DataT, DigitalEventSeries>) {
                    if (out_fallback_tf != nullptr) {
                        *out_fallback_tf = ptr->getTimeFrame();
                    }
                    return ptr->findTimeByEntityId(element_id);
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (out_fallback_tf != nullptr) {
                        *out_fallback_tf = ptr->getTimeFrame();
                    }
                    return ptr->findStartTimeByEntityId(element_id);
                } else {
                    return std::nullopt;
                }
            },
            payload);
}

struct VersionedFlatPairHashLocal {
    [[nodiscard]] std::size_t operator()(
            std::pair<VersionedEntityId, std::size_t> const & p) const noexcept {
        std::size_t const h1 = std::hash<VersionedEntityId>{}(p.first);
        std::size_t const h2 = std::hash<std::size_t>{}(p.second);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};

[[nodiscard]] std::optional<TimeFrameIndex> findFrameAtFlatIndexInPayload(
        DataTypeVariant const & payload,
        std::size_t flat_index) {
    return std::visit(
            [flat_index](auto const & ptr) -> std::optional<TimeFrameIndex> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const elems = ptr->elements();
                    if (flat_index < elems.size()) {
                        return elems[flat_index].time();
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, RaggedAnalogTimeSeries>) {
                    auto const elems = ptr->elements();
                    if (flat_index < elems.size()) {
                        return elems[flat_index].first;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, AnalogTimeSeries>) {
                    if (ptr->getTimeStorage() && flat_index < ptr->getNumSamples()) {
                        return ptr->getTimeStorage()->getTimeFrameIndexAt(flat_index);
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (!ptr->storesRelativeTimes() && flat_index < ptr->size()) {
                        return ptr->getStoredEvent(flat_index);
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (flat_index < ptr->size()) {
                        return ptr->getStoredInterval(flat_index).start;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    if (ptr->rows().type() == RowType::TimeFrameIndex &&
                        ptr->rows().timeStoragePtr() &&
                        flat_index < ptr->numRows()) {
                        return ptr->rows().timeStoragePtr()->getTimeFrameIndexAt(flat_index);
                    }
                    if (ptr->rows().type() == RowType::Interval &&
                        flat_index < ptr->rows().intervals().size()) {
                        return ptr->rows().intervals()[flat_index].start;
                    }
                    return std::nullopt;
                } else {
                    return std::nullopt;
                }
            },
            payload);
}

void collectAllFlatIndicesAtFrameInPayload(
        DataTypeVariant const & payload,
        TimeFrameIndex frame,
        std::vector<std::size_t> & out_indices) {
    out_indices.clear();
    std::visit(
            [frame, &out_indices](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const elems = ptr->elements();
                    auto const it = std::ranges::lower_bound(
                            elems, frame, {}, [](auto const & e) { return e.time(); });
                    for (auto cur = it; cur != elems.end() && (*cur).time() == frame; ++cur) {
                        out_indices.push_back(static_cast<std::size_t>(cur - elems.begin()));
                    }
                } else if constexpr (std::is_same_v<DataT, RaggedAnalogTimeSeries>) {
                    auto const elems = ptr->elements();
                    auto const it = std::ranges::lower_bound(
                            elems, frame, {}, [](auto const & e) { return e.first; });
                    for (auto cur = it; cur != elems.end() && (*cur).first == frame; ++cur) {
                        out_indices.push_back(static_cast<std::size_t>(cur - elems.begin()));
                    }
                } else if constexpr (std::is_same_v<DataT, AnalogTimeSeries>) {
                    if (ptr->getTimeStorage()) {
                        if (auto const pos =
                                    ptr->getTimeStorage()->findArrayPositionForTimeIndex(frame)) {
                            out_indices.push_back(*pos);
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (!ptr->storesRelativeTimes()) {
                        std::size_t lo = 0U;
                        std::size_t hi = ptr->size();
                        while (lo < hi) {
                            std::size_t const mid = lo + (hi - lo) / 2U;
                            if (ptr->getStoredEvent(mid) < frame) {
                                lo = mid + 1U;
                            } else {
                                hi = mid;
                            }
                        }
                        for (std::size_t pos = lo;
                             pos < ptr->size() && ptr->getStoredEvent(pos) == frame;
                             ++pos) {
                            out_indices.push_back(pos);
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto const [lo, hi] = ptr->getStoredOverlappingRange(frame, frame);
                    for (std::size_t pos = lo; pos < hi; ++pos) {
                        TimeFrameInterval const iv = ptr->getStoredInterval(pos);
                        if (iv.start <= frame && frame <= iv.end) {
                            out_indices.push_back(pos);
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    if (ptr->rows().type() == RowType::TimeFrameIndex &&
                        ptr->rows().timeStoragePtr()) {
                        if (auto const pos =
                                    ptr->rows().timeStoragePtr()->findArrayPositionForTimeIndex(
                                            frame)) {
                            out_indices.push_back(*pos);
                        }
                    }
                }
            },
            payload);
}

[[nodiscard]] std::vector<EntityId> resolveFlatElementToRootIdsImpl(
        IPayloadProvider const & provider,
        EntityRegistry const & reg,
        VersionedEntityId start_container,
        std::size_t start_flat_index,
        std::optional<TimeFrameIndex> known_start_frame = std::nullopt) {
    using namespace Neuralyzer::Entity::Lineage;
    VersionedEntityId const norm_start =
            (start_container.version == 0U)
                    ? reg.versionedId(start_container.id)
                    : start_container;
    if (!norm_start.isValid()) {
        return {};
    }

    struct QueueItem {
        VersionedEntityId vid{};
        std::size_t flat_idx{0U};
        EntityId carried_eid{0};
    };

    std::vector<QueueItem> queue;
    queue.push_back(QueueItem{
            .vid = norm_start,
            .flat_idx = start_flat_index,
            .carried_eid = EntityId{0}});
    std::unordered_set<std::pair<VersionedEntityId, std::size_t>, VersionedFlatPairHashLocal>
            visited;
    visited.emplace(norm_start, start_flat_index);

    std::vector<EntityId> out;
    std::unordered_set<EntityId> seen_entities;
    std::vector<std::size_t> src_indices;

    auto is_partition_transfer_step = [](std::span<StepRecipe const> steps) noexcept -> bool {
        if (steps.empty()) {
            return false;
        }
        std::string_view const name = steps.front().operation_name;
        return name == "MoveByEntityIds" ||
               name == "Undo(MoveByEntityIds)" ||
               name == "MoveByTimeRange" ||
               name == "Undo(MoveByTimeRange)";
    };

    auto is_run_preserved_in_map = [](MappingDescriptor const & mapping,
                                      std::size_t dst_idx) noexcept -> bool {
        if (std::holds_alternative<AffineBijection1To1>(mapping) ||
            std::holds_alternative<BitmaskSurvivor1To1>(mapping)) {
            return true;
        }
        if (auto const * pm = std::get_if<PiecewiseRunMap>(&mapping)) {
            for (ContiguousIndexRun const & run: pm->runs()) {
                if (dst_idx >= run.dst_start && dst_idx < run.dst_start + run.count) {
                    return true;
                }
            }
        }
        return false;
    };

    for (std::size_t head = 0U; head < queue.size(); ++head) {
        auto const [curr_vid, curr_idx, carried_eid] = queue[head];
        EntityId const live_here = provider.resolveEntityIdAtFlatIndex(curr_vid, curr_idx);
        EntityId const known_here = live_here.isValid() ? live_here : carried_eid;

        auto const op_opt = reg.findProducerOp(curr_vid);
        if (!op_opt.has_value()) {
            if (known_here.isValid() && seen_entities.insert(known_here).second) {
                out.push_back(known_here);
            }
            continue;
        }

        bool found_target_edge = false;
        bool mapped_any_upstream = false;
        bool const is_transfer_op = is_partition_transfer_step(op_opt->steps);

        for (OpOutputEdge const & out_edge: op_opt->outputs) {
            if (out_edge.target != curr_vid) {
                continue;
            }
            found_target_edge = true;
            src_indices.clear();
            bool const mapped_by_index =
                    tryMapDstToSrcIndices(out_edge.mapping, curr_idx, src_indices);
            if (mapped_by_index) {
                if (src_indices.empty()) {
                    continue;
                }
                mapped_any_upstream = true;
                bool const preserves_same_container_id =
                        is_run_preserved_in_map(out_edge.mapping, curr_idx);
                for (OpInputEdge const & in_edge: op_opt->inputs) {
                    if (in_edge.kind != OpInputKind::DataContainer) {
                        continue;
                    }
                    if (out_edge.mapping_input_slot != kAllElementInputSlots &&
                        in_edge.input_slot_idx != out_edge.mapping_input_slot) {
                        continue;
                    }
                    bool const carry_id =
                            src_indices.size() == 1U &&
                            (is_transfer_op ||
                             (in_edge.source.id == curr_vid.id && preserves_same_container_id));
                    EntityId const next_carried = carry_id ? known_here : EntityId{0};
                    for (std::size_t const src_idx: src_indices) {
                        std::pair<VersionedEntityId, std::size_t> const next_key{
                                in_edge.source, src_idx};
                        if (visited.insert(next_key).second) {
                            queue.push_back(QueueItem{
                                    .vid = in_edge.source,
                                    .flat_idx = src_idx,
                                    .carried_eid = next_carried});
                        }
                    }
                }
                continue;
            }

            auto const * tg = std::get_if<TimeGroupedMapping>(&out_edge.mapping);
            if (tg == nullptr) {
                continue;
            }

            if (tg->kind == TimeGroupKind::AllToOneByTime && !tg->retained_src_frame_rle.empty()) {
                std::size_t frame_cursor = 0U;
                std::size_t flat_cursor = 0U;
                for (RleFrameBoundary const & run: tg->retained_src_frame_rle) {
                    if (run.frame_run_length == 0U || run.elements_per_frame == 0U) {
                        continue;
                    }
                    auto const run_frames = static_cast<std::size_t>(run.frame_run_length);
                    auto const per_frame = static_cast<std::size_t>(run.elements_per_frame);
                    if (curr_idx < frame_cursor + run_frames) {
                        std::size_t const local_frame = curr_idx - frame_cursor;
                        std::size_t const begin_idx = flat_cursor + local_frame * per_frame;
                        for (std::size_t k = 0U; k < per_frame; ++k) {
                            src_indices.push_back(begin_idx + k);
                        }
                        break;
                    }
                    frame_cursor += run_frames;
                    flat_cursor += run_frames * per_frame;
                }
                if (!src_indices.empty()) {
                    mapped_any_upstream = true;
                }
                for (OpInputEdge const & in_edge: op_opt->inputs) {
                    if (in_edge.kind != OpInputKind::DataContainer) {
                        continue;
                    }
                    if (out_edge.mapping_input_slot != kAllElementInputSlots &&
                        in_edge.input_slot_idx != out_edge.mapping_input_slot) {
                        continue;
                    }
                    for (std::size_t const src_idx: src_indices) {
                        std::pair<VersionedEntityId, std::size_t> const next_key{
                                in_edge.source, src_idx};
                        if (visited.insert(next_key).second) {
                            queue.push_back(QueueItem{
                                    .vid = in_edge.source,
                                    .flat_idx = src_idx,
                                    .carried_eid = EntityId{0}});
                        }
                    }
                }
                continue;
            }

            // Live payload frame-grouped fallback when retained_src_frame_rle is empty
            std::optional<TimeFrameIndex> frame_opt =
                    (head == 0U && known_start_frame.has_value()) ? known_start_frame
                                                                  : std::nullopt;
            if (!frame_opt.has_value()) {
                if (auto const curr_pay = provider.getPayload(curr_vid)) {
                    frame_opt = findFrameAtFlatIndexInPayload(*curr_pay, curr_idx);
                }
            }
            if (!frame_opt.has_value()) {
                continue;
            }

            for (OpInputEdge const & in_edge: op_opt->inputs) {
                if (in_edge.kind != OpInputKind::DataContainer) {
                    continue;
                }
                if (out_edge.mapping_input_slot != kAllElementInputSlots &&
                    in_edge.input_slot_idx != out_edge.mapping_input_slot) {
                    continue;
                }
                if (auto const src_pay = provider.getPayload(in_edge.source)) {
                    collectAllFlatIndicesAtFrameInPayload(*src_pay, *frame_opt, src_indices);
                    if (!src_indices.empty()) {
                        mapped_any_upstream = true;
                    }
                    for (std::size_t const src_idx: src_indices) {
                        std::pair<VersionedEntityId, std::size_t> const next_key{
                                in_edge.source, src_idx};
                        if (visited.insert(next_key).second) {
                            queue.push_back(QueueItem{
                                    .vid = in_edge.source,
                                    .flat_idx = src_idx,
                                    .carried_eid = EntityId{0}});
                        }
                    }
                }
            }
        }

        if (!found_target_edge ||
            (!mapped_any_upstream &&
             !op_opt->steps.empty() &&
             (op_opt->steps.front().operation_name == "AddInterval" ||
              op_opt->steps.front().operation_name == "SetEventAtTime" ||
              op_opt->steps.front().operation_name == "FlipEventAtTime" ||
              op_opt->steps.front().operation_name == "Undo(DeleteByEntityIds)" ||
              op_opt->steps.front().operation_name == "Undo(CopyByEntityIds)"))) {
            if (known_here.isValid() && seen_entities.insert(known_here).second) {
                out.push_back(known_here);
            }
        }
    }

    return out;
}

}// namespace

std::shared_ptr<TimeFrame> IPayloadProvider::getClock(VersionedEntityId clock_rev) const {
    auto tf = getClock(clock_rev.id);
    if (!tf) {
        return nullptr;
    }
    if (clock_rev.version != 0U && tf->version() != clock_rev.version) {
        return nullptr;
    }
    return tf;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::optional<DiscreteElementLogicalCoord> IPayloadProvider::describeLiveElement(
        EntityId owner_container_id,
        EntityId element_id) const {
    if (!owner_container_id.isValid() || !element_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }
    return std::visit(
            [element_id](auto const & ptr) -> std::optional<DiscreteElementLogicalCoord> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const frame_opt = ptr->findTimeByEntityId(element_id);
                    if (!frame_opt.has_value()) {
                        return std::nullopt;
                    }
                    std::int32_t ordinal = 0;
                    for (EntityId const sib_id: ptr->getEntityIdsAtTime(*frame_opt)) {
                        if (sib_id == element_id) {
                            return DiscreteElementLogicalCoord{
                                    .storage_frame_index = *frame_opt,
                                    .local_index = ordinal};
                        }
                        ++ordinal;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    auto const frame_opt = ptr->findTimeByEntityId(element_id);
                    if (!frame_opt.has_value()) {
                        return std::nullopt;
                    }
                    return DiscreteElementLogicalCoord{
                            .storage_frame_index = *frame_opt,
                            .local_index = 0};
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto const iv_opt = ptr->findStoredIntervalByEntityId(element_id);
                    if (!iv_opt.has_value()) {
                        return std::nullopt;
                    }
                    std::size_t const n = ptr->size();
                    std::size_t lo = 0U;
                    std::size_t hi = n;
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredInterval(mid).start < iv_opt->start) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    for (std::size_t pos = lo;
                         pos < n && ptr->getStoredInterval(pos).start == iv_opt->start;
                         ++pos) {
                        if (ptr->getStoredEntityId(pos) == element_id) {
                            return DiscreteElementLogicalCoord{
                                    .storage_frame_index = iv_opt->start,
                                    .local_index = static_cast<std::int32_t>(pos - lo)};
                        }
                    }
                    return std::nullopt;
                } else {
                    return std::nullopt;
                }
            },
            *payload_opt);
}

EntityId IPayloadProvider::findLiveElementByCoord(
        EntityId owner_container_id,
        EntityKind expected_kind,
        TimeFrameIndex storage_frame_index,
        std::int32_t local_index) const {
    if (!owner_container_id.isValid() ||
        !isDiscreteElementEntityKind(expected_kind) ||
        local_index < 0) {
        return EntityId{0};
    }
    auto const payload_opt = getLatestPayload(owner_container_id);
    if (!payload_opt.has_value()) {
        return EntityId{0};
    }
    return std::visit(
            [expected_kind, storage_frame_index, local_index](auto const & ptr) -> EntityId {
                if (!ptr) {
                    return EntityId{0};
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    EntityKind constexpr kKind =
                            std::is_same_v<DataT, PointData>
                                    ? EntityKind::PointEntity
                                    : (std::is_same_v<DataT, LineData> ? EntityKind::LineEntity
                                                                       : EntityKind::MaskEntity);
                    if (expected_kind != kKind) {
                        return EntityId{0};
                    }
                    auto const ids_view = ptr->getEntityIdsAtTime(storage_frame_index);
                    auto const ord = static_cast<std::size_t>(local_index);
                    if (ord >= ids_view.size()) {
                        return EntityId{0};
                    }
                    return ids_view[ord];
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (expected_kind != EntityKind::EventEntity ||
                        local_index != 0 ||
                        ptr->storesRelativeTimes()) {
                        return EntityId{0};
                    }
                    std::size_t lo = 0U;
                    std::size_t hi = ptr->size();
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        TimeFrameIndex const mid_t = ptr->getStoredEvent(mid);
                        if (mid_t < storage_frame_index) {
                            lo = mid + 1U;
                        } else if (mid_t > storage_frame_index) {
                            hi = mid;
                        } else {
                            return ptr->getStoredEntityId(mid);
                        }
                    }
                    return EntityId{0};
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (expected_kind != EntityKind::IntervalEntity) {
                        return EntityId{0};
                    }
                    std::size_t const n = ptr->size();
                    std::size_t lo = 0U;
                    std::size_t hi = n;
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredInterval(mid).start < storage_frame_index) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    std::size_t const pos = lo + static_cast<std::size_t>(local_index);
                    if (pos < n && ptr->getStoredInterval(pos).start == storage_frame_index) {
                        return ptr->getStoredEntityId(pos);
                    }
                    return EntityId{0};
                } else {
                    return EntityId{0};
                }
            },
            *payload_opt);
}

std::optional<TimeFrameIndex> IPayloadProvider::resolveEntityStorageFrameIndex(
        EntityId entity_id) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !entity_id.isValid()) {
        return std::nullopt;
    }
    auto const own = reg->findLiveOwnership(entity_id);
    if (!own.has_value() || isContainerLevelEntityKind(own->kind)) {
        return std::nullopt;
    }
    if (own->kind == EntityKind::TimeEntity) {
        if (auto const loc = reg->findLiveTimeEntity(entity_id)) {
            return loc->frame_index;
        }
        return std::nullopt;
    }
    if (!own->owner_container_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(own->owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }
    return findDiscreteElementFrameInPayload(*payload_opt, entity_id);
}

void IPayloadProvider::resolveContainerElementFrameIndices(
        EntityId owner_container_id,
        std::span<EntityId const> entity_ids,
        std::span<std::optional<TimeFrameIndex>> out_frames) const {
    assert(entity_ids.size() == out_frames.size());
    std::ranges::fill(out_frames, std::nullopt);
    if (!owner_container_id.isValid() || entity_ids.empty()) {
        return;
    }
    auto const payload_opt = getLatestPayload(owner_container_id);
    if (!payload_opt.has_value()) {
        return;
    }
    std::visit(
            [entity_ids, out_frames](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData> ||
                              std::is_same_v<DataT, DigitalEventSeries>) {
                    for (std::size_t i = 0U; i < entity_ids.size(); ++i) {
                        out_frames[i] = ptr->findTimeByEntityId(entity_ids[i]);
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    for (std::size_t i = 0U; i < entity_ids.size(); ++i) {
                        out_frames[i] = ptr->findStartTimeByEntityId(entity_ids[i]);
                    }
                }
            },
            *payload_opt);
}

void IPayloadProvider::resolveEntityStorageFrameIndices(
        std::span<EntityId const> entity_ids,
        std::span<TimeFrameIndex> out_frames,
        TimeFrameIndex unresolved_sentinel) const {
    assert(entity_ids.size() == out_frames.size());
    std::ranges::fill(out_frames, unresolved_sentinel);
    if (entity_ids.empty()) {
        return;
    }

    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr) {
        return;
    }

    std::vector<ResolvedEntityRouting> routing(entity_ids.size());
    reg->resolveBatchRouting(entity_ids, routing);

    EntityId cached_cid{0};
    std::optional<DataTypeVariant> cached_payload;
    std::unordered_map<EntityId, std::optional<DataTypeVariant>> multi_owner_cache;

    auto get_cached_payload = [&](EntityId cid) -> std::optional<DataTypeVariant> const & {
        if (cid == cached_cid) {
            return cached_payload;
        }
        if (!cached_cid.isValid()) {
            cached_cid = cid;
            cached_payload = getLatestPayload(cid);
            return cached_payload;
        }
        auto const [it, inserted] = multi_owner_cache.try_emplace(cid, std::nullopt);
        if (inserted) {
            it->second = getLatestPayload(cid);
        }
        return it->second;
    };

    for (std::size_t i = 0U; i < entity_ids.size(); ++i) {
        ResolvedEntityRouting const & r = routing[i];
        if (!r.alive || isContainerLevelEntityKind(r.kind)) {
            continue;
        }
        if (r.kind == EntityKind::TimeEntity) {
            if (r.time_entity_frame.getValue() >= 0) {
                out_frames[i] = r.time_entity_frame;
            }
            continue;
        }
        if (!r.owner_container_id.isValid()) {
            continue;
        }
        auto const & pay_opt = get_cached_payload(r.owner_container_id);
        if (!pay_opt.has_value()) {
            continue;
        }
        if (auto const frame_opt = findDiscreteElementFrameInPayload(*pay_opt, entity_ids[i]);
            frame_opt.has_value() && frame_opt->getValue() >= 0) {
            out_frames[i] = *frame_opt;
        }
    }
}

std::optional<ClockTicks> IPayloadProvider::resolveEntityClockTicks(EntityId entity_id) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !entity_id.isValid()) {
        return std::nullopt;
    }
    auto const own = reg->findLiveOwnership(entity_id);
    if (!own.has_value() || isContainerLevelEntityKind(own->kind)) {
        return std::nullopt;
    }

    if (own->kind == EntityKind::TimeEntity) {
        auto const loc = reg->findLiveTimeEntity(entity_id);
        if (!loc.has_value() || !loc->clock_entity_id.isValid()) {
            return std::nullopt;
        }
        auto const tf = getClock(loc->clock_entity_id);
        if (!tf) {
            return std::nullopt;
        }
        std::int64_t const idx = loc->frame_index.getValue();
        if (idx < 0 || idx >= static_cast<std::int64_t>(tf->getTotalFrameCount())) {
            return std::nullopt;
        }
        return tf->getTimeAtIndex(loc->frame_index);
    }

    if (!own->owner_container_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(own->owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }

    if (auto const * ev_ptr = std::get_if<std::shared_ptr<DigitalEventSeries>>(&(*payload_opt));
        ev_ptr != nullptr && *ev_ptr != nullptr && (*ev_ptr)->storesRelativeTimes()) {
        return (*ev_ptr)->getEventByEntityId(entity_id);
    }

    std::shared_ptr<TimeFrame> fallback_tf;
    auto const frame_opt =
            findDiscreteElementFrameInPayload(*payload_opt, entity_id, &fallback_tf);
    if (!frame_opt.has_value()) {
        return std::nullopt;
    }

    auto const tf = own->clock_entity_id.isValid() ? getClock(own->clock_entity_id) : fallback_tf;
    if (!tf) {
        return std::nullopt;
    }
    std::int64_t const idx = frame_opt->getValue();
    if (idx < 0 || idx >= static_cast<std::int64_t>(tf->getTotalFrameCount())) {
        return std::nullopt;
    }
    return tf->getTimeAtIndex(*frame_opt);
}

std::optional<std::size_t> IPayloadProvider::resolveElementFlatIndex(EntityId element_id) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !element_id.isValid()) {
        return std::nullopt;
    }
    auto const own = reg->findLiveOwnership(element_id);
    if (!own.has_value() ||
        !isDiscreteElementEntityKind(own->kind) ||
        !own->owner_container_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(own->owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }

    return std::visit(
            [element_id](auto const & ptr) -> std::optional<std::size_t> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const frame_opt = ptr->findTimeByEntityId(element_id);
                    if (!frame_opt.has_value()) {
                        return std::nullopt;
                    }
                    auto const elems = ptr->elements();
                    auto const it = std::ranges::lower_bound(
                            elems, *frame_opt, {}, [](auto const & e) { return e.time(); });
                    for (auto cur = it; cur != elems.end() && (*cur).time() == *frame_opt; ++cur) {
                        if ((*cur).id() == element_id) {
                            return static_cast<std::size_t>(cur - elems.begin());
                        }
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (ptr->storesRelativeTimes()) {
                        auto const tick_opt = ptr->getEventByEntityId(element_id);
                        if (!tick_opt.has_value()) {
                            return std::nullopt;
                        }
                        auto const v = ptr->view();
                        std::size_t lo = 0U;
                        std::size_t hi = v.size();
                        while (lo < hi) {
                            std::size_t const mid = lo + (hi - lo) / 2U;
                            if (v[mid].time() < *tick_opt) {
                                lo = mid + 1U;
                            } else {
                                hi = mid;
                            }
                        }
                        for (std::size_t pos = lo; pos < v.size() && v[pos].time() == *tick_opt;
                             ++pos) {
                            if (v[pos].id() == element_id) {
                                return pos;
                            }
                        }
                        return std::nullopt;
                    }
                    auto const frame_opt = ptr->findTimeByEntityId(element_id);
                    if (!frame_opt.has_value()) {
                        return std::nullopt;
                    }
                    std::size_t lo = 0U;
                    std::size_t hi = ptr->size();
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredEvent(mid) < *frame_opt) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    for (std::size_t pos = lo;
                         pos < ptr->size() && ptr->getStoredEvent(pos) == *frame_opt;
                         ++pos) {
                        if (ptr->getStoredEntityId(pos) == element_id) {
                            return pos;
                        }
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto const iv_opt = ptr->findStoredIntervalByEntityId(element_id);
                    if (!iv_opt.has_value()) {
                        return std::nullopt;
                    }
                    std::size_t lo = 0U;
                    std::size_t hi = ptr->size();
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredInterval(mid).start < iv_opt->start) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    for (std::size_t pos = lo;
                         pos < ptr->size() && ptr->getStoredInterval(pos).start == iv_opt->start;
                         ++pos) {
                        if (ptr->getStoredEntityId(pos) == element_id) {
                            return pos;
                        }
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    if (ptr->rows().type() == RowType::EntityId) {
                        auto const ids = ptr->rows().entityIds();
                        for (std::size_t i = 0U; i < ids.size(); ++i) {
                            if (ids[i] == element_id) {
                                return i;
                            }
                        }
                    }
                    return std::nullopt;
                } else {
                    return std::nullopt;
                }
            },
            *payload_opt);
}

EntityId IPayloadProvider::resolveEntityIdAtFlatIndex(
        VersionedEntityId container,
        std::size_t flat_index) const {
    if (!container.isValid()) {
        return EntityId{0};
    }
    auto const payload_opt = getPayload(container);
    if (!payload_opt.has_value()) {
        return EntityId{0};
    }

    return std::visit(
            [flat_index](auto const & ptr) -> EntityId {
                if (!ptr) {
                    return EntityId{0};
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const elems = ptr->elements();
                    if (flat_index >= elems.size()) {
                        return EntityId{0};
                    }
                    return elems[flat_index].id();
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries> ||
                                     std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (flat_index >= ptr->size()) {
                        return EntityId{0};
                    }
                    return ptr->getStoredEntityId(flat_index);
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    if (ptr->rows().type() == RowType::EntityId) {
                        auto const ids = ptr->rows().entityIds();
                        if (flat_index < ids.size()) {
                            return ids[flat_index];
                        }
                    }
                    return EntityId{0};
                } else {
                    return EntityId{0};
                }
            },
            *payload_opt);
}

std::optional<std::size_t> IPayloadProvider::resolveFlatIndexAtTime(
        VersionedEntityId container,
        TimeFrameIndex storage_frame_index,
        std::size_t local_index) const {
    if (!container.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getPayload(container);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }

    return std::visit(
            [storage_frame_index, local_index](auto const & ptr) -> std::optional<std::size_t> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const elems = ptr->elements();
                    auto const it = std::ranges::lower_bound(
                            elems, storage_frame_index, {}, [](auto const & e) { return e.time(); });
                    std::size_t const pos =
                            static_cast<std::size_t>(it - elems.begin()) + local_index;
                    if (pos < elems.size() && elems[pos].time() == storage_frame_index) {
                        return pos;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, RaggedAnalogTimeSeries>) {
                    auto const elems = ptr->elements();
                    auto const it = std::ranges::lower_bound(
                            elems, storage_frame_index, {}, [](auto const & e) { return e.first; });
                    std::size_t const pos =
                            static_cast<std::size_t>(it - elems.begin()) + local_index;
                    if (pos < elems.size() && elems[pos].first == storage_frame_index) {
                        return pos;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, AnalogTimeSeries>) {
                    if (local_index != 0U || !ptr->getTimeStorage()) {
                        return std::nullopt;
                    }
                    return ptr->getTimeStorage()->findArrayPositionForTimeIndex(
                            storage_frame_index);
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (ptr->storesRelativeTimes()) {
                        ClockTicks const target_tick{storage_frame_index.getValue()};
                        auto const v = ptr->view();
                        std::size_t lo = 0U;
                        std::size_t hi = v.size();
                        while (lo < hi) {
                            std::size_t const mid = lo + (hi - lo) / 2U;
                            if (v[mid].time() < target_tick) {
                                lo = mid + 1U;
                            } else {
                                hi = mid;
                            }
                        }
                        std::size_t const pos = lo + local_index;
                        if (pos < v.size() && v[pos].time() == target_tick) {
                            return pos;
                        }
                        return std::nullopt;
                    }
                    std::size_t lo = 0U;
                    std::size_t hi = ptr->size();
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredEvent(mid) < storage_frame_index) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    std::size_t const pos = lo + local_index;
                    if (pos < ptr->size() && ptr->getStoredEvent(pos) == storage_frame_index) {
                        return pos;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto const [lo, hi] =
                            ptr->getStoredOverlappingRange(storage_frame_index, storage_frame_index);
                    std::size_t match_count = 0U;
                    for (std::size_t idx = lo; idx < hi; ++idx) {
                        TimeFrameInterval const iv = ptr->getStoredInterval(idx);
                        if (iv.start <= storage_frame_index && storage_frame_index <= iv.end) {
                            if (match_count == local_index) {
                                return idx;
                            }
                            ++match_count;
                        }
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    if (ptr->rows().type() == RowType::TimeFrameIndex &&
                        ptr->rows().timeStoragePtr()) {
                        if (local_index != 0U) {
                            return std::nullopt;
                        }
                        return ptr->rows().timeStoragePtr()->findArrayPositionForTimeIndex(
                                storage_frame_index);
                    }
                    if (ptr->rows().type() == RowType::Interval) {
                        auto const ivs = ptr->rows().intervals();
                        std::size_t match_count = 0U;
                        for (std::size_t i = 0U; i < ivs.size(); ++i) {
                            if (ivs[i].start <= storage_frame_index &&
                                storage_frame_index <= ivs[i].end) {
                                if (match_count == local_index) {
                                    return i;
                                }
                                ++match_count;
                            }
                        }
                    }
                    return std::nullopt;
                } else {
                    return std::nullopt;
                }
            },
            *payload_opt);
}

std::vector<EntityId> IPayloadProvider::resolveEntityToRootIds(EntityId element_id) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !element_id.isValid()) {
        return {};
    }
    auto const own = reg->findLiveOwnership(element_id);
    if (!own.has_value() || !own->owner_container_id.isValid()) {
        return {};
    }
    auto const flat_opt = resolveElementFlatIndex(element_id);
    if (!flat_opt.has_value()) {
        return {};
    }

    return resolveFlatElementToRootIdsImpl(
            *this,
            *reg,
            VersionedEntityId{.id = own->owner_container_id, .version = 0U},
            *flat_opt);
}

std::vector<EntityId> IPayloadProvider::resolveTimeElementToRootIds(
        VersionedEntityId container,
        TimeFrameIndex storage_frame_index,
        std::size_t local_index) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !container.isValid()) {
        return {};
    }
    auto const flat_opt = resolveFlatIndexAtTime(container, storage_frame_index, local_index);
    if (!flat_opt.has_value()) {
        return {};
    }

    return resolveFlatElementToRootIdsImpl(
            *this,
            *reg,
            container,
            *flat_opt,
            storage_frame_index);
}

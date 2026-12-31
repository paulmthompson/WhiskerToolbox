/**
 * @file MetamorphicLineageVerifier.cpp
 * @brief Implementation of counterfactual metamorphic lineage verification (Laws M1 & M2) atop ContainerDigest.
 */
#include "oracle_v2/MetamorphicLineageVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/TensorDesignShadowReplay.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/extension/PipelineDescriptorBuilder.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "oracle_v2/ContainerDigest.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

using Neuralyzer::Entity::Lineage::ClockTicksWindow;
using Neuralyzer::Entity::Lineage::OpOutputEdge;
using Neuralyzer::Entity::Lineage::PointwiseCoupling;
using Neuralyzer::Entity::Lineage::TimeGroupedMapping;

[[nodiscard]] float perturbFloat(float const v) noexcept {
    if (!std::isfinite(v)) {
        return 17.375f;
    }
    return (v >= 0.0f) ? (v + 17.375f) : (v - 17.375f);
}

[[nodiscard]] Point2D<float> perturbPoint(Point2D<float> const & p) noexcept {
    return Point2D<float>{perturbFloat(p.x), perturbFloat(p.y)};
}

[[nodiscard]] Line2D perturbLine(Line2D const & line) {
    std::vector<Point2D<float>> pts;
    pts.reserve(line.size());
    for (std::size_t i = 0U; i < line.size(); ++i) {
        Point2D<float> pt = line[i];
        pt.x += 1.5f + static_cast<float>(i % 3U) * 0.25f;
        pt.y += (i % 2U == 0U) ? 1.25f : -1.75f;
        pts.push_back(pt);
    }
    if (pts.empty()) {
        pts.emplace_back(1.0f, 2.0f);
        pts.emplace_back(5.0f, 6.0f);
    }
    return Line2D(std::move(pts));
}

/// Bounded coordinate perturbation that keeps mask bounding boxes compact under OpenCV/ASan.
[[nodiscard]] Mask2D perturbMaskBounded(Mask2D const & mask) {
    std::vector<Point2D<uint32_t>> pts;
    pts.reserve(mask.size() + 2U);
    uint32_t max_x = 0U;
    uint32_t max_y = 0U;
    for (auto const & p: mask) {
        max_x = std::max(max_x, p.x);
        max_y = std::max(max_y, p.y);
    }
    bool const shift_up = (max_x < 500U && max_y < 500U);
    for (auto const & p: mask) {
        uint32_t const nx = shift_up ? (p.x + 1U) : (p.x > 0U ? p.x - 1U : 0U);
        uint32_t const ny = shift_up ? (p.y + 1U) : (p.y > 0U ? p.y - 1U : 0U);
        pts.emplace_back(nx, ny);
    }
    uint32_t const anchor_x = shift_up ? std::min(max_x + 2U, 510U) : (max_x > 1U ? max_x - 1U : 1U);
    uint32_t const anchor_y = shift_up ? std::min(max_y + 2U, 510U) : (max_y > 1U ? max_y - 1U : 1U);
    pts.emplace_back(anchor_x, anchor_y);
    pts.emplace_back(anchor_x + 1U, anchor_y);
    return Mask2D(std::move(pts));
}

template<typename RaggedT, typename PerturbFn>
[[nodiscard]] DataTypeVariant clonePerturbedRagged(
        RaggedT const & src,
        std::unordered_set<std::size_t> const & perturb_indices,
        PerturbFn && perturb_fn) {
    auto builder = RaggedT::builder();
    std::size_t flat_idx = 0U;
    for (auto const & elem: src.elements()) {
        builder.append(
                elem.time(),
                perturb_indices.contains(flat_idx) ? perturb_fn(elem.data()) : elem.data());
        ++flat_idx;
    }
    return DataTypeVariant{std::move(builder).build(src.getTimeFrame())};
}

void preserveDiscreteEntityIdsIfSameCount(
        DataTypeVariant const & base,
        DataTypeVariant & clone) {
    auto extract_ids = [](DataTypeVariant const & v) -> std::vector<EntityId> {
        return std::visit(
                [](auto const & ptr) -> std::vector<EntityId> {
                    std::vector<EntityId> ids;
                    if (!ptr) {
                        return ids;
                    }
                    using T = std::decay_t<decltype(*ptr)>;
                    if constexpr (std::is_same_v<T, PointData> || std::is_same_v<T, LineData> ||
                                  std::is_same_v<T, MaskData>) {
                        ids.reserve(ptr->getTotalEntryCount());
                        for (auto const elem: ptr->elementsView()) {
                            ids.push_back(elem.id());
                        }
                    } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                        if (!ptr->storesRelativeTimes()) {
                            ids.reserve(ptr->size());
                            for (std::size_t i = 0U; i < ptr->size(); ++i) {
                                ids.push_back(ptr->getStoredEntityId(i));
                            }
                        }
                    } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                        ids.reserve(ptr->size());
                        for (std::size_t i = 0U; i < ptr->size(); ++i) {
                            ids.push_back(ptr->getStoredEntityId(i));
                        }
                    }
                    return ids;
                },
                v);
    };

    std::vector<EntityId> ids = extract_ids(base);
    if (ids.empty() ||
        std::ranges::none_of(ids, [](EntityId const id) { return id.isValid(); })) {
        return;
    }
    std::visit(
            [&ids](auto & ptr) {
                if (!ptr) {
                    return;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, PointData> || std::is_same_v<T, LineData> ||
                              std::is_same_v<T, MaskData>) {
                    if (ptr->getTotalEntryCount() == ids.size()) {
                        ptr->assignRevisionEntityIds(nullptr, EntityId{0}, 0U, std::move(ids));
                    }
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    if (!ptr->storesRelativeTimes() && ptr->size() == ids.size()) {
                        ptr->assignRevisionEntityIds(nullptr, EntityId{0}, 0U, std::move(ids));
                    }
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    if (ptr->size() == ids.size()) {
                        ptr->assignRevisionEntityIds(nullptr, EntityId{0}, 0U, std::move(ids));
                    }
                }
            },
            clone);
}

void carryReplayedDiscreteEntityIds(
        DataTypeVariant const & base,
        DataTypeVariant & replayed) {
    if (auto const * base_iv = std::get_if<std::shared_ptr<DigitalIntervalSeries>>(&base);
        base_iv != nullptr && *base_iv != nullptr) {
        if (auto * rep_iv = std::get_if<std::shared_ptr<DigitalIntervalSeries>>(&replayed);
            rep_iv != nullptr && *rep_iv != nullptr && !(*rep_iv)->isView() && !(*rep_iv)->isLazy()) {
            using IntervalKey = std::pair<std::int64_t, std::int64_t>;
            std::size_t const base_n = (*base_iv)->size();
            std::map<IntervalKey, std::vector<std::pair<std::size_t, EntityId>>> by_span;
            for (std::size_t i = 0U; i < base_n; ++i) {
                EntityId const eid = (*base_iv)->getStoredEntityId(i);
                if (!eid.isValid()) {
                    continue;
                }
                TimeFrameInterval const iv = (*base_iv)->getStoredInterval(i);
                by_span[{iv.start.getValue(), iv.end.getValue()}].emplace_back(i, eid);
            }
            if (by_span.empty()) {
                return;
            }
            std::map<IntervalKey, std::size_t> cursor;
            std::vector<bool> base_used(base_n, false);
            std::vector<EntityId> carried((*rep_iv)->size(), EntityId{0});
            bool any_valid = false;
            for (std::size_t i = 0U; i < (*rep_iv)->size(); ++i) {
                TimeFrameInterval const iv = (*rep_iv)->getStoredInterval(i);
                IntervalKey const key{iv.start.getValue(), iv.end.getValue()};
                if (auto const it = by_span.find(key); it != by_span.end()) {
                    std::size_t & pos = cursor[key];
                    if (pos < it->second.size()) {
                        auto const [base_idx, eid] = it->second[pos++];
                        carried[i] = eid;
                        base_used[base_idx] = true;
                        any_valid = true;
                    }
                }
            }
            // Assign unused valid base EntityIds to perturbed/shifted elements so downstream
            // row-source extraction preserves RowType::EntityId instead of degrading to Ordinal.
            std::size_t next_base = 0U;
            for (EntityId & slot: carried) {
                if (slot.isValid()) {
                    continue;
                }
                while (next_base < base_n &&
                       (base_used[next_base] || !(*base_iv)->getStoredEntityId(next_base).isValid())) {
                    ++next_base;
                }
                if (next_base < base_n) {
                    slot = (*base_iv)->getStoredEntityId(next_base);
                    base_used[next_base] = true;
                    any_valid = true;
                }
            }
            if (any_valid) {
                (*rep_iv)->assignRevisionEntityIds(nullptr, EntityId{0}, 0U, std::move(carried));
            }
            return;
        }
    }

    if (auto const * base_ev = std::get_if<std::shared_ptr<DigitalEventSeries>>(&base);
        base_ev != nullptr && *base_ev != nullptr && !(*base_ev)->storesRelativeTimes()) {
        if (auto * rep_ev = std::get_if<std::shared_ptr<DigitalEventSeries>>(&replayed);
            rep_ev != nullptr && *rep_ev != nullptr && !(*rep_ev)->storesRelativeTimes() &&
            !(*rep_ev)->isView() && !(*rep_ev)->isLazy()) {
            std::size_t const base_n = (*base_ev)->size();
            std::map<std::int64_t, std::vector<std::pair<std::size_t, EntityId>>> by_frame;
            for (std::size_t i = 0U; i < base_n; ++i) {
                EntityId const eid = (*base_ev)->getStoredEntityId(i);
                if (!eid.isValid()) {
                    continue;
                }
                by_frame[(*base_ev)->getStoredEvent(i).getValue()].emplace_back(i, eid);
            }
            if (by_frame.empty()) {
                return;
            }
            std::map<std::int64_t, std::size_t> cursor;
            std::vector<bool> base_used(base_n, false);
            std::vector<EntityId> carried((*rep_ev)->size(), EntityId{0});
            bool any_valid = false;
            for (std::size_t i = 0U; i < (*rep_ev)->size(); ++i) {
                std::int64_t const key = (*rep_ev)->getStoredEvent(i).getValue();
                if (auto const it = by_frame.find(key); it != by_frame.end()) {
                    std::size_t & pos = cursor[key];
                    if (pos < it->second.size()) {
                        auto const [base_idx, eid] = it->second[pos++];
                        carried[i] = eid;
                        base_used[base_idx] = true;
                        any_valid = true;
                    }
                }
            }
            // Assign unused valid base EntityIds to shifted events so downstream
            // row-source extraction preserves RowType::EntityId instead of degrading to Ordinal.
            std::size_t next_base = 0U;
            for (EntityId & slot: carried) {
                if (slot.isValid()) {
                    continue;
                }
                while (next_base < base_n &&
                       (base_used[next_base] || !(*base_ev)->getStoredEntityId(next_base).isValid())) {
                    ++next_base;
                }
                if (next_base < base_n) {
                    slot = (*base_ev)->getStoredEntityId(next_base);
                    base_used[next_base] = true;
                    any_valid = true;
                }
            }
            if (any_valid) {
                (*rep_ev)->assignRevisionEntityIds(nullptr, EntityId{0}, 0U, std::move(carried));
            }
            return;
        }
    }

    preserveDiscreteEntityIdsIfSameCount(base, replayed);
}

/// Build an unbound counterfactual copy of @p src with elements at @p perturb_indices perturbed.
[[nodiscard]] std::optional<DataTypeVariant> cloneWithPerturbedElements(
        DataTypeVariant const & src,
        std::unordered_set<std::size_t> const & perturb_indices,
        std::span<ClockTicksWindow const> forbidden_windows,
        TimeFrame const * src_clock,
        bool const preserve_count_and_ids = false) {
    if (perturb_indices.empty()) {
        return std::nullopt;
    }

    auto cloned = std::visit(
            [&](auto const & ptr) -> std::optional<DataTypeVariant> {
                if (!ptr) {
                    return std::nullopt;
                }
                using T = std::decay_t<decltype(*ptr)>;

                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    auto const orig = ptr->getAnalogTimeSeries();
                    auto times = ptr->getTimeSeries();
                    std::vector<float> vals(orig.begin(), orig.end());
                    for (std::size_t const idx: perturb_indices) {
                        if (idx < vals.size()) {
                            vals[idx] = perturbFloat(vals[idx]);
                        }
                    }
                    auto out = std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));
                    out->setTimeFrame(ptr->getTimeFrame());
                    return DataTypeVariant{std::move(out)};
                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    auto builder = RaggedAnalogTimeSeries::builder();
                    std::size_t flat_idx = 0U;
                    for (auto const & [t, v]: ptr->elements()) {
                        float const nv = perturb_indices.contains(flat_idx) ? perturbFloat(v) : v;
                        builder.append(t, nv);
                        ++flat_idx;
                    }
                    return DataTypeVariant{std::move(builder).build(ptr->getTimeFrame())};
                } else if constexpr (std::is_same_v<T, PointData>) {
                    return clonePerturbedRagged(*ptr, perturb_indices, perturbPoint);
                } else if constexpr (std::is_same_v<T, LineData>) {
                    return clonePerturbedRagged(*ptr, perturb_indices, perturbLine);
                } else if constexpr (std::is_same_v<T, MaskData>) {
                    return clonePerturbedRagged(*ptr, perturb_indices, perturbMaskBounded);
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    if (ptr->storesRelativeTimes()) {
                        return std::nullopt;
                    }
                    std::size_t const n = ptr->size();
                    std::unordered_set<std::int64_t> occupied;
                    occupied.reserve(n * 2U);
                    for (std::size_t i = 0U; i < n; ++i) {
                        occupied.insert(ptr->getStoredEvent(i).getValue());
                    }
                    std::int64_t const max_frame =
                            (src_clock != nullptr && src_clock->getTotalFrameCount() > 0)
                                    ? static_cast<std::int64_t>(src_clock->getTotalFrameCount() - 1)
                                    : std::numeric_limits<std::int64_t>::max() / 2;

                    // Compute nearest unperturbed neighbor timestamps so perturbed events never
                    // jump across an unperturbed event and shift its sorted array index.
                    std::vector<std::int64_t> prev_unperturbed(
                            n, std::numeric_limits<std::int64_t>::min());
                    std::vector<std::int64_t> next_unperturbed(
                            n, std::numeric_limits<std::int64_t>::max());
                    std::int64_t last_fixed = std::numeric_limits<std::int64_t>::min();
                    for (std::size_t i = 0U; i < n; ++i) {
                        if (!perturb_indices.contains(i)) {
                            last_fixed = ptr->getStoredEvent(i).getValue();
                        } else {
                            prev_unperturbed[i] = last_fixed;
                        }
                    }
                    std::int64_t next_fixed = std::numeric_limits<std::int64_t>::max();
                    for (std::size_t i = n; i-- > 0U;) {
                        if (!perturb_indices.contains(i)) {
                            next_fixed = ptr->getStoredEvent(i).getValue();
                        } else {
                            next_unperturbed[i] = next_fixed;
                        }
                    }

                    std::vector<TimeFrameIndex> next_events;
                    next_events.reserve(n);
                    bool perturbed = false;
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameIndex const orig = ptr->getStoredEvent(i);
                        if (!perturb_indices.contains(i)) {
                            next_events.push_back(orig);
                            continue;
                        }
                        bool shifted = false;
                        // Keep out-of-range events from crossing into [0, max_frame]: TimeFrame::getTimeAtIndex
                        // maps out-of-range frames to ClockTicks{0}, so shifting one into bounds teleports it
                        // across every unperturbed in-bounds event in clock-ordered downstream transforms.
                        bool const orig_out_of_clock_bounds =
                                (src_clock != nullptr && src_clock->getTotalFrameCount() > 0) &&
                                (orig.getValue() < 0 || orig.getValue() > max_frame);
                        if (!orig_out_of_clock_bounds) {
                            for (std::int64_t const delta: {1, -1, 2, -2, 3, -3}) {
                                std::int64_t const cand = orig.getValue() + delta;
                                if (cand < 0 || cand > max_frame ||
                                    cand <= prev_unperturbed[i] || cand >= next_unperturbed[i] ||
                                    occupied.contains(cand)) {
                                    continue;
                                }
                                ClockTicks const ct =
                                        frameIndexToClockTicks(TimeFrameIndex{cand}, src_clock);
                                ClockTicksWindow const cwin{.start = ct, .end = ct};
                                if (std::ranges::any_of(forbidden_windows, [&](ClockTicksWindow const & fw) {
                                        return fw.overlaps(cwin);
                                    })) {
                                    continue;
                                }
                                occupied.insert(cand);
                                next_events.emplace_back(cand);
                                shifted = true;
                                perturbed = true;
                                break;
                            }
                        }
                        if (!shifted) {
                            if (preserve_count_and_ids) {
                                next_events.push_back(orig);
                            } else {
                                perturbed = true;// Drop event when no non-colliding shift exists
                            }
                        }
                    }
                    if (!perturbed) {
                        return std::nullopt;
                    }
                    auto out = std::make_shared<DigitalEventSeries>(std::move(next_events));
                    out->setTimeFrame(ptr->getTimeFrame());
                    return std::optional<DataTypeVariant>{std::move(out)};
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    std::size_t const n = ptr->size();
                    std::vector<TimeFrameInterval> orig_ivs;
                    orig_ivs.reserve(n);
                    for (std::size_t i = 0U; i < n; ++i) {
                        orig_ivs.push_back(ptr->getStoredInterval(i));
                    }
                    std::vector<TimeFrameInterval> next_ivs;
                    next_ivs.reserve(n);
                    bool perturbed = false;
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameInterval const orig = orig_ivs[i];
                        if (!perturb_indices.contains(i)) {
                            next_ivs.push_back(orig);
                            continue;
                        }
                        if (orig.end.getValue() > orig.start.getValue()) {
                            TimeFrameInterval const cand{
                                    orig.start, TimeFrameIndex{orig.end.getValue() - 1}};
                            bool collides = false;
                            if (preserve_count_and_ids) {
                                // Never collide with an already-planned or unperturbed interval
                                // (which would deduplicate in Overlapping storage and drop EntityIds).
                                for (TimeFrameInterval const & planned: next_ivs) {
                                    if (planned == cand) {
                                        collides = true;
                                        break;
                                    }
                                }
                                if (!collides) {
                                    for (std::size_t k = i + 1U; k < n; ++k) {
                                        if (orig_ivs[k] == cand) {
                                            collides = true;
                                            break;
                                        }
                                    }
                                }
                            }
                            if (!collides) {
                                next_ivs.push_back(cand);
                                perturbed = true;
                            } else {
                                next_ivs.push_back(orig);
                            }
                        } else if (!preserve_count_and_ids) {
                            perturbed = true;
                        } else {
                            next_ivs.push_back(orig);
                        }
                    }
                    if (!perturbed) {
                        return std::nullopt;
                    }
                    if (ptr->layout() == IntervalLayout::Overlapping) {
                        return DataTypeVariant{DigitalIntervalSeries::createOverlapping(
                                std::move(next_ivs), ptr->getTimeFrame())};
                    }
                    auto out = std::make_shared<DigitalIntervalSeries>(std::move(next_ivs));
                    out->setTimeFrame(ptr->getTimeFrame());
                    return DataTypeVariant{std::move(out)};
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    std::size_t const n_rows = ptr->numRows();
                    std::size_t const n_cols = ptr->numColumns();
                    if (n_rows == 0U || n_cols == 0U) {
                        return std::nullopt;
                    }
                    std::vector<float> flat = ptr->materializeFlat();
                    for (std::size_t const r: perturb_indices) {
                        if (r < n_rows) {
                            for (std::size_t c = 0U; c < n_cols; ++c) {
                                flat[r * n_cols + c] = perturbFloat(flat[r * n_cols + c]);
                            }
                        }
                    }
                    auto const & rows = ptr->rows();
                    auto const cols = ptr->columnNames();
                    switch (rows.type()) {
                        case RowType::TimeFrameIndex: {
                            auto out = std::make_shared<TensorData>(
                                    TensorData::createTimeSeries2D(
                                            flat, n_rows, n_cols, rows.timeStoragePtr(),
                                            rows.timeFrame(), cols));
                            out->setTimeFrame(ptr->getTimeFrame());
                            return DataTypeVariant{std::move(out)};
                        }
                        case RowType::Interval: {
                            auto out = std::make_shared<TensorData>(
                                    TensorData::createFromIntervals(
                                            flat, n_rows, n_cols,
                                            std::vector<TimeFrameInterval>(
                                                    rows.intervals().begin(), rows.intervals().end()),
                                            rows.timeFrame(), cols));
                            out->setTimeFrame(ptr->getTimeFrame());
                            return DataTypeVariant{std::move(out)};
                        }
                        case RowType::Ordinal: {
                            auto out = std::make_shared<TensorData>(
                                    TensorData::createOrdinal2D(flat, n_rows, n_cols, cols));
                            out->setTimeFrame(ptr->getTimeFrame());
                            return DataTypeVariant{std::move(out)};
                        }
                        case RowType::EntityId: {
                            auto out = std::make_shared<TensorData>(
                                    TensorData::createFromEntityIds(
                                            flat, n_rows, n_cols,
                                            std::vector<EntityId>(
                                                    rows.entityIds().begin(), rows.entityIds().end()),
                                            rows.timeFrame(), cols));
                            out->setTimeFrame(ptr->getTimeFrame());
                            return DataTypeVariant{std::move(out)};
                        }
                    }
                }
                return std::nullopt;
            },
            src);
    if (preserve_count_and_ids && cloned.has_value()) {
        preserveDiscreteEntityIdsIfSameCount(src, *cloned);
    }
    return cloned;
}

[[nodiscard]] bool digestPreserved(
        std::uint64_t const expected_digest,
        std::size_t const expected_idx,
        std::size_t const expected_total_count,
        bool const allow_sorted_index_shift,
        std::span<std::uint64_t const> cf_digests) noexcept {
    if (!allow_sorted_index_shift &&
        cf_digests.size() == expected_total_count &&
        expected_idx < cf_digests.size()) {
        return cf_digests[expected_idx] == expected_digest;
    }
    return std::ranges::find(cf_digests, expected_digest) != cf_digests.end();
}

[[nodiscard]] std::vector<std::size_t> sampleIndices(
        std::size_t const total,
        std::size_t const max_samples,
        std::mt19937_64 & rng) {
    std::vector<std::size_t> all(total);
    std::ranges::iota(all, std::size_t{0});
    if (total <= max_samples) {
        return all;
    }
    std::ranges::shuffle(all, rng);
    all.resize(max_samples);
    std::ranges::sort(all);
    return all;
}

}// namespace

std::string MetamorphicVerificationReport::formatReport() const {
    std::ostringstream oss;
    if (ok) {
        oss << "MetamorphicLineageVerifier PASS (outputs=" << sampled_outputs_checked
            << ", M1=" << law_m1_checks << ", M2=" << law_m2_checks
            << ", global_coupled=" << global_coupling_outputs << ")";
        return oss.str();
    }
    oss << "MetamorphicLineageVerifier FAIL (" << violations.size() << " violation(s)):\n";
    for (std::string const & v: violations) {
        oss << "  - " << v << "\n";
    }
    return oss.str();
}

MetamorphicVerificationReport verifyPipelineMetamorphicLineage(
        DataManager const & dm,
        Transforms::V2::TransformPipeline const & pipeline,
        EntityId const source_container_id,// NOLINT(bugprone-easily-swappable-parameters)
        EntityId const derived_container_id,
        std::mt19937_64 & rng,
        std::size_t const max_sampled_outputs) {
    MetamorphicVerificationReport report;

    EntityRegistry const * reg = dm.entityRegistry();
    if (reg == nullptr) {
        report.ok = false;
        report.violations.emplace_back("DataManager has null EntityRegistry");
        return report;
    }

    auto const src_payload_opt = dm.getLatestPayload(source_container_id);
    auto const dst_payload_opt = dm.getLatestPayload(derived_container_id);
    if (!src_payload_opt.has_value() || !dst_payload_opt.has_value()) {
        report.ok = false;
        report.violations.emplace_back(
                "Missing source or derived container payload for metamorphic lineage verification");
        return report;
    }

    VersionedEntityId const dst_vid = reg->versionedId(derived_container_id);
    auto const op_opt = reg->findProducerOp(dst_vid);
    if (!op_opt.has_value()) {
        report.ok = false;
        report.violations.emplace_back(
                "Derived container has no producer OpNode recorded in EntityRegistry");
        return report;
    }

    OpOutputEdge const * matching_out = nullptr;
    for (OpOutputEdge const & edge: op_opt->outputs) {
        if (edge.target == dst_vid) {
            matching_out = &edge;
            break;
        }
    }
    if (matching_out == nullptr) {
        report.ok = false;
        report.violations.emplace_back(
                "Producer OpNode is missing matching OpOutputEdge for derived container version");
        return report;
    }

    std::size_t const n_src = containerElementCount(*src_payload_opt);
    std::size_t const n_dst = containerElementCount(*dst_payload_opt);
    if (n_src == 0U || n_dst == 0U) {
        return report;
    }

    auto const src_meta = reg->containerMeta(source_container_id);
    auto const dst_meta = reg->containerMeta(derived_container_id);
    std::shared_ptr<TimeFrame> const src_clock_sp =
            (src_meta.has_value() && src_meta->clock_entity_id.isValid())
                    ? dm.getClock(src_meta->clock_entity_id)
                    : nullptr;
    std::shared_ptr<TimeFrame> const dst_clock_sp =
            (dst_meta.has_value() && dst_meta->clock_entity_id.isValid())
                    ? dm.getClock(dst_meta->clock_entity_id)
                    : nullptr;

    auto const clock_lookup = [&dm](EntityId const clock_id) -> std::shared_ptr<TimeFrame const> {
        return dm.getClock(clock_id);
    };

    auto const src_windows = extractElementClockTicksWindows(*src_payload_opt, src_clock_sp.get());
    auto const dst_windows = extractElementClockTicksWindows(*dst_payload_opt, dst_clock_sp.get());
    auto const dst_digests = hashElementsBitExact(*dst_payload_opt);
    if (src_windows.size() != n_src || dst_windows.size() != n_dst || dst_digests.size() != n_dst) {
        return report;
    }

    bool const has_non_pointwise_stencil =
            !std::holds_alternative<PointwiseCoupling>(matching_out->stencil);
    bool const allow_sorted_index_shift =
            !std::holds_alternative<Lineage::AffineBijection1To1>(matching_out->mapping) &&
            !std::holds_alternative<Lineage::BitmaskSurvivor1To1>(matching_out->mapping);
    bool const is_empty_rle_time_grouped = [&]() {
        auto const * tg = std::get_if<TimeGroupedMapping>(&matching_out->mapping);
        return tg != nullptr && tg->retained_src_frame_rle.empty();
    }();

    struct ClaimedAncestry {
        std::unordered_set<std::size_t> src_indices;
        ClockTicksWindow influence_window{};
        bool global_coupled = false;
    };

    auto compute_claimed_ancestry = [&](std::size_t const out_idx) -> ClaimedAncestry {
        ClaimedAncestry anc;
        anc.influence_window =
                reg->resolveInfluenceWindow(dst_vid, dst_windows[out_idx], clock_lookup);
        if (anc.influence_window.couples_entire_session) {
            anc.global_coupled = true;
            return anc;
        }
        for (auto const & [root_vid, root_flat_idx]: reg->resolveElementToRoots(dst_vid, out_idx)) {
            if (root_vid.id == source_container_id && root_flat_idx < n_src) {
                anc.src_indices.insert(root_flat_idx);
            }
        }
        if (has_non_pointwise_stencil || (is_empty_rle_time_grouped && anc.src_indices.empty())) {
            for (std::size_t s = 0U; s < n_src; ++s) {
                if (anc.influence_window.overlaps(src_windows[s])) {
                    anc.src_indices.insert(s);
                }
            }
        }
        return anc;
    };

    auto const sampled_j =
            sampleIndices(n_dst, std::max<std::size_t>(1U, max_sampled_outputs), rng);
    auto const m2_check_k =
            (n_dst <= 256U)
                    ? sampleIndices(n_dst, n_dst, rng)
                    : sampleIndices(n_dst, std::max<std::size_t>(32U, max_sampled_outputs * 2U), rng);

    std::unordered_map<std::size_t, ClaimedAncestry> ancestry_cache;
    ancestry_cache.reserve(sampled_j.size() + m2_check_k.size());
    auto const get_ancestry = [&](std::size_t const idx) -> ClaimedAncestry const & {
        auto [it, inserted] = ancestry_cache.try_emplace(idx);
        if (inserted) {
            it->second = compute_claimed_ancestry(idx);
        }
        return it->second;
    };

    std::string step_summary;
    for (std::size_t i = 0U; i < op_opt->steps.size(); ++i) {
        if (i > 0U) {
            step_summary += " -> ";
        }
        step_summary += op_opt->steps[i].operation_name;
    }

    for (std::size_t const j: sampled_j) {
        ++report.sampled_outputs_checked;
        ClaimedAncestry const & anc_j = get_ancestry(j);
        if (anc_j.global_coupled) {
            ++report.global_coupling_outputs;
            continue;
        }

        // ---------- Law M1: Non-Ancestor Counterfactual Invariance ----------
        std::unordered_set<std::size_t> non_ancestors;
        non_ancestors.reserve(n_src);
        for (std::size_t s = 0U; s < n_src; ++s) {
            if (!anc_j.src_indices.contains(s)) {
                non_ancestors.insert(s);
            }
        }

        if (!non_ancestors.empty()) {
            std::vector<ClockTicksWindow> m1_forbidden;
            if (has_non_pointwise_stencil || is_empty_rle_time_grouped) {
                m1_forbidden.push_back(anc_j.influence_window);
            }
            if (auto const x_prime = cloneWithPerturbedElements(
                        *src_payload_opt, non_ancestors, m1_forbidden, src_clock_sp.get())) {
                auto const y_prime =
                        Transforms::V2::executePipeline(*x_prime, pipeline);
                if (y_prime.has_value()) {
                    auto const y_prime_digests = hashElementsBitExact(*y_prime);
                    ++report.law_m1_checks;
                    if (!digestPreserved(
                                dst_digests[j],
                                j,
                                n_dst,
                                allow_sorted_index_shift,
                                y_prime_digests)) {
                        report.ok = false;
                        report.violations.push_back(
                                "Law M1 violation on [" + step_summary + "] at output idx=" +
                                std::to_string(j) + ": perturbing " +
                                std::to_string(non_ancestors.size()) +
                                " non-ancestor source element(s) altered y_j");
                    }
                }
            }
        }

        // ---------- Law M2: Localized Ancestor Sensitivity ----------
        if (!anc_j.src_indices.empty()) {
            std::vector<std::size_t> ordered_anc(
                    anc_j.src_indices.begin(), anc_j.src_indices.end());
            std::ranges::sort(ordered_anc);
            std::size_t const r = ordered_anc[rng() % ordered_anc.size()];

            std::vector<std::size_t> independent_outputs;
            for (std::size_t const k: m2_check_k) {
                if (k == j) {
                    continue;
                }
                ClaimedAncestry const & anc_k = get_ancestry(k);
                if (!anc_k.global_coupled && !anc_k.src_indices.contains(r)) {
                    independent_outputs.push_back(k);
                }
            }

            if (!independent_outputs.empty()) {
                std::vector<ClockTicksWindow> m2_forbidden;
                m2_forbidden.reserve(independent_outputs.size());
                for (std::size_t const k: independent_outputs) {
                    m2_forbidden.push_back(get_ancestry(k).influence_window);
                }
                if (auto const x_dprime = cloneWithPerturbedElements(
                            *src_payload_opt, {r}, m2_forbidden, src_clock_sp.get())) {
                    auto const y_dprime =
                            Transforms::V2::executePipeline(*x_dprime, pipeline);
                    if (y_dprime.has_value()) {
                        auto const y_dprime_digests = hashElementsBitExact(*y_dprime);
                        ++report.law_m2_checks;
                        for (std::size_t const k: independent_outputs) {
                            if (!digestPreserved(
                                        dst_digests[k],
                                        k,
                                        n_dst,
                                        allow_sorted_index_shift,
                                        y_dprime_digests)) {
                                report.ok = false;
                                report.violations.push_back(
                                        "Law M2 violation on [" + step_summary +
                                        "]: perturbing claimed ancestor r=" + std::to_string(r) +
                                        " of y_" + std::to_string(j) + " altered y_" +
                                        std::to_string(k) + " whose ancestor set excludes r");
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    return report;
}

namespace {

using Lineage::OpInputEdge;
using Lineage::OpInputKind;
using Lineage::OpNode;

[[nodiscard]] std::vector<std::uint64_t> hashTensorRowCellsCanonical(TensorData const & tensor) {
    std::size_t const n_rows = tensor.numRows();
    std::size_t const n_cols = tensor.numColumns();
    std::vector<float> const flat = tensor.materializeFlat();
    std::vector<std::uint64_t> out;
    out.reserve(n_rows);
    for (std::size_t r = 0U; r < n_rows; ++r) {
        BitDigest64 h;
        h.mixU64(n_cols);
        for (std::size_t c = 0U; c < n_cols; ++c) {
            h.mixF32Canonical(flat[r * n_cols + c]);
        }
        out.push_back(h.value());
    }
    return out;
}

[[nodiscard]] std::optional<std::size_t> findDiscreteElementFlatIndex(
        DataTypeVariant const & container,
        EntityId const target_id) {
    if (!target_id.isValid()) {
        return std::nullopt;
    }
    return std::visit(
            [target_id](auto const & ptr) -> std::optional<std::size_t> {
                if (!ptr) {
                    return std::nullopt;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, PointData> || std::is_same_v<T, LineData> ||
                              std::is_same_v<T, MaskData>) {
                    std::size_t idx = 0U;
                    for (auto const elem: ptr->elementsView()) {
                        if (elem.id() == target_id) {
                            return idx;
                        }
                        ++idx;
                    }
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    for (std::size_t i = 0U; i < ptr->size(); ++i) {
                        if (ptr->getStoredEntityId(i) == target_id) {
                            return i;
                        }
                    }
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    for (std::size_t i = 0U; i < ptr->size(); ++i) {
                        if (ptr->getStoredEntityId(i) == target_id) {
                            return i;
                        }
                    }
                }
                return std::nullopt;
            },
            container);
}

[[nodiscard]] std::vector<std::optional<ClockTicksWindow>> extractTensorRowQueryWindows(
        DataManager const & dm,
        EntityRegistry const & reg,
        TensorData const & tensor,
        std::span<VersionedEntityId const> const slot0_data_vids,
        TimeFrame const * const dst_clock) {
    std::size_t const n = tensor.numRows();
    std::vector<std::optional<ClockTicksWindow>> out(n, std::nullopt);
    auto const & rows = tensor.rows();

    switch (rows.type()) {
        case RowType::TimeFrameIndex: {
            auto const & ts = rows.timeStorage();
            TimeFrame const * const tf =
                    rows.timeFrame() ? rows.timeFrame().get() : dst_clock;
            for (std::size_t r = 0U; r < n; ++r) {
                ClockTicks const tick = frameIndexToClockTicks(ts.getTimeFrameIndexAt(r), tf);
                out[r] = ClockTicksWindow{.start = tick, .end = tick};
            }
            break;
        }
        case RowType::Interval: {
            auto const ivs = rows.intervals();
            TimeFrame const * const tf =
                    rows.timeFrame() ? rows.timeFrame().get() : dst_clock;
            for (std::size_t r = 0U; r < n; ++r) {
                ClockTicks const s = frameIndexToClockTicks(ivs[r].start, tf);
                ClockTicks const e = frameIndexToClockTicks(ivs[r].end, tf);
                out[r] = ClockTicksWindow{.start = std::min(s, e), .end = std::max(s, e)};
            }
            break;
        }
        case RowType::EntityId: {
            auto const ids = rows.entityIds();
            std::vector<ResolvedEntityRouting> routing(n);
            reg.resolveBatchRouting(ids, routing);
            for (std::size_t r = 0U; r < n; ++r) {
                if (!routing[r].alive || routing[r].kind == EntityKind::ContainerEntity ||
                    routing[r].kind == EntityKind::TimeFrameEntity) {
                    continue;
                }
                if (routing[r].kind == EntityKind::IntervalEntity &&
                    routing[r].owner_container_id.isValid()) {
                    if (auto const iv_s = dm.getData<DigitalIntervalSeries>(
                                routing[r].owner_container_id)) {
                        if (auto const iv = iv_s->getIntervalByEntityId(ids[r])) {
                            out[r] = ClockTicksWindow{
                                    .start = std::min(iv->start, iv->end),
                                    .end = std::max(iv->start, iv->end)};
                            continue;
                        }
                    }
                }
                if (auto const tick = dm.resolveEntityClockTicks(ids[r])) {
                    out[r] = ClockTicksWindow{.start = *tick, .end = *tick};
                }
            }
            break;
        }
        case RowType::Ordinal: {
            if (slot0_data_vids.size() == 1U) {
                VersionedEntityId const s0_vid = slot0_data_vids.front();
                if (auto const s0_pay = dm.getPayload(s0_vid);
                    s0_pay.has_value() &&
                    !std::holds_alternative<std::shared_ptr<TensorData>>(*s0_pay)) {
                    std::shared_ptr<TimeFrame> s0_clk;
                    if (auto const meta = reg.containerMeta(s0_vid.id);
                        meta.has_value() && meta->clock_entity_id.isValid()) {
                        s0_clk = dm.getClock(meta->clock_entity_id);
                    }
                    auto const s0_wins = extractElementClockTicksWindows(*s0_pay, s0_clk.get());
                    if (s0_wins.size() == n) {
                        for (std::size_t r = 0U; r < n; ++r) {
                            out[r] = s0_wins[r];
                        }
                    }
                }
            }
            break;
        }
    }
    return out;
}

[[nodiscard]] std::vector<ClockTicksWindow> buildExternalHoldWindows(
        DataTypeVariant const & payload,
        std::span<ClockTicksWindow const> const elem_windows,
        TimeFrame const * const clock,
        bool const feeds_analog_external_slot) {
    std::vector<ClockTicksWindow> hold(elem_windows.begin(), elem_windows.end());
    bool const supports_preceding_frame_lookup =
            feeds_analog_external_slot ||
            std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(payload) ||
            std::holds_alternative<std::shared_ptr<RaggedAnalogTimeSeries>>(payload) ||
            std::holds_alternative<std::shared_ptr<PointData>>(payload);
    if (supports_preceding_frame_lookup && clock != nullptr && clock->getTotalFrameCount() > 1) {
        int const total_frames = clock->getTotalFrameCount();
        for (ClockTicksWindow & w: hold) {
            TimeFrameIndex const f = clock->getIndexAtTime(w.start, /*preceding=*/false);
            if (f.getValue() >= 0 && f.getValue() + 1 < total_frames &&
                clock->getTimeAtIndex(f) == w.start) {
                std::int64_t const next_tick =
                        clock->getTimeAtIndex(TimeFrameIndex{f.getValue() + 1}).getValue();
                if (next_tick > w.end.getValue()) {
                    w.end = ClockTicks{next_tick - 1};
                }
            }
        }
    }
    if (feeds_analog_external_slot ||
        std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(payload)) {
        for (std::size_t i = 0U; i < hold.size(); ++i) {
            std::int64_t const cur_start = elem_windows[i].start.getValue();
            std::optional<std::int64_t> min_next_start;
            for (ClockTicksWindow const & ew: elem_windows) {
                std::int64_t const cand = ew.start.getValue();
                if (cand > cur_start && (!min_next_start.has_value() || cand < *min_next_start)) {
                    min_next_start = cand;
                }
            }
            if (min_next_start.has_value() && *min_next_start - 1 > hold[i].end.getValue()) {
                hold[i].end = ClockTicks{*min_next_start - 1};
            }
        }
    }
    return hold;
}

struct TensorDagRootInfo {
    VersionedEntityId vid{};
    DataTypeVariant payload{};
    std::shared_ptr<TimeFrame> clock{};
    std::vector<ClockTicksWindow> elem_windows{};
    std::vector<ClockTicksWindow> external_hold_windows{};
    std::vector<ClockTicksWindow> analog_external_hold_windows{};
    bool feeds_slot0 = false;
    bool feeds_external_slot = false;
    bool feeds_analog_external_slot = false;
    bool slot0_has_temporal_stencil = false;
    std::unordered_set<std::size_t> cohort_rows{};
};

struct IntermediateOpReplayEntry {
    VersionedEntityId target_vid{};
    OpNode op{};
    std::unordered_set<EntityId> upstream_root_ids{};
};

void setPayloadTimeFrameIfUnset(
        DataTypeVariant & payload,
        std::shared_ptr<TimeFrame> const & clock) {
    if (!clock) {
        return;
    }
    std::visit(
            [&clock](auto & ptr) {
                if (!ptr) {
                    return;
                }
                if constexpr (requires {
                                  ptr->getTimeFrame();
                                  ptr->setTimeFrame(clock);
                              }) {
                    if (!ptr->getTimeFrame()) {
                        ptr->setTimeFrame(clock);
                    }
                }
            },
            payload);
}

[[nodiscard]] bool replayIntermediateOpIntoOverlay(
        DataManager const & dm,
        EntityRegistry const & reg,
        IntermediateOpReplayEntry const & entry,
        OverlayPayloadProvider & overlay) {
    if (!entry.op.steps.empty() && entry.op.steps.front().operation_name == "TensorDesign") {
        auto sub_td = TensorDesign::CompiledTensorDesignShadowOp::compile(entry.op, dm);
        if (!sub_td.has_value()) {
            return false;
        }
        auto sub_res = sub_td->evaluate(overlay);
        if (!sub_res.has_value() || !*sub_res) {
            return false;
        }
        overlay.putPayload(entry.target_vid, DataTypeVariant{*sub_res});
        return true;
    }

    std::optional<VersionedEntityId> in_vid;
    for (OpInputEdge const & in_edge: entry.op.inputs) {
        if (in_edge.kind == OpInputKind::DataContainer && in_edge.input_slot_idx == 0U &&
            in_edge.source.id.isValid()) {
            in_vid = in_edge.source;
            break;
        }
    }
    if (!in_vid.has_value()) {
        return false;
    }
    auto const in_payload = overlay.getPayload(*in_vid);
    if (!in_payload.has_value()) {
        return false;
    }

    Transforms::V2::Examples::PipelineDescriptor desc;
    for (std::size_t i = 0U; i < entry.op.steps.size(); ++i) {
        auto step_desc = Transforms::V2::makePipelineStepDescriptor(
                entry.op.steps[i].operation_name,
                entry.op.steps[i].params_json,
                "s_" + std::to_string(i));
        if (!step_desc.has_value()) {
            return false;
        }
        desc.steps.push_back(std::move(*step_desc));
    }
    auto loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(desc);
    if (!loaded) {
        return false;
    }

    Transforms::V2::ComputeContext ctx;
    ctx.payload_provider = &overlay;
    ctx.entity_registry = &reg;
    auto out_res = Transforms::V2::executePipeline(*in_payload, loaded.value(), ctx);
    if (!out_res.has_value()) {
        return false;
    }

    if (auto const meta = reg.containerMeta(entry.target_vid.id);
        meta.has_value() && meta->clock_entity_id.isValid()) {
        setPayloadTimeFrameIfUnset(*out_res, dm.getClock(meta->clock_entity_id));
    }
    if (auto const base_mid = dm.getPayload(entry.target_vid); base_mid.has_value()) {
        carryReplayedDiscreteEntityIds(*base_mid, *out_res);
    }
    overlay.putPayload(entry.target_vid, std::move(*out_res));
    return true;
}

[[nodiscard]] bool canReplayIntermediateOpBaseline(
        DataManager const & dm,
        EntityRegistry const & reg,
        VersionedEntityId const curr_vid,
        OpNode const & prod,
        std::span<VersionedEntityId const> const data_parents) {
    if (data_parents.empty() || prod.steps.empty()) {
        return false;
    }
    auto const live_curr = dm.getPayload(curr_vid);
    if (!live_curr.has_value()) {
        return false;
    }
    if (prod.steps.front().operation_name != "TensorDesign") {
        auto const curr_meta = reg.containerMeta(curr_vid.id);
        auto const parent_meta = reg.containerMeta(data_parents.front().id);
        if (!curr_meta.has_value() || !parent_meta.has_value() ||
            curr_meta->clock_entity_id != parent_meta->clock_entity_id) {
            return false;
        }
    }
    for (VersionedEntityId const p_vid: data_parents) {
        if (!dm.getPayload(p_vid).has_value()) {
            return false;
        }
    }
    OverlayPayloadProvider baseline_overlay(&dm);
    IntermediateOpReplayEntry const probe{.target_vid = curr_vid, .op = prod};
    if (!replayIntermediateOpIntoOverlay(dm, reg, probe, baseline_overlay)) {
        return false;
    }
    auto const replayed = baseline_overlay.getPayload(curr_vid);
    return replayed.has_value() &&
           hashContainerBitExact(*replayed) == hashContainerBitExact(*live_curr);
}

[[nodiscard]] std::vector<VersionedEntityId> extractContainerCohortSlot0Members(
        DataManager const & dm,
        EntityRegistry const & reg,
        VersionedEntityId const node_vid,
        OpNode const & op) {
    if (op.steps.empty() || op.steps.front().operation_name != "TensorDesign") {
        return {};
    }
    auto const payload_opt = dm.getPayload(node_vid);
    if (!payload_opt.has_value()) {
        return {};
    }
    auto const * tptr = std::get_if<std::shared_ptr<TensorData>>(&*payload_opt);
    if (tptr == nullptr || !*tptr || (*tptr)->rowType() != RowType::EntityId) {
        return {};
    }
    auto const row_ids = (*tptr)->rows().entityIds();
    if (row_ids.empty()) {
        return {};
    }
    auto const first_slot = reg.getSlotIfAlive(row_ids.front());
    if (!first_slot.has_value() || first_slot->kind != EntityKind::ContainerEntity) {
        return {};
    }
    std::vector<VersionedEntityId> slot0_members;
    for (OpInputEdge const & ie: op.inputs) {
        if (ie.kind == OpInputKind::DataContainer && ie.input_slot_idx == 0U &&
            ie.source.id.isValid()) {
            slot0_members.push_back(ie.source);
        }
    }
    if (slot0_members.size() != row_ids.size()) {
        return {};
    }
    return slot0_members;
}

void resolveExpandedSubgraphSlot0Ancestors(
        DataManager const & dm,
        EntityRegistry const & reg,
        VersionedEntityId const start_vid,
        std::size_t const start_idx,
        VersionedEntityId const td_vid,
        OpNode const & td_op,
        std::span<IntermediateOpReplayEntry const> const intermediate_ops,
        std::unordered_map<EntityId, std::unordered_set<EntityId>> const & leaf_roots_by_node,
        VersionedEntityId const target_root_vid,
        std::size_t const n_src,
        std::unordered_set<std::size_t> & claimed,
        bool & hit_time_grouped_on_path) {
    std::vector<std::pair<VersionedEntityId, std::size_t>> work;
    work.emplace_back(start_vid, start_idx);
    while (!work.empty()) {
        auto const [curr_vid, curr_idx] = work.back();
        work.pop_back();
        if (curr_vid == target_root_vid) {
            if (curr_idx < n_src) {
                claimed.insert(curr_idx);
            }
            continue;
        }
        OpNode const * op_ptr = nullptr;
        if (curr_vid == td_vid) {
            op_ptr = &td_op;
        } else {
            for (IntermediateOpReplayEntry const & mid: intermediate_ops) {
                if (mid.target_vid == curr_vid) {
                    op_ptr = &mid.op;
                    break;
                }
            }
        }
        if (op_ptr == nullptr) {
            continue;
        }
        // ContainerCohort op (at any hop depth): row `curr_idx` aggregates the entire container
        // `cohort_members[curr_idx]` and is isolated from sibling cohort containers.
        if (auto const cohort_members =
                    extractContainerCohortSlot0Members(dm, reg, curr_vid, *op_ptr);
            !cohort_members.empty()) {
            if (curr_idx < cohort_members.size()) {
                VersionedEntityId const member_vid = cohort_members[curr_idx];
                bool feeds_member = (member_vid == target_root_vid);
                if (!feeds_member) {
                    if (auto const it = leaf_roots_by_node.find(member_vid.id);
                        it != leaf_roots_by_node.end()) {
                        feeds_member = it->second.contains(target_root_vid.id);
                    }
                }
                if (feeds_member) {
                    for (std::size_t s = 0U; s < n_src; ++s) {
                        claimed.insert(s);
                    }
                }
            }
            continue;
        }
        OpOutputEdge const * out_e = nullptr;
        for (OpOutputEdge const & oe: op_ptr->outputs) {
            if (oe.target == curr_vid) {
                out_e = &oe;
                break;
            }
        }
        if (out_e == nullptr) {
            continue;
        }
        std::optional<VersionedEntityId> parent_vid;
        for (OpInputEdge const & ie: op_ptr->inputs) {
            if (ie.kind == OpInputKind::DataContainer &&
                ie.input_slot_idx == out_e->mapping_input_slot && ie.source.id.isValid()) {
                parent_vid = ie.source;
                break;
            }
        }
        if (!parent_vid.has_value()) {
            continue;
        }
        std::vector<std::size_t> parent_indices;
        if (Lineage::tryMapDstToSrcIndices(out_e->mapping, curr_idx, parent_indices)) {
            for (std::size_t const p_idx: parent_indices) {
                work.emplace_back(*parent_vid, p_idx);
            }
        } else {
            hit_time_grouped_on_path = true;
        }
    }
}

}// namespace

MetamorphicVerificationReport verifyTensorDesignMetamorphicLineage(
        DataManager const & dm,
        EntityId const tensor_container_id,
        std::mt19937_64 & rng,
        std::size_t const max_sampled_rows) {
    MetamorphicVerificationReport report;

    EntityRegistry const * const reg = dm.entityRegistry();
    if (reg == nullptr) {
        report.ok = false;
        report.violations.emplace_back("DataManager has null EntityRegistry");
        return report;
    }
    auto const dst_tensor = dm.getData<TensorData>(tensor_container_id);
    if (!dst_tensor) {
        report.ok = false;
        report.violations.emplace_back("Target designed TensorData container not found");
        return report;
    }
    std::size_t const n_rows = dst_tensor->numRows();
    std::size_t const n_cols = dst_tensor->numColumns();
    if (n_rows == 0U || n_cols == 0U) {
        return report;
    }

    VersionedEntityId const dst_vid = reg->versionedId(tensor_container_id);
    auto const td_op_opt = reg->findProducerOp(dst_vid);
    if (!td_op_opt.has_value() || td_op_opt->steps.empty() ||
        td_op_opt->steps.front().operation_name != "TensorDesign") {
        report.ok = false;
        report.violations.emplace_back("Target TensorData is missing a 'TensorDesign' producer OpNode");
        return report;
    }
    OpOutputEdge const * td_out_edge = nullptr;
    for (OpOutputEdge const & e: td_op_opt->outputs) {
        if (e.target == dst_vid) {
            td_out_edge = &e;
            break;
        }
    }
    if (td_out_edge == nullptr) {
        report.ok = false;
        report.violations.emplace_back("TensorDesign OpNode is missing matching OpOutputEdge");
        return report;
    }

    auto const shadow_op = TensorDesign::CompiledTensorDesignShadowOp::compile(*td_op_opt, dm);
    if (!shadow_op.has_value()) {
        report.ok = false;
        report.violations.emplace_back("CompiledTensorDesignShadowOp::compile failed");
        return report;
    }

    // Detect ContainerCohort vs ElementGroup vs DataContainer/TimeFrame row structure
    std::vector<VersionedEntityId> slot0_data_vids;
    for (OpInputEdge const & in_e: td_op_opt->inputs) {
        if (in_e.kind == OpInputKind::DataContainer && in_e.input_slot_idx == 0U &&
            in_e.source.id.isValid()) {
            slot0_data_vids.push_back(in_e.source);
        }
    }
    bool is_container_cohort = false;
    bool is_element_group = false;
    if (dst_tensor->rowType() == RowType::EntityId) {
        auto const row_ids = dst_tensor->rows().entityIds();
        if (!row_ids.empty()) {
            auto const slot0_meta = reg->getSlotIfAlive(row_ids.front());
            is_container_cohort =
                    slot0_meta.has_value() && slot0_meta->kind == EntityKind::ContainerEntity &&
                    slot0_data_vids.size() == n_rows;
            is_element_group =
                    !is_container_cohort &&
                    (!slot0_meta.has_value() || slot0_meta->kind != EntityKind::ContainerEntity) &&
                    std::holds_alternative<Lineage::PiecewiseRunMap>(td_out_edge->mapping) &&
                    std::get<Lineage::PiecewiseRunMap>(td_out_edge->mapping).runs().empty() &&
                    std::get<Lineage::PiecewiseRunMap>(td_out_edge->mapping).outliers().empty();
        }
    }

    // Iteratively walk upstream DataContainer DAG (filtering out TimeFrameClock and ConditionFactor edges)
    std::unordered_map<EntityId, TensorDagRootInfo> roots_by_id;
    std::vector<IntermediateOpReplayEntry> intermediate_ops;
    std::unordered_set<EntityId> visited_intermediate;
    std::unordered_map<EntityId, std::unordered_set<EntityId>> leaf_roots_by_node;

    struct ParentEdgeRef {
        VersionedEntityId vid{};
        bool is_external_slot = false;
    };

    struct DagWalkFrame {
        VersionedEntityId curr_vid{};
        bool via_slot0 = false;
        bool via_ext = false;
        bool via_analog_ext = false;
        bool temporal_on_path = false;
        std::optional<std::size_t> cohort_row{};
        bool expanded = false;
        std::optional<OpNode> prod{};
        std::vector<ParentEdgeRef> data_parents{};
    };

    auto is_analog_payload = [&](VersionedEntityId const vid) -> bool {
        if (auto const pay = dm.getPayload(vid); pay.has_value()) {
            return std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(*pay) ||
                   std::holds_alternative<std::shared_ptr<RaggedAnalogTimeSeries>>(*pay);
        }
        return false;
    };

    auto collect_branch_iterative = [&](VersionedEntityId const start_vid,
                                        bool const via_slot0,
                                        bool const via_ext,
                                        bool const via_analog_ext,
                                        bool const initial_temporal,
                                        std::optional<std::size_t> const cohort_row) {
        std::vector<DagWalkFrame> stack;
        stack.push_back(DagWalkFrame{
                .curr_vid = start_vid,
                .via_slot0 = via_slot0,
                .via_ext = via_ext,
                .via_analog_ext = via_analog_ext,
                .temporal_on_path = initial_temporal,
                .cohort_row = cohort_row});

        while (!stack.empty()) {
            DagWalkFrame frame = std::move(stack.back());
            stack.pop_back();

            if (frame.expanded) {
                std::unordered_set<EntityId> leaf_roots;
                for (ParentEdgeRef const & p_ref: frame.data_parents) {
                    if (auto const it = leaf_roots_by_node.find(p_ref.vid.id);
                        it != leaf_roots_by_node.end()) {
                        leaf_roots.insert(it->second.begin(), it->second.end());
                    }
                }
                leaf_roots_by_node[frame.curr_vid.id].insert(leaf_roots.begin(), leaf_roots.end());
                if (frame.prod.has_value() &&
                    visited_intermediate.insert(frame.curr_vid.id).second) {
                    intermediate_ops.push_back(IntermediateOpReplayEntry{
                            .target_vid = frame.curr_vid,
                            .op = std::move(*frame.prod),
                            .upstream_root_ids = std::move(leaf_roots)});
                }
                continue;
            }

            frame.prod = reg->findProducerOp(frame.curr_vid);
            bool step_has_temporal = frame.temporal_on_path;
            if (frame.prod.has_value()) {
                for (OpOutputEdge const & oe: frame.prod->outputs) {
                    if (oe.target == frame.curr_vid &&
                        !std::holds_alternative<PointwiseCoupling>(oe.stencil)) {
                        step_has_temporal = true;
                    }
                }
                std::vector<VersionedEntityId> parent_vids;
                for (OpInputEdge const & ie: frame.prod->inputs) {
                    if (ie.kind == OpInputKind::DataContainer && ie.source.id.isValid()) {
                        frame.data_parents.push_back(ParentEdgeRef{
                                .vid = ie.source,
                                .is_external_slot = (ie.input_slot_idx != 0U)});
                        parent_vids.push_back(ie.source);
                    }
                }
                if (!canReplayIntermediateOpBaseline(
                            dm, *reg, frame.curr_vid, *frame.prod, parent_vids)) {
                    frame.data_parents.clear();
                    step_has_temporal = frame.temporal_on_path;
                }
            }

            if (!frame.prod.has_value() || frame.data_parents.empty()) {
                auto const payload_opt = dm.getPayload(frame.curr_vid);
                if (!payload_opt.has_value()) {
                    continue;
                }
                auto [it, inserted] = roots_by_id.try_emplace(frame.curr_vid.id);
                if (inserted) {
                    it->second.vid = frame.curr_vid;
                    it->second.payload = *payload_opt;
                    if (auto const meta = reg->containerMeta(frame.curr_vid.id);
                        meta.has_value() && meta->clock_entity_id.isValid()) {
                        it->second.clock = dm.getClock(meta->clock_entity_id);
                    }
                    it->second.elem_windows =
                            extractElementClockTicksWindows(*payload_opt, it->second.clock.get());
                    it->second.external_hold_windows = buildExternalHoldWindows(
                            *payload_opt, it->second.elem_windows, it->second.clock.get(), false);
                    it->second.analog_external_hold_windows = buildExternalHoldWindows(
                            *payload_opt, it->second.elem_windows, it->second.clock.get(), true);
                }
                it->second.feeds_slot0 = it->second.feeds_slot0 || frame.via_slot0;
                it->second.feeds_external_slot = it->second.feeds_external_slot || frame.via_ext;
                it->second.feeds_analog_external_slot =
                        it->second.feeds_analog_external_slot || frame.via_analog_ext;
                it->second.slot0_has_temporal_stencil =
                        it->second.slot0_has_temporal_stencil ||
                        (frame.via_slot0 && step_has_temporal);
                if (frame.cohort_row.has_value()) {
                    it->second.cohort_rows.insert(*frame.cohort_row);
                }
                leaf_roots_by_node[frame.curr_vid.id].insert(frame.curr_vid.id);
                continue;
            }

            std::vector<ParentEdgeRef> const parents = frame.data_parents;
            bool const parent_via_slot0 = frame.via_slot0;
            bool const parent_via_ext = frame.via_ext;
            bool const parent_via_analog_ext = frame.via_analog_ext;
            std::optional<std::size_t> const parent_cohort_row = frame.cohort_row;
            frame.expanded = true;
            stack.push_back(std::move(frame));
            for (ParentEdgeRef const & p_ref: std::views::reverse(parents)) {
                bool const child_via_ext = parent_via_ext || p_ref.is_external_slot;
                bool const child_via_slot0 = parent_via_slot0 && !p_ref.is_external_slot;
                bool const child_via_analog_ext =
                        parent_via_analog_ext ||
                        (p_ref.is_external_slot && is_analog_payload(p_ref.vid));
                stack.push_back(DagWalkFrame{
                        .curr_vid = p_ref.vid,
                        .via_slot0 = child_via_slot0,
                        .via_ext = child_via_ext,
                        .via_analog_ext = child_via_analog_ext,
                        .temporal_on_path = step_has_temporal,
                        .cohort_row = parent_cohort_row});
            }
        }
    };

    bool const td_has_temporal_stencil =
            !std::holds_alternative<PointwiseCoupling>(td_out_edge->stencil);
    bool const has_only_slot0_data_inputs =
            std::ranges::none_of(td_op_opt->inputs, [](OpInputEdge const & e) {
                return e.kind == OpInputKind::DataContainer && e.input_slot_idx != 0U;
            });
    std::size_t slot0_ord = 0U;
    for (OpInputEdge const & in_e: td_op_opt->inputs) {
        if (in_e.kind != OpInputKind::DataContainer || !in_e.source.id.isValid()) {
            continue;
        }
        bool const is_s0 = (in_e.input_slot_idx == 0U);
        bool is_analog_ext = false;
        if (!is_s0) {
            if (auto const ext_pay = dm.getPayload(in_e.source); ext_pay.has_value()) {
                is_analog_ext =
                        std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(*ext_pay) ||
                        std::holds_alternative<std::shared_ptr<RaggedAnalogTimeSeries>>(*ext_pay);
            }
        }
        std::optional<std::size_t> cohort_r;
        if (is_s0 && is_container_cohort) {
            cohort_r = slot0_ord;
        }
        if (is_s0) {
            ++slot0_ord;
        }
        collect_branch_iterative(
                in_e.source,
                is_s0,
                !is_s0,
                is_analog_ext,
                is_s0 && td_has_temporal_stencil && has_only_slot0_data_inputs,
                cohort_r);
    }

    if (roots_by_id.empty()) {
        return report;
    }

    std::shared_ptr<TimeFrame> const dst_clock = [&]() -> std::shared_ptr<TimeFrame> {
        if (auto const meta = reg->containerMeta(tensor_container_id);
            meta.has_value() && meta->clock_entity_id.isValid()) {
            return dm.getClock(meta->clock_entity_id);
        }
        return nullptr;
    }();
    auto const clock_lookup = [&dm](EntityId const clock_id) -> std::shared_ptr<TimeFrame const> {
        return dm.getClock(clock_id);
    };

    auto const row_windows =
            extractTensorRowQueryWindows(dm, *reg, *dst_tensor, slot0_data_vids, dst_clock.get());
    auto const base_row_digests = hashTensorRowCellsCanonical(*dst_tensor);
    auto const sampled_rows =
            sampleIndices(n_rows, std::max<std::size_t>(1U, max_sampled_rows), rng);

    std::vector<EntityId> sorted_root_ids;
    sorted_root_ids.reserve(roots_by_id.size());
    for (auto const & [rid, _]: roots_by_id) {
        sorted_root_ids.push_back(rid);
    }
    std::ranges::sort(sorted_root_ids, [](EntityId const a, EntityId const b) { return a.id < b.id; });

    for (std::size_t const j: sampled_rows) {
        ++report.sampled_outputs_checked;
        ClockTicksWindow const probe_win =
                row_windows[j].value_or(ClockTicksWindow{.start = ClockTicks{0}, .end = ClockTicks{0}});
        ClockTicksWindow const base_inf =
                reg->resolveInfluenceWindow(dst_vid, probe_win, clock_lookup);
        if (base_inf.couples_entire_session) {
            ++report.global_coupling_outputs;
            continue;
        }

        auto const slot0_roots_j = reg->resolveElementToRoots(dst_vid, j);

        // Also resolve direct EntityId owner ancestry (ElementGroup & borrowed/foreign-key EntityIds)
        std::vector<std::pair<VersionedEntityId, std::size_t>> eid_owner_roots_j;
        std::optional<std::pair<VersionedEntityId, std::size_t>> direct_owner_j;
        if (dst_tensor->rowType() == RowType::EntityId) {
            EntityId const row_eid = dst_tensor->rows().entityIds()[j];
            std::vector<ResolvedEntityRouting> one_route(1U);
            reg->resolveBatchRouting(std::span<EntityId const>{&row_eid, 1U}, one_route);
            if (one_route[0].alive && one_route[0].owner_container_id.isValid() &&
                one_route[0].kind != EntityKind::ContainerEntity) {
                VersionedEntityId const owner_vid =
                        reg->versionedId(one_route[0].owner_container_id);
                if (auto const owner_pay = dm.getPayload(owner_vid); owner_pay.has_value()) {
                    if (auto const flat_idx = findDiscreteElementFlatIndex(*owner_pay, row_eid)) {
                        direct_owner_j = std::pair{owner_vid, *flat_idx};
                        eid_owner_roots_j.emplace_back(owner_vid, *flat_idx);
                        auto resolved = reg->resolveElementToRoots(owner_vid, *flat_idx);
                        eid_owner_roots_j.insert(
                                eid_owner_roots_j.end(), resolved.begin(), resolved.end());
                    }
                }
            }
        }

        for (EntityId const root_id: sorted_root_ids) {
            TensorDagRootInfo const & root = roots_by_id.at(root_id);
            std::size_t const n_src = containerElementCount(root.payload);
            if (n_src == 0U || root.elem_windows.size() != n_src) {
                continue;
            }

            ClockTicksWindow inf_win = base_inf;
            if (row_windows[j].has_value()) {
                ClockTicksWindow const local_dilated = Lineage::dilateBackwardSupport(
                        *row_windows[j], td_out_edge->stencil, root.clock.get());
                inf_win.start = std::min(inf_win.start, local_dilated.start);
                inf_win.end = std::max(inf_win.end, local_dilated.end);
            }

            std::unordered_set<std::size_t> claimed;
            if (root.feeds_slot0) {
                if (is_container_cohort) {
                    if (root.cohort_rows.contains(j)) {
                        for (std::size_t s = 0U; s < n_src; ++s) {
                            claimed.insert(s);
                        }
                    }
                } else {
                    bool hit_time_grouped = false;
                    if (!is_element_group) {
                        for (auto const & [r_vid, r_idx]: slot0_roots_j) {
                            if (r_vid == root.vid && r_idx < n_src) {
                                claimed.insert(r_idx);
                            }
                        }
                        resolveExpandedSubgraphSlot0Ancestors(
                                dm, *reg, dst_vid, j, dst_vid, *td_op_opt, intermediate_ops,
                                leaf_roots_by_node, root.vid, n_src, claimed, hit_time_grouped);
                    }
                    for (auto const & [r_vid, r_idx]: eid_owner_roots_j) {
                        if (r_vid == root.vid && r_idx < n_src) {
                            claimed.insert(r_idx);
                        }
                    }
                    if (direct_owner_j.has_value()) {
                        resolveExpandedSubgraphSlot0Ancestors(
                                dm, *reg, direct_owner_j->first, direct_owner_j->second, dst_vid,
                                *td_op_opt, intermediate_ops, leaf_roots_by_node, root.vid, n_src,
                                claimed, hit_time_grouped);
                    }
                    if ((root.slot0_has_temporal_stencil || hit_time_grouped) &&
                        row_windows[j].has_value()) {
                        for (std::size_t s = 0U; s < n_src; ++s) {
                            if (inf_win.overlaps(root.elem_windows[s])) {
                                claimed.insert(s);
                            }
                        }
                    }
                }
            }

            if (root.feeds_external_slot) {
                if (row_windows[j].has_value()) {
                    auto const & hold_wins = root.feeds_analog_external_slot
                                                     ? root.analog_external_hold_windows
                                                     : root.external_hold_windows;
                    for (std::size_t s = 0U; s < n_src; ++s) {
                        if (inf_win.overlaps(hold_wins[s])) {
                            claimed.insert(s);
                        }
                    }
                } else if (j < n_src) {
                    claimed.insert(j);
                }
            }

            std::unordered_set<std::size_t> non_ancestors;
            for (std::size_t s = 0U; s < n_src; ++s) {
                if (!claimed.contains(s)) {
                    non_ancestors.insert(s);
                }
            }
            if (non_ancestors.empty()) {
                continue;
            }

            std::vector<ClockTicksWindow> forbidden;
            if ((root.feeds_external_slot || root.slot0_has_temporal_stencil) &&
                row_windows[j].has_value()) {
                forbidden.push_back(inf_win);
            }

            auto const root_prime = cloneWithPerturbedElements(
                    root.payload, non_ancestors, forbidden, root.clock.get(),
                    /*preserve_count_and_ids=*/true);
            if (!root_prime.has_value()) {
                continue;
            }

            OverlayPayloadProvider overlay(&dm);
            overlay.putPayload(root.vid, *root_prime);

            bool replay_ok = true;
            for (IntermediateOpReplayEntry const & mid: intermediate_ops) {
                if (mid.upstream_root_ids.contains(root.vid.id)) {
                    if (!replayIntermediateOpIntoOverlay(dm, *reg, mid, overlay)) {
                        replay_ok = false;
                        break;
                    }
                }
            }
            if (!replay_ok) {
                continue;
            }

            auto const cf_tensor = shadow_op->evaluate(overlay);
            if (!cf_tensor.has_value() || !*cf_tensor) {
                continue;
            }

            auto const cf_row_digests = hashTensorRowCellsCanonical(**cf_tensor);
            ++report.law_m1_checks;
            bool row_preserved = false;
            if (dst_tensor->rowType() == RowType::EntityId &&
                (*cf_tensor)->rowType() == RowType::EntityId) {
                EntityId const target_eid = dst_tensor->rows().entityIds()[j];
                auto const cf_eids = (*cf_tensor)->rows().entityIds();
                if (auto const it = std::ranges::find(cf_eids, target_eid); it != cf_eids.end()) {
                    auto const cf_idx =
                            static_cast<std::size_t>(std::distance(cf_eids.begin(), it));
                    row_preserved = (cf_idx < cf_row_digests.size() &&
                                     cf_row_digests[cf_idx] == base_row_digests[j]);
                }
            } else {
                bool const same_row_count = (cf_row_digests.size() == n_rows);
                row_preserved = digestPreserved(
                        base_row_digests[j], j, n_rows, !same_row_count, cf_row_digests);
            }
            if (!row_preserved) {
                report.ok = false;
                report.violations.push_back(
                        "TensorDesign Law M1 violation at row=" + std::to_string(j) +
                        " when perturbing " + std::to_string(non_ancestors.size()) +
                        " non-ancestor element(s) in root container EntityId{" +
                        std::to_string(root.vid.id.id) + "}");
            }
        }
    }

    return report;
}

}// namespace Neuralyzer::Entity::OracleV2

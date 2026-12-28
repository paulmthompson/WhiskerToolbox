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
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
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

/// Build an unbound counterfactual copy of @p src with elements at @p perturb_indices perturbed.
[[nodiscard]] std::optional<DataTypeVariant> cloneWithPerturbedElements(
        DataTypeVariant const & src,
        std::unordered_set<std::size_t> const & perturb_indices,
        std::span<ClockTicksWindow const> forbidden_windows,
        TimeFrame const * src_clock) {
    if (perturb_indices.empty()) {
        return std::nullopt;
    }

    return std::visit(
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
                        if (!shifted) {
                            perturbed = true;// Drop event when no non-colliding shift exists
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
                    std::vector<TimeFrameInterval> next_ivs;
                    next_ivs.reserve(n);
                    bool perturbed = false;
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameInterval const orig = ptr->getStoredInterval(i);
                        if (!perturb_indices.contains(i)) {
                            next_ivs.push_back(orig);
                            continue;
                        }
                        if (orig.end.getValue() > orig.start.getValue()) {
                            next_ivs.push_back(TimeFrameInterval{
                                    orig.start, TimeFrameIndex{orig.end.getValue() - 1}});
                        }
                        perturbed = true;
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
                        case RowType::TimeFrameIndex:
                            return DataTypeVariant{std::make_shared<TensorData>(
                                    TensorData::createTimeSeries2D(
                                            flat, n_rows, n_cols, rows.timeStoragePtr(),
                                            ptr->getTimeFrame(), cols))};
                        case RowType::Interval:
                            return DataTypeVariant{std::make_shared<TensorData>(
                                    TensorData::createFromIntervals(
                                            flat, n_rows, n_cols,
                                            std::vector<TimeFrameInterval>(
                                                    rows.intervals().begin(), rows.intervals().end()),
                                            ptr->getTimeFrame(), cols))};
                        case RowType::Ordinal:
                            return DataTypeVariant{std::make_shared<TensorData>(
                                    TensorData::createOrdinal2D(flat, n_rows, n_cols, cols))};
                        case RowType::EntityId:
                            return DataTypeVariant{std::make_shared<TensorData>(
                                    TensorData::createFromEntityIds(
                                            flat, n_rows, n_cols,
                                            std::vector<EntityId>(
                                                    rows.entityIds().begin(), rows.entityIds().end()),
                                            ptr->getTimeFrame(), cols))};
                    }
                }
                return std::nullopt;
            },
            src);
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

}// namespace Neuralyzer::Entity::OracleV2

/**
 * @file CommandProvenanceHelpers.cpp
 * @brief Implementation of shared command flat-index mapping builders and OpNode committers
 */

#include "CommandProvenanceHelpers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace commands::detail {

VersionedEntityId snapshotContainerVersion(DataManager const & dm, EntityId container_id) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    if (reg == nullptr || !container_id.isValid() || !dm.hasData(container_id)) {
        return {};
    }
    return reg->versionedId(container_id);
}

VersionedEntityId snapshotClockVersion(DataManager const & dm, EntityId clock_id) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    if (reg == nullptr || !clock_id.isValid() || !dm.hasTime(clock_id)) {
        return {};
    }
    return reg->versionedId(clock_id);
}

std::size_t countContainerElementsOrRows(DataTypeVariant const & var) {
    return std::visit(
            [](auto const & ptr) -> std::size_t {
                if (!ptr) {
                    return 0U;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    return ptr->getTotalEntryCount();
                } else if constexpr (std::is_same_v<DataT, AnalogTimeSeries>) {
                    return ptr->getNumSamples();
                } else if constexpr (std::is_same_v<DataT, RaggedAnalogTimeSeries>) {
                    return ptr->getTotalValueCount();
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries> ||
                                     std::is_same_v<DataT, DigitalIntervalSeries>) {
                    return ptr->size();
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    return ptr->numRows();
                } else {
                    return 0U;
                }
            },
            var);
}

std::vector<EntityId> snapshotOrderedDiscreteIds(DataTypeVariant const & var) {
    return std::visit(
            [](auto const & ptr) -> std::vector<EntityId> {
                std::vector<EntityId> ids;
                if (!ptr) {
                    return ids;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (!ptr->isStorageContiguous() || ptr->isLazy()) {
                        return ids;
                    }
                    auto const & cache = ptr->getStorageCache();
                    ids.reserve(cache.cache_size);
                    for (std::size_t i = 0U; i < cache.cache_size; ++i) {
                        ids.push_back(cache.getEntityId(i));
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (ptr->isView() || ptr->isLazy() || ptr->storesRelativeTimes()) {
                        return ids;
                    }
                    ids.reserve(ptr->size());
                    for (std::size_t i = 0U; i < ptr->size(); ++i) {
                        ids.push_back(ptr->getStoredEntityId(i));
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (ptr->isView() || ptr->isLazy()) {
                        return ids;
                    }
                    ids.reserve(ptr->size());
                    for (std::size_t i = 0U; i < ptr->size(); ++i) {
                        ids.push_back(ptr->getStoredEntityId(i));
                    }
                }
                return ids;
            },
            var);
}

std::vector<TimeFrameInterval> snapshotStoredIntervals(DigitalIntervalSeries const & series) {
    std::vector<TimeFrameInterval> ivs;
    if (series.isView() || series.isLazy()) {
        return ivs;
    }
    ivs.reserve(series.size());
    for (std::size_t i = 0U; i < series.size(); ++i) {
        ivs.push_back(series.getStoredInterval(i));
    }
    return ivs;
}

Neuralyzer::Entity::Lineage::PiecewiseRunMap buildPiecewiseRunMapFromPairs(
        std::span<std::pair<std::size_t, std::size_t> const> dst_src_pairs) {
    using namespace Neuralyzer::Entity::Lineage;
    if (dst_src_pairs.empty()) {
        return PiecewiseRunMap{};
    }

    std::vector<std::pair<std::size_t, std::size_t>> sorted(
            dst_src_pairs.begin(), dst_src_pairs.end());
    std::ranges::sort(sorted);
    sorted.erase(std::ranges::unique(sorted).begin(), sorted.end());

    // Partition into 1:1 per-dst entries (candidates for ContiguousIndexRun) vs multi-src-for-dst outliers
    std::vector<std::pair<std::size_t, std::size_t>> single_dst_pairs;
    std::vector<SparseIndexOutlier> outliers;
    single_dst_pairs.reserve(sorted.size());

    std::size_t i = 0U;
    while (i < sorted.size()) {
        std::size_t j = i + 1U;
        while (j < sorted.size() && sorted[j].first == sorted[i].first) {
            ++j;
        }
        if (j - i == 1U) {
            single_dst_pairs.push_back(sorted[i]);
        } else {
            for (std::size_t k = i; k < j; ++k) {
                outliers.push_back(SparseIndexOutlier{
                        .dst_idx = sorted[k].first,
                        .src_idx = sorted[k].second});
            }
        }
        i = j;
    }

    std::vector<ContiguousIndexRun> runs;
    std::size_t cursor = 0U;
    while (cursor < single_dst_pairs.size()) {
        std::size_t const run_dst = single_dst_pairs[cursor].first;
        std::size_t const run_src = single_dst_pairs[cursor].second;
        std::size_t count = 1U;
        while (cursor + count < single_dst_pairs.size() &&
               single_dst_pairs[cursor + count].first == run_dst + count &&
               single_dst_pairs[cursor + count].second == run_src + count) {
            ++count;
        }
        runs.push_back(ContiguousIndexRun{
                .dst_start = run_dst,
                .src_start = run_src,
                .count = count});
        cursor += count;
    }

    return PiecewiseRunMap(std::move(runs), std::move(outliers));
}

Neuralyzer::Entity::Lineage::OpNodeId commitCopyElementsOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        VersionedEntityId dst_before_vid,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        std::span<std::pair<std::size_t, std::size_t> const> copied_from_src_pairs,
        std::span<Neuralyzer::Entity::Lineage::SparseIndexOutlier const> copied_src_outliers,
        std::span<std::pair<std::size_t, std::size_t> const> retained_dst_pairs,
        std::span<Neuralyzer::Entity::Lineage::SparseIndexOutlier const> absorbed_dst_outliers,
        std::string const & operation_name,
        std::string const & params_json) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !src_before_vid.isValid() || !dst_before_vid.isValid()) {
        return 0U;
    }
    VersionedEntityId const dst_after_vid = snapshotContainerVersion(dm, dst_before_vid.id);
    if (!dst_after_vid.isValid() || dst_after_vid.version <= dst_before_vid.version) {
        return 0U;
    }

    auto make_map = [](std::span<std::pair<std::size_t, std::size_t> const> pairs,
                       std::span<SparseIndexOutlier const> extra_outliers) -> PiecewiseRunMap {
        PiecewiseRunMap const base = buildPiecewiseRunMapFromPairs(pairs);
        std::vector<ContiguousIndexRun> runs(base.runs().begin(), base.runs().end());
        std::vector<SparseIndexOutlier> outliers(
                base.outliers().begin(), base.outliers().end());
        outliers.insert(outliers.end(), extra_outliers.begin(), extra_outliers.end());
        return PiecewiseRunMap(std::move(runs), std::move(outliers));
    };

    if (src_before_vid.id == dst_before_vid.id) {
        std::vector<std::pair<std::size_t, std::size_t>> combined;
        combined.reserve(copied_from_src_pairs.size() + retained_dst_pairs.size());
        combined.insert(
                combined.end(), copied_from_src_pairs.begin(), copied_from_src_pairs.end());
        combined.insert(combined.end(), retained_dst_pairs.begin(), retained_dst_pairs.end());

        std::vector<SparseIndexOutlier> combined_outliers;
        combined_outliers.reserve(copied_src_outliers.size() + absorbed_dst_outliers.size());
        combined_outliers.insert(
                combined_outliers.end(), copied_src_outliers.begin(), copied_src_outliers.end());
        combined_outliers.insert(
                combined_outliers.end(),
                absorbed_dst_outliers.begin(),
                absorbed_dst_outliers.end());

        return reg->commitOpNode(OpNode{
                .inputs = {OpInputEdge{
                        .source = src_before_vid,
                        .kind = OpInputKind::DataContainer,
                        .input_slot_idx = 0U}},
                .outputs = {OpOutputEdge{
                        .target = dst_after_vid,
                        .mapping = make_map(combined, combined_outliers),
                        .stencil = PointwiseCoupling{},
                        .mapping_input_slot = 0U}},
                .steps = {StepRecipe{
                        .operation_name = operation_name,
                        .params_json = params_json}}});
    }

    std::vector<OpInputEdge> inputs{
            OpInputEdge{
                    .source = src_before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U},
            OpInputEdge{
                    .source = dst_before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 1U}};

    if (src_clock_id.isValid() && dst_clock_id.isValid() && src_clock_id != dst_clock_id) {
        if (VersionedEntityId const s_clk = snapshotClockVersion(dm, src_clock_id);
            s_clk.isValid()) {
            inputs.push_back(OpInputEdge{
                    .source = s_clk,
                    .kind = OpInputKind::TimeFrameClock,
                    .input_slot_idx = 0U});
        }
        if (VersionedEntityId const d_clk = snapshotClockVersion(dm, dst_clock_id);
            d_clk.isValid()) {
            inputs.push_back(OpInputEdge{
                    .source = d_clk,
                    .kind = OpInputKind::TimeFrameClock,
                    .input_slot_idx = 1U});
        }
    }

    std::vector<OpOutputEdge> outputs;
    outputs.push_back(OpOutputEdge{
            .target = dst_after_vid,
            .mapping = make_map(copied_from_src_pairs, copied_src_outliers),
            .stencil = PointwiseCoupling{},
            .mapping_input_slot = 0U});
    if (!retained_dst_pairs.empty() || !absorbed_dst_outliers.empty()) {
        outputs.push_back(OpOutputEdge{
                .target = dst_after_vid,
                .mapping = make_map(retained_dst_pairs, absorbed_dst_outliers),
                .stencil = PointwiseCoupling{},
                .mapping_input_slot = 1U});
    }

    return reg->commitOpNode(OpNode{
            .inputs = std::move(inputs),
            .outputs = std::move(outputs),
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}});
}

Neuralyzer::Entity::Lineage::OpNodeId commitPartitionTransferOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        std::span<EntityId const> src_before_ids,
        VersionedEntityId dst_before_vid,
        std::span<EntityId const> dst_before_ids,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        std::string const & operation_name,
        std::string const & params_json) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !src_before_vid.isValid() || !dst_before_vid.isValid() ||
        src_before_vid.id == dst_before_vid.id) {
        return 0U;
    }

    VersionedEntityId const src_after_vid = snapshotContainerVersion(dm, src_before_vid.id);
    VersionedEntityId const dst_after_vid = snapshotContainerVersion(dm, dst_before_vid.id);
    if (!src_after_vid.isValid() || !dst_after_vid.isValid()) {
        return 0U;
    }
    if (src_after_vid.version <= src_before_vid.version &&
        dst_after_vid.version <= dst_before_vid.version) {
        return 0U;
    }

    auto const src_after_var = dm.getDataVariant(src_before_vid.id);
    auto const dst_after_var = dm.getDataVariant(dst_before_vid.id);
    if (!src_after_var.has_value() || !dst_after_var.has_value()) {
        return 0U;
    }
    std::vector<EntityId> const src_after_ids = snapshotOrderedDiscreteIds(*src_after_var);
    std::vector<EntityId> const dst_after_ids = snapshotOrderedDiscreteIds(*dst_after_var);

    std::unordered_map<EntityId, std::size_t> src_before_pos;
    src_before_pos.reserve(src_before_ids.size());
    for (std::size_t s = 0U; s < src_before_ids.size(); ++s) {
        if (src_before_ids[s].isValid()) {
            src_before_pos.emplace(src_before_ids[s], s);
        }
    }

    std::unordered_map<EntityId, std::size_t> dst_before_pos;
    dst_before_pos.reserve(dst_before_ids.size());
    for (std::size_t s = 0U; s < dst_before_ids.size(); ++s) {
        if (dst_before_ids[s].isValid()) {
            dst_before_pos.emplace(dst_before_ids[s], s);
        }
    }

    std::vector<OpInputEdge> inputs{
            OpInputEdge{
                    .source = src_before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U},
            OpInputEdge{
                    .source = dst_before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 1U}};

    if (src_clock_id.isValid() && dst_clock_id.isValid() && src_clock_id != dst_clock_id) {
        if (VersionedEntityId const s_clk = snapshotClockVersion(dm, src_clock_id);
            s_clk.isValid()) {
            inputs.push_back(OpInputEdge{
                    .source = s_clk,
                    .kind = OpInputKind::TimeFrameClock,
                    .input_slot_idx = 0U});
        }
        if (VersionedEntityId const d_clk = snapshotClockVersion(dm, dst_clock_id);
            d_clk.isValid()) {
            inputs.push_back(OpInputEdge{
                    .source = d_clk,
                    .kind = OpInputKind::TimeFrameClock,
                    .input_slot_idx = 1U});
        }
    }

    std::vector<OpOutputEdge> outputs;

    if (src_after_vid.version > src_before_vid.version) {
        std::vector<std::size_t> survivors;
        survivors.reserve(src_after_ids.size());
        for (EntityId const eid: src_after_ids) {
            if (auto const it = src_before_pos.find(eid); it != src_before_pos.end()) {
                survivors.push_back(it->second);
            }
        }
        outputs.push_back(OpOutputEdge{
                .target = src_after_vid,
                .mapping = BitmaskSurvivor1To1::fromSurvivorIndices(
                        src_before_ids.size(), survivors),
                .stencil = PointwiseCoupling{},
                .mapping_input_slot = 0U});
    }

    if (dst_after_vid.version > dst_before_vid.version) {
        std::vector<std::pair<std::size_t, std::size_t>> moved_pairs;
        std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
        for (std::size_t d = 0U; d < dst_after_ids.size(); ++d) {
            EntityId const eid = dst_after_ids[d];
            if (auto const it_s = src_before_pos.find(eid); it_s != src_before_pos.end()) {
                moved_pairs.emplace_back(d, it_s->second);
            } else if (auto const it_d = dst_before_pos.find(eid); it_d != dst_before_pos.end()) {
                retained_pairs.emplace_back(d, it_d->second);
            }
        }
        outputs.push_back(OpOutputEdge{
                .target = dst_after_vid,
                .mapping = buildPiecewiseRunMapFromPairs(moved_pairs),
                .stencil = PointwiseCoupling{},
                .mapping_input_slot = 0U});
        if (!retained_pairs.empty()) {
            outputs.push_back(OpOutputEdge{
                    .target = dst_after_vid,
                    .mapping = buildPiecewiseRunMapFromPairs(retained_pairs),
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 1U});
        }
    }

    if (outputs.empty()) {
        return 0U;
    }

    return reg->commitOpNode(OpNode{
            .inputs = std::move(inputs),
            .outputs = std::move(outputs),
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}});
}

Neuralyzer::Entity::Lineage::OpNodeId commitIntervalMutationOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        std::span<TimeFrameInterval const> before_intervals,
        std::span<EntityId const> before_ids,
        DigitalIntervalSeries const & after_series,
        std::string const & operation_name,
        std::string const & params_json) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !before_vid.isValid()) {
        return 0U;
    }
    VersionedEntityId const after_vid = snapshotContainerVersion(dm, before_vid.id);
    if (!after_vid.isValid() || after_vid.version <= before_vid.version) {
        return 0U;
    }

    std::size_t const n_before = std::min(before_intervals.size(), before_ids.size());
    std::unordered_map<EntityId, std::size_t> before_pos_by_id;
    before_pos_by_id.reserve(n_before);
    for (std::size_t s = 0U; s < n_before; ++s) {
        if (before_ids[s].isValid()) {
            before_pos_by_id.emplace(before_ids[s], s);
        }
    }

    std::unordered_set<EntityId> after_id_set;
    after_id_set.reserve(after_series.size());
    for (std::size_t d = 0U; d < after_series.size(); ++d) {
        EntityId const eid = after_series.getStoredEntityId(d);
        if (eid.isValid()) {
            after_id_set.insert(eid);
        }
    }

    std::vector<std::pair<std::size_t, std::size_t>> run_pairs;
    std::vector<SparseIndexOutlier> outliers;

    for (std::size_t d = 0U; d < after_series.size(); ++d) {
        EntityId const after_id = after_series.getStoredEntityId(d);
        TimeFrameInterval const after_iv = after_series.getStoredInterval(d);

        if (auto const it = before_pos_by_id.find(after_id); it != before_pos_by_id.end()) {
            std::size_t const s = it->second;
            if (before_intervals[s] == after_iv) {
                run_pairs.emplace_back(d, s);
                continue;
            }
            outliers.push_back(SparseIndexOutlier{.dst_idx = d, .src_idx = s});
        }

        // Newly minted or coalesced interval: connect to any retired pre-existing intervals overlapping it
        for (std::size_t s = 0U; s < n_before; ++s) {
            if (after_id_set.contains(before_ids[s])) {
                continue;
            }
            TimeFrameInterval const & b_iv = before_intervals[s];
            if (b_iv.start <= after_iv.end && after_iv.start <= b_iv.end) {
                outliers.push_back(SparseIndexOutlier{.dst_idx = d, .src_idx = s});
            }
        }
    }

    PiecewiseRunMap const base_runs = buildPiecewiseRunMapFromPairs(run_pairs);
    std::vector<ContiguousIndexRun> runs(base_runs.runs().begin(), base_runs.runs().end());
    outliers.insert(outliers.end(), base_runs.outliers().begin(), base_runs.outliers().end());

    return reg->commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{
                    .target = after_vid,
                    .mapping = PiecewiseRunMap(std::move(runs), std::move(outliers)),
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 0U}},
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}});
}

Neuralyzer::Entity::Lineage::OpNodeId commitSurvivorDeletionOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        std::span<EntityId const> before_ids,
        std::string const & operation_name,
        std::string const & params_json) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !before_vid.isValid()) {
        return 0U;
    }
    VersionedEntityId const after_vid = snapshotContainerVersion(dm, before_vid.id);
    if (!after_vid.isValid() || after_vid.version <= before_vid.version) {
        return 0U;
    }
    auto const after_var = dm.getDataVariant(before_vid.id);
    if (!after_var.has_value()) {
        return 0U;
    }
    std::vector<EntityId> const after_ids = snapshotOrderedDiscreteIds(*after_var);

    std::unordered_map<EntityId, std::size_t> before_pos;
    before_pos.reserve(before_ids.size());
    for (std::size_t s = 0U; s < before_ids.size(); ++s) {
        if (before_ids[s].isValid()) {
            before_pos.emplace(before_ids[s], s);
        }
    }

    std::vector<std::size_t> survivors;
    survivors.reserve(after_ids.size());
    for (EntityId const eid: after_ids) {
        if (auto const it = before_pos.find(eid); it != before_pos.end()) {
            survivors.push_back(it->second);
        }
    }

    return reg->commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{
                    .target = after_vid,
                    .mapping = BitmaskSurvivor1To1::fromSurvivorIndices(
                            before_ids.size(), survivors),
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 0U}},
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}});
}

Neuralyzer::Entity::Lineage::OpNodeId commitElementRestorationOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        std::span<EntityId const> before_ids,
        std::string const & operation_name,
        std::string const & params_json) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !before_vid.isValid()) {
        return 0U;
    }
    VersionedEntityId const after_vid = snapshotContainerVersion(dm, before_vid.id);
    if (!after_vid.isValid() || after_vid.version <= before_vid.version) {
        return 0U;
    }
    auto const after_var = dm.getDataVariant(before_vid.id);
    if (!after_var.has_value()) {
        return 0U;
    }
    std::vector<EntityId> const after_ids = snapshotOrderedDiscreteIds(*after_var);

    std::unordered_map<EntityId, std::size_t> before_pos;
    before_pos.reserve(before_ids.size());
    for (std::size_t s = 0U; s < before_ids.size(); ++s) {
        if (before_ids[s].isValid()) {
            before_pos.emplace(before_ids[s], s);
        }
    }

    std::vector<std::pair<std::size_t, std::size_t>> retained_pairs;
    for (std::size_t d = 0U; d < after_ids.size(); ++d) {
        if (auto const it = before_pos.find(after_ids[d]); it != before_pos.end()) {
            retained_pairs.emplace_back(d, it->second);
        }
    }

    return reg->commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{
                    .target = after_vid,
                    .mapping = buildPiecewiseRunMapFromPairs(retained_pairs),
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 0U}},
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}});
}

}// namespace commands::detail

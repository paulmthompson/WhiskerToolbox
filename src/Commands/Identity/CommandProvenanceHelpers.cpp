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
        PiecewiseRunMap const base = PiecewiseRunMap::fromIndexPairs(pairs);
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

Neuralyzer::Entity::Lineage::OpNodeId commitTransferReceiptOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        VersionedEntityId dst_before_vid,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        Neuralyzer::Entity::Lineage::TransferReceipt receipt,
        Neuralyzer::Entity::Lineage::StepRecipe recipe) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (!receipt || reg == nullptr || !src_before_vid.isValid() || !dst_before_vid.isValid() ||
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
        outputs.push_back(OpOutputEdge{
                .target = src_after_vid,
                .mapping = std::move(receipt.src_survivors),
                .stencil = PointwiseCoupling{},
                .mapping_input_slot = 0U});
    }
    if (dst_after_vid.version > dst_before_vid.version) {
        outputs.push_back(OpOutputEdge{
                .target = dst_after_vid,
                .mapping = std::move(receipt.dst_from_src),
                .stencil = PointwiseCoupling{},
                .mapping_input_slot = 0U});
        if (receipt.dst_retained.runCount() > 0U ||
            receipt.dst_retained.outlierCount() > 0U) {
            outputs.push_back(OpOutputEdge{
                    .target = dst_after_vid,
                    .mapping = std::move(receipt.dst_retained),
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
            .steps = {std::move(recipe)}});
}

Neuralyzer::Entity::Lineage::OpNodeId commitSingleContainerInPlaceOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        Neuralyzer::Entity::Lineage::MappingDescriptor mapping,
        Neuralyzer::Entity::Lineage::StepRecipe recipe,
        Neuralyzer::Entity::Lineage::CouplingStencil stencil) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !before_vid.isValid()) {
        return 0U;
    }
    VersionedEntityId const after_vid = snapshotContainerVersion(dm, before_vid.id);
    if (!after_vid.isValid() || after_vid.version <= before_vid.version) {
        return 0U;
    }
    return reg->commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{
                    .target = after_vid,
                    .mapping = std::move(mapping),
                    .stencil = stencil,
                    .mapping_input_slot = 0U}},
            .steps = {std::move(recipe)}});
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
                    .mapping = PiecewiseRunMap::fromIndexPairs(retained_pairs),
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 0U}},
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}});
}

}// namespace commands::detail

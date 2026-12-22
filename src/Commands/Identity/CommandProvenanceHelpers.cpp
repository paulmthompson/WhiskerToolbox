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

#include <utility>
#include <vector>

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

Neuralyzer::Entity::Lineage::OpNodeId commitCopyReceiptOpNode(
        DataManager & dm,
        VersionedEntityId src_before_vid,
        VersionedEntityId dst_before_vid,
        EntityId src_clock_id,
        EntityId dst_clock_id,
        Neuralyzer::Entity::Lineage::CopyReceipt receipt,
        Neuralyzer::Entity::Lineage::StepRecipe recipe) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (!receipt || reg == nullptr || !src_before_vid.isValid() || !dst_before_vid.isValid()) {
        return 0U;
    }
    VersionedEntityId const dst_after_vid = snapshotContainerVersion(dm, dst_before_vid.id);
    if (!dst_after_vid.isValid() || dst_after_vid.version <= dst_before_vid.version) {
        return 0U;
    }

    if (src_before_vid.id == dst_before_vid.id) {
        return reg->commitOpNode(OpNode{
                .inputs = {OpInputEdge{
                        .source = src_before_vid,
                        .kind = OpInputKind::DataContainer,
                        .input_slot_idx = 0U}},
                .outputs = {OpOutputEdge{
                        .target = dst_after_vid,
                        .mapping = receipt.toSelfCopyRunMap(),
                        .stencil = PointwiseCoupling{},
                        .mapping_input_slot = 0U}},
                .steps = {std::move(recipe)}});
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
            .mapping = std::move(receipt.dst_from_src),
            .stencil = PointwiseCoupling{},
            .mapping_input_slot = 0U});
    if (receipt.dst_retained_or_absorbed.runCount() > 0U ||
        receipt.dst_retained_or_absorbed.outlierCount() > 0U) {
        outputs.push_back(OpOutputEdge{
                .target = dst_after_vid,
                .mapping = std::move(receipt.dst_retained_or_absorbed),
                .stencil = PointwiseCoupling{},
                .mapping_input_slot = 1U});
    }

    return reg->commitOpNode(OpNode{
            .inputs = std::move(inputs),
            .outputs = std::move(outputs),
            .steps = {std::move(recipe)}});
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

}// namespace commands::detail

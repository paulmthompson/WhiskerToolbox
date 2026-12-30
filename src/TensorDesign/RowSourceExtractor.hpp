/**
 * @file RowSourceExtractor.hpp
 * @brief Extracts step-0 `BatchVariant` values, `RowInputDescriptor`, and output `RowDescriptor`
 *        from a `TimeFrame` clock or `DataTypeVariant` container
 *
 * Isolates concrete `DataObject` container inspection from `CompiledTensorDesignPlan` so plan
 * compilation and lazy/materialized orchestration depend only on `DataTypeVariant`, `BatchVariant`,
 * `RowDescriptor`, and `RowInputDescriptor` without pulling every spatial, digital, and analog
 * container header into plan translation units.
 *
 * @note Read-only row-axis extraction helper; performs zero `EntityRegistry` mutations.
 */
#ifndef NEURALYZER_TENSORDESIGN_ROW_SOURCE_EXTRACTOR_HPP
#define NEURALYZER_TENSORDESIGN_ROW_SOURCE_EXTRACTOR_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <cstddef>
#include <expected>
#include <memory>
#include <span>
#include <typeindex>
#include <vector>

class EntityRegistry;
class IPayloadProvider;
class TimeFrame;

namespace Neuralyzer::TensorDesign {

/**
 * @brief Step-0 element batch, optional foreign-key `EntityId` list, derived output `RowDescriptor`,
 *        and static `RowInputDescriptor` extracted from a workspace row source.
 */
struct ExtractedRowAxis {
    Transforms::V2::BatchVariant values{std::vector<float>{}};
    std::shared_ptr<std::vector<EntityId> const> entity_ids;
    RowDescriptor row_descriptor = RowDescriptor::ordinal(0U);
    Transforms::V2::RowInputDescriptor input_descriptor{};
    std::size_t num_rows = 0U;
};

/**
 * @brief Extract `0..N-1` physical `ClockTicks` and a dense `RowType::TimeFrameIndex` `RowDescriptor`
 *        from @p tf.
 */
[[nodiscard]] std::expected<ExtractedRowAxis, Transforms::V2::PipelineError>
extractTimeFrameRows(std::shared_ptr<TimeFrame> const & tf);

/**
 * @brief Extract step-0 row values and derived `RowDescriptor` (`EntityId` for bound discrete
 *        containers, `Ordinal` for unbound discrete containers, `TimeFrameIndex` for
 *        `AnalogTimeSeries`) from @p payload.
 */
[[nodiscard]] std::expected<ExtractedRowAxis, Transforms::V2::PipelineError>
extractContainerRows(DataTypeVariant const & payload);

/**
 * @brief Propagate surviving source `EntityId`s onto @p derived_rows when a `row_pipeline`
 *        preserves container domain (`source_container_type == derived_container_type`) and emits
 *        a 1:1 `AffineBijection1To1` or `BitmaskSurvivor1To1` provenance mapping; leaves
 *        @p derived_rows unchanged (`Ordinal` or `TimeFrameIndex`) on synthesized outputs.
 */
void applyRowPipelineSurvivorIds(
        ExtractedRowAxis const & source_rows,
        std::type_index source_container_type,
        ExtractedRowAxis & derived_rows,
        std::type_index derived_container_type,
        Entity::Lineage::MappingDescriptor const & mapping);

/**
 * @brief Extract step-0 row values and a `RowType::EntityId` `RowDescriptor` for a homogeneous
 *        non-container `EntityGroup` (`PointEntity`, `LineEntity`, `MaskEntity`, `EventEntity`,
 *        `IntervalEntity`, or `TimeEntity`) by resolving owning containers through @p payloads.
 */
[[nodiscard]] std::expected<ExtractedRowAxis, Transforms::V2::PipelineError>
extractEntityGroupRows(
        std::shared_ptr<std::vector<EntityId> const> const & entity_ids,
        EntityKind kind,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::span<VersionedEntityId const> pinned_owner_vids,
        bool prefer_latest);

}// namespace Neuralyzer::TensorDesign

#endif// NEURALYZER_TENSORDESIGN_ROW_SOURCE_EXTRACTOR_HPP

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
 * @note Read-only row-axis extraction helper; performs zero `EntityRegistry` mutations or locks.
 */
#ifndef NEURALYZER_TENSORDESIGN_ROW_SOURCE_EXTRACTOR_HPP
#define NEURALYZER_TENSORDESIGN_ROW_SOURCE_EXTRACTOR_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityId.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TransformTypes.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <cstddef>
#include <expected>
#include <memory>
#include <vector>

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

}// namespace Neuralyzer::TensorDesign

#endif// NEURALYZER_TENSORDESIGN_ROW_SOURCE_EXTRACTOR_HPP

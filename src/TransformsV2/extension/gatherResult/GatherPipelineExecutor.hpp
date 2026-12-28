/**
 * @file GatherPipelineExecutor.hpp
 * @brief Gather-and-execute helpers for interval-row tensor columns without throwing on expected mismatches
 *
 * Bridges `GatherResult` view/slice gathering with `TransformPipeline` and `RangeReductionRegistry`
 * so interval-row column builders can gather per-interval slices, execute bound element/container
 * steps, and collapse each slice to a `float` scalar via `std::expected<..., PipelineError>`.
 *
 * @note Owns per-interval slice execution and terminal scalar extraction; lazy column closure
 *       assembly and eager recipe validation live in `TensorColumnBuilders`.
 */
#ifndef GATHER_PIPELINE_EXECUTOR_HPP
#define GATHER_PIPELINE_EXECUTOR_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <memory>
#include <optional>
#include <typeindex>
#include <vector>

class DigitalIntervalSeries;

namespace Neuralyzer::Transforms::V2 {
class TransformPipeline;
}// namespace Neuralyzer::Transforms::V2

namespace Neuralyzer::Gather {

/**
 * @brief Return the `RangeReductionRegistry` input element `std::type_index` used when reducing
 *        a gathered slice of @p container_type, or `std::nullopt` if @p container_type does not
 *        support interval gather-and-reduce.
 */
[[nodiscard]] std::optional<std::type_index> reductionElementTypeForContainer(
        std::type_index container_type) noexcept;

/**
 * @brief Return `true` when @p container_type supports `GatherResult` interval slicing
 *        (`AnalogTimeSeries`, `RaggedAnalogTimeSeries`, `DigitalEventSeries`, `DigitalIntervalSeries`).
 */
[[nodiscard]] bool supportsIntervalGather(std::type_index container_type) noexcept;

/**
 * @brief Return `true` when a `RangeReductionRegistry` scalar output `std::type_index` can be
 *        converted to `float` by `gatherAndExecutePipeline`.
 */
[[nodiscard]] bool isFloatCompatibleReductionOutput(std::type_index output_type) noexcept;

/**
 * @brief Extract a single float from a `DataTypeVariant` pipeline output.
 *
 * - `AnalogTimeSeries` -> `values[0]`, or `NAN` if empty
 * - `RaggedAnalogTimeSeries` -> first value at first time point, or `NAN` if empty
 * - Any other type -> `std::unexpected(PipelineError{OutputTypeMismatch})`
 */
[[nodiscard]] std::expected<float, Transforms::V2::PipelineError>
extractSingleFloat(DataTypeVariant const & output);

/**
 * @brief Gather source data over intervals and execute a pipeline on each gathered view.
 */
[[nodiscard]] std::expected<std::vector<float>, Transforms::V2::PipelineError>
gatherAndExecutePipeline(
        DataTypeVariant const & source,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline);

/**
 * @brief Gather source data over intervals and execute a pipeline with one `PipelineValueStore` per row.
 */
[[nodiscard]] std::expected<std::vector<float>, Transforms::V2::PipelineError>
gatherAndExecutePipeline(
        DataTypeVariant const & source,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> const & row_stores);

}// namespace Neuralyzer::Gather

#endif// GATHER_PIPELINE_EXECUTOR_HPP

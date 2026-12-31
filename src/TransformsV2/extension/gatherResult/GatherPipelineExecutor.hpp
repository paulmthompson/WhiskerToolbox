/**
 * @file GatherPipelineExecutor.hpp
 * @brief Gather-and-execute and container-to-scalar reduction helpers without throwing on expected mismatches
 *
 * Bridges `GatherResult` view/slice gathering and standalone `DataTypeVariant` container handles
 * with `TransformPipeline` and `RangeReductionRegistry` so callers can evaluate bound element or
 * container steps and collapse container outputs (or per-window slices) to `float` scalars via
 * `std::expected<..., PipelineError>`.
 *
 * @note Owns single-container scalar evaluation (`executeContainerPipelineToScalar`) and
 *       per-interval / `ClockTicksInterval` slice gathering and execution; `DataManager` observer
 *       invalidation wiring lives in `TensorColumnInvalidation.hpp`.
 */
#ifndef GATHER_PIPELINE_EXECUTOR_HPP
#define GATHER_PIPELINE_EXECUTOR_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <typeindex>
#include <vector>

class DigitalIntervalSeries;

namespace Neuralyzer::Transforms::V2 {
class TransformPipeline;
}// namespace Neuralyzer::Transforms::V2

namespace Neuralyzer::Gather {

/**
 * @brief Return the `RangeReductionRegistry` input element `std::type_index` used when reducing
 *        a gathered slice of @p container_type directly, or `std::nullopt` if @p container_type
 *        requires an intermediate float-producing step before terminal reduction.
 */
[[nodiscard]] std::optional<std::type_index> reductionElementTypeForContainer(
        std::type_index container_type) noexcept;

/**
 * @brief Return `true` when @p container_type satisfies `ClockTicksViewableContainer`
 *        (`AnalogTimeSeries`, `RaggedAnalogTimeSeries`, `DigitalEventSeries`,
 *        `DigitalIntervalSeries`, `PointData`, `LineData`, `MaskData`).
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
 *
 * @see executeContainerPipelineToScalar
 */
[[nodiscard]] std::expected<float, Transforms::V2::PipelineError>
extractSingleFloat(DataTypeVariant const & output);

/**
 * @brief Execute @p pipeline (optional transform steps plus optional terminal `RangeReduction`)
 *        on a single `DataTypeVariant` container and collapse the result to a `float` scalar.
 *
 * When @p pipeline has transform steps, runs `Transforms::V2::executePipeline(source, pipeline, ctx)`
 * before applying @p pipeline's terminal `RangeReduction` (or `extractSingleFloat` when no range
 * reduction is configured). When @p pipeline has zero steps, applies @p pipeline's terminal
 * `RangeReduction` directly to @p source.
 *
 * @see gatherAndExecutePipelineOnClockWindows
 * @see extractSingleFloat
 */
[[nodiscard]] std::expected<float, Transforms::V2::PipelineError>
executeContainerPipelineToScalar(
        DataTypeVariant const & source,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        Neuralyzer::Transforms::V2::ComputeContext const & ctx = {});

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

/**
 * @brief Gather @p source over row-order-preserving physical `ClockTicksInterval` windows and
 *        execute @p pipeline on each gathered view (`0..row_windows.size()-1`).
 *
 * Preserves caller row ordering when windows overlap or have out-of-order anchors without
 * constructing an intermediate `DigitalIntervalSeries`. When @p half_open is `true`, slices each
 * window as `[start, end)` (`[start, end - 1]` in integer `ClockTicks`).
 */
[[nodiscard]] std::expected<std::vector<float>, Transforms::V2::PipelineError>
gatherAndExecutePipelineOnClockWindows(
        DataTypeVariant const & source,
        std::span<ClockTicksInterval const> row_windows,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        bool half_open = false,
        Neuralyzer::Transforms::V2::ComputeContext const & ctx = {});

}// namespace Neuralyzer::Gather

#endif// GATHER_PIPELINE_EXECUTOR_HPP

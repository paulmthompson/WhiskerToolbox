/**
 * @file TensorColumnBuilders.hpp
 * @brief Eagerly validated builder layer assembling `ColumnProviderFn` closures for `LazyColumnTensorStorage`
 *
 * Connects `DataManager` / `IPayloadProvider` sources, `TransformPipeline` execution, and
 * `GatherResult` interval gather-and-reduce patterns into Tier-1 `ColumnProviderFn`
 * (`std::function<std::vector<float>()>`) closures without leaking Tier-2 `TransformsV2` types
 * downward into `TensorData`. Time-indexed row columns share `TimeIndexStorage` paired with an
 * optional `row_time_frame` so same-clock columns evaluate directly in bulk index space while
 * heterogeneous-clock columns align through physical `ClockTicks` on the fly without duplicating
 * row timestamp buffers across column closures.
 *
 * @note Owns per-column lazy provider construction and recipe dispatch; `DataManager` observer
 *       invalidation wiring lives in `TensorColumnInvalidation.hpp`, and multi-column JSON design
 *       assembly lives in upper callers.
 */
#ifndef NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP
#define NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP

#include "Entity/EntityId.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TensorColumnInvalidation.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class DataManager;
class DigitalIntervalSeries;
class EntityRegistry;
class IPayloadProvider;
class TimeFrame;
class TimeIndexStorage;

namespace Neuralyzer::Transforms::V2 {
class TransformPipeline;
}// namespace Neuralyzer::Transforms::V2

namespace Neuralyzer::TensorBuilders {

/**
 * @brief Property to extract from row intervals.
 */
enum class IntervalProperty : std::uint8_t {
    Start,  ///< Returns the start time of the interval
    End,    ///< Returns the end time of the interval
    Duration///< Returns the duration (end - start) of the interval
};

/**
 * @brief Row-aligned DataObject source used to populate one `PipelineValueStore` key.
 */
struct PipelineValueBindingRecipe {
    std::string source_key;
    std::string source_pipeline_json;
    std::string store_key;
};

/**
 * @brief Describes how one tensor column is computed.
 */
struct ColumnRecipe {
    std::string column_name;
    std::string source_key;
    std::string pipeline_json;
    std::string row_pipeline_json;
    std::optional<IntervalProperty> interval_property;
    std::vector<PipelineValueBindingRecipe> pipeline_value_bindings;
};

// ============================================================================
// Interval Property & Sample-at-Offset Builders
// ============================================================================

/**
 * @brief Build a `ColumnProviderFn` that extracts `Start`, `End`, or `Duration` from row intervals.
 *
 * @note Snapshots @p intervals into an unbound immutable copy at build time so post-build edits
 *       to @p intervals never alter the lazy column's row geometry.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildIntervalPropertyProvider(
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        IntervalProperty property);

/**
 * @brief Build a `ColumnProviderFn` that samples an `AnalogTimeSeries` at each row index plus a fixed offset.
 *
 * @note `row_times` and `offset` are storage offsets on `source_key`'s `TimeFrame`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildAnalogSampleAtOffsetProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound overload of `buildAnalogSampleAtOffsetProvider`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildAnalogSampleAtOffsetProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset);

// ============================================================================
// Time-Indexed Row Pipeline Builders (`TimeIndexStorage` + `TimeFrame`)
// ============================================================================

/**
 * @brief Build a `ColumnProviderFn` for time-indexed tensor rows sharing @p row_time_storage
 *        paired with @p row_time_frame.
 *
 * Evaluates directly in bulk index space when @p row_time_frame is null or matches the output
 * series' `TimeFrame`, and translates row indices through physical `ClockTicks` with causal
 * preceding-sample lookup bounded to `[first_tick, last_tick]` across heterogeneous clocks.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityId source_id,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief `DataManager` convenience overload of `buildPipelineColumnProvider` sharing @p row_time_storage.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief Convenience overload accepting an explicit `std::vector<TimeFrameIndex>`.
 *
 * When @p row_time_frame is `nullptr`, @p row_times are interpreted in the column output's own
 * `TimeFrame`; when non-null, cross-clock alignment resolves through physical `ClockTicks`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::shared_ptr<TimeFrame const> const & row_time_frame = nullptr);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound vector convenience overload.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::shared_ptr<TimeFrame const> const & row_time_frame = nullptr);

// ============================================================================
// Interval-Row Gather + Reduction Builders
// ============================================================================

/**
 * @brief Build a `ColumnProviderFn` for interval-row tensors with a terminal range reduction.
 *
 * @note Snapshots @p intervals into an unbound immutable copy at build time so post-build edits
 *       to @p intervals never alter the lazy column's row geometry.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief Build an interval-row provider with one `PipelineValueStore` per row.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound overload of `buildIntervalPipelineProvider`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildIntervalPipelineProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores = {});

// ============================================================================
// Recipe Dispatch (`ColumnRecipe` -> `ColumnProviderFn`)
// ============================================================================

/**
 * @brief Build a `ColumnProviderFn` from a serialized `ColumnRecipe` sharing @p row_time_storage
 *        paired with @p row_time_frame for time-indexed rows (or @p intervals for interval rows).
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

/**
 * @brief `IPayloadProvider` + `EntityRegistry` overload of `buildProviderFromRecipe` sharing
 *        @p row_time_storage paired with @p row_time_frame.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

/**
 * @brief Vector convenience overload of `buildProviderFromRecipe` (interprets @p row_times in
 *        the column output's `TimeFrame`).
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

/**
 * @brief `IPayloadProvider` + `EntityRegistry` vector convenience overload of `buildProviderFromRecipe`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

}// namespace Neuralyzer::TensorBuilders

#endif// NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP

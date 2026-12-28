/**
 * @file TensorColumnBuilders.hpp
 * @brief Eagerly validated builder layer assembling `ColumnProviderFn` closures for `LazyColumnTensorStorage`
 *
 * Connects `DataManager` / `IPayloadProvider` sources, `TransformPipeline` execution, and
 * `GatherResult` interval gather-and-reduce patterns into Tier-1 `ColumnProviderFn`
 * (`std::function<std::vector<float>()>`) closures without leaking Tier-2 `TransformsV2` types
 * downward into `TensorData`. All recipe, source-type, row-geometry, and sub-pipeline preconditions
 * are validated eagerly at build time via `std::expected<ColumnProviderFn, PipelineError>`; if a
 * live source container disappears after lazy tensor construction, the closure logs a diagnostic
 * and returns quiet `NaN`s instead of throwing.
 *
 * @note Owns per-column lazy provider construction and observer invalidation wiring; multi-column
 *       tensor specification and JSON assembly live in callers.
 */
#ifndef NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP
#define NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP

#include "Entity/EntityId.hpp"
#include "Tensors/InvalidationWiringFn.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

class DataManager;
class DigitalIntervalSeries;
class EntityRegistry;
class IPayloadProvider;

namespace Neuralyzer::Transforms::V2 {
class TransformPipeline;
class PipelineValueStore;
}// namespace Neuralyzer::Transforms::V2

namespace Neuralyzer::TensorBuilders {

// ============================================================================
// Interval Property Enum
// ============================================================================

/**
 * @brief Property to extract from row intervals.
 */
enum class IntervalProperty : std::uint8_t {
    Start,  ///< Returns the start time of the interval
    End,    ///< Returns the end time of the interval
    Duration///< Returns the duration (end - start) of the interval
};

// ============================================================================
// ColumnRecipe — JSON-serializable column specification
// ============================================================================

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
// Builder Functions
// ============================================================================

/**
 * @brief Build a `ColumnProviderFn` that extracts a property (`Start`, `End`, or `Duration`) from row intervals.
 *
 * @note Snapshots @p intervals into an unbound immutable copy at build time so post-build edits
 *       to @p intervals never alter the lazy column's row geometry.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildIntervalPropertyProvider(
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        IntervalProperty property);

/**
 * @brief Build a `ColumnProviderFn` that samples an `AnalogTimeSeries` at each row timestamp plus a fixed offset.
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

/**
 * @brief Build a generic `ColumnProviderFn` for timestamp-row tensors from any float-producing pipeline.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound overload of `buildPipelineColumnProvider`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief Build a generic `ColumnProviderFn` for interval-row tensors with a terminal range reduction.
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

/**
 * @brief Build a `ColumnProviderFn` from a serialized `ColumnRecipe`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

/**
 * @brief `IPayloadProvider` + `EntityRegistry` overload of `buildProviderFromRecipe`.
 */
[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

// ============================================================================
// Invalidation Wiring
// ============================================================================

[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFnForEntities(
        DataManager & dm,
        std::span<EntityId const> source_ids);

[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFn(
        DataManager & dm,
        std::vector<std::string> const & source_keys);

}// namespace Neuralyzer::TensorBuilders

#endif// NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP

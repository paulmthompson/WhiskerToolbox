#ifndef NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP
#define NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP

/**
 * @file TensorColumnBuilders.hpp
 * @brief Builder layer that connects DataManager sources, TransformPipeline
 *        execution, and GatherResult gather+reduce patterns into
 *        ColumnProviderFn closures for LazyColumnTensorStorage.
 *
 * The builders live in TransformsV2 (which depends on DataManager and
 * GatherResult) so they can reference all source types. The resulting
 * ColumnProviderFn closures are plain std::function<std::vector<float>()>
 * — they are injected into LazyColumnTensorStorage, which has no
 * TransformsV2 dependency.
 *
 * @see LazyColumnTensorStorage for the storage backend
 * @see TensorData::createFromLazyColumns() for factory usage
 * @see GatherResult for the gather+reduce pattern
 */

#include "Entity/EntityId.hpp"                        // EntityId
#include "Tensors/InvalidationWiringFn.hpp"           // InvalidationWiringFn
#include "Tensors/storage/LazyColumnTensorStorage.hpp"// ColumnProviderFn, ColumnSource
#include "TimeFrame/TimeFrameIndex.hpp"               // TimeFrameIndex
#include "TransformsV2/PipelineValueStore/PipelineValueStore.hpp"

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
 *
 * Used by buildIntervalPropertyProvider() to determine which scalar is
 * produced for each interval row.
 */
enum class IntervalProperty : std::uint8_t {
    Start,  ///< Returns the start time of the interval
    End,    ///< Returns the end time of the interval
    Duration///< Returns the duration (end − start) of the interval
};

// ============================================================================
// ColumnRecipe — JSON-serializable column specification
// ============================================================================

/**
 * @brief Row-aligned DataObject source used to populate one PipelineValueStore key.
 */
struct PipelineValueBindingRecipe {
    /// DataManager key for the direct or derived iterable source
    std::string source_key;

    /// Optional TransformPipeline JSON applied to source_key before binding
    std::string source_pipeline_json;

    /// PipelineValueStore key populated for each tensor row
    std::string store_key;
};

/**
 * @brief Describes how one tensor column is computed.
 *
 * A ColumnRecipe captures all the information needed to build a
 * ColumnProviderFn closure.  It is JSON-serializable (via reflect-cpp)
 * for save/load of TensorDesigner configurations.
 *
 * The recipe does NOT store the closure itself — closures capture
 * runtime pointers (DataManager*, shared_ptrs) that are not serializable.
 * Use buildProviderFromRecipe() to reconstruct the closure at runtime.
 */
struct ColumnRecipe {
    /// Display name for this column
    std::string column_name;

    /// DataManager key for the source data (empty for interval-property columns)
    std::string source_key;

    /// JSON string describing the TransformPipeline (empty for passthrough)
    std::string pipeline_json;

    /// JSON string describing a row TransformPipeline for per-column geometry.
    /// Empty means current row-source geometry is used; interval-row pipelines
    /// may produce row-aligned DigitalIntervalSeries gather windows.
    std::string row_pipeline_json;

    /// If this is an interval-property column, which property to extract.
    /// nullopt means this is a data-source column, not an interval-property column.
    std::optional<IntervalProperty> interval_property;

    /// Row-aligned iterable DataObject bindings for per-row pipeline execution.
    std::vector<PipelineValueBindingRecipe> pipeline_value_bindings;
};

// ============================================================================
// Builder Functions
// ============================================================================

/**
 * @brief Build a ColumnProviderFn that extracts a property (start, end,
 *        or duration) from the row intervals.
 *
 * This does NOT consult any DataManager source — the values come entirely
 * from the interval endpoints.
 *
 * @param intervals Row intervals
 * @param property  Which property to extract
 * @return ColumnProviderFn producing one float per interval
 */
ColumnProviderFn buildIntervalPropertyProvider(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        IntervalProperty property);

/**
 * @brief Build a ColumnProviderFn that samples an AnalogTimeSeries at
 *        each row timestamp plus a fixed offset.
 *
 * For each row i the provider reads source.getAtTime(row_times[i] + offset).
 * Returns NaN for any sample that falls outside the source range.
 *
 * This replaces the old AnalogTimestampOffsetsMultiComputer — each offset
 * produces one call to this function, yielding one column.
 *
 * @param dm         DataManager that owns the source data
 * @param source_key DataManager key for an AnalogTimeSeries
 * @param row_times  Ordered vector of TimeFrameIndex values (one per row)
 * @param offset     Time offset to add to each row timestamp (may be negative)
 * @return ColumnProviderFn producing one float per row
 *
 * @throws std::runtime_error if source_key is not an AnalogTimeSeries
 */
ColumnProviderFn buildAnalogSampleAtOffsetProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound overload of
 *        `buildAnalogSampleAtOffsetProvider` (immune to container renames and
 *        usable against `OverlayPayloadProvider` during Shadow-DAG replay).
 */
ColumnProviderFn buildAnalogSampleAtOffsetProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset);

/**
 * @brief Build a generic ColumnProviderFn for timestamp-row tensors from any
 *        source type.
 *
 * Works with any DataManager source type (AnalogTimeSeries, MaskData,
 * LineData, PointData, etc.) as long as the pipeline transforms the source
 * into float output (AnalogTimeSeries or RaggedAnalogTimeSeries).
 *
 * **Empty pipeline (passthrough):** The source must already be a float type
 * (AnalogTimeSeries or RaggedAnalogTimeSeries). Samples the source directly
 * at each row timestamp.
 *
 * **Non-empty pipeline:** Calls executePipeline() on the full source
 * DataTypeVariant, then samples the resulting AnalogTimeSeries or
 * RaggedAnalogTimeSeries at each row timestamp.
 *
 * Terminal range reductions are rejected — they collapse the entire series
 * to a single scalar, which is not meaningful for timestamp-row columns.
 * For interval-row columns that need range reductions, use
 * buildIntervalPipelineProvider() instead.
 *
 * Validation is performed at build time via pipelineProducesFloat().
 *
 * @param dm         DataManager that owns the source data
 * @param source_key DataManager key for any supported source type
 * @param row_times  Ordered vector of TimeFrameIndex values (one per row)
 * @param pipeline   TransformPipeline (may be empty for passthrough)
 * @return ColumnProviderFn producing one float per row
 *
 * @throws std::runtime_error if the pipeline does not produce float output,
 *         has a terminal range reduction, or the source is unavailable
 * 
 * @see buildIntervalPipelineProvider() for interval-row tensors with reductions
 */
ColumnProviderFn buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound overload of
 *        `buildPipelineColumnProvider` (immune to container renames and
 *        usable against `OverlayPayloadProvider` during Shadow-DAG replay).
 */
ColumnProviderFn buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief Build a generic ColumnProviderFn for interval-row tensors from any
 *        source type.
 *
 * Works with any DataManager source type that satisfies HasDataTraits
 * (AnalogTimeSeries, MaskData, LineData, PointData, DigitalEventSeries,
 * DigitalIntervalSeries) by delegating to gatherAndExecutePipeline().
 *
 * For each interval row, the function:
 *   1. Gathers a view/copy of the source data within the interval boundaries
 *   2. Executes the pipeline on that gathered view
 *   3. Extracts a single float from the pipeline output via extractSingleFloat()
 *
 * The pipeline **must** contain a range reduction that collapses each gathered
 * view to a single scalar. Pipelines without a range reduction are rejected
 * at build time.
 *
 * Validation is performed at build time via pipelineProducesFloat().
 *
 * @param dm         DataManager that owns the source data
 * @param source_key DataManager key for any supported source type
 * @param intervals  Shared pointer to the DigitalIntervalSeries defining rows
 * @param pipeline   TransformPipeline that must end with a range reduction
 * @return ColumnProviderFn producing one float per interval
 *
 * @throws std::runtime_error if the pipeline does not produce float output,
 *         lacks a range reduction, or the source is unavailable
 *
 * @note RaggedAnalogTimeSeries sources are not supported (no GatherResult
 *       specialisation exists). Passing one will throw at materialization time.
 * 
 * @see buildPipelineColumnProvider() for timestamp-row tensors without reductions
 */
ColumnProviderFn buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

/**
 * @brief Build an interval-row provider with one PipelineValueStore per row.
 */
ColumnProviderFn buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores);

/**
 * @brief `IPayloadProvider` / `ContainerEntity`-bound overload of
 *        `buildIntervalPipelineProvider` (immune to container renames and
 *        usable against `OverlayPayloadProvider` during Shadow-DAG replay).
 */
ColumnProviderFn buildIntervalPipelineProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores = {});

/**
 * @brief Build a ColumnProviderFn from a ColumnRecipe.
 *
 * This is the main entry point for building providers from serialized
 * configurations. It dispatches to the appropriate builder based on the
 * recipe's fields.
 *
 * @param dm         DataManager that owns source data
 * @param recipe     Column specification
 * @param row_times  Row timestamps (for timestamp-row tensors; empty for interval-row)
 * @param intervals  Row intervals (for interval-row tensors; nullptr for timestamp-row)
 * @return ColumnProviderFn
 */
ColumnProviderFn buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

/**
 * @brief `IPayloadProvider` + `EntityRegistry` overload of `buildProviderFromRecipe`.
 *
 * Resolves `recipe.source_key` (and `pipeline_value_bindings` keys) once at build
 * time into `ContainerEntity` `EntityId`s so subsequent `RenameData` operations never
 * invalidate or misroute lazy column materialization, and `OverlayPayloadProvider`
 * shadow workers can construct and evaluate lazy columns without a `DataManager`.
 */
ColumnProviderFn buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

// ============================================================================
// Invalidation Wiring
// ============================================================================

/**
 * @brief Build an InvalidationWiringFn bound directly to `ContainerEntity` IDs.
 *
 * Uses `TensorData::ensureLazyInvalidationRelay()` so observer callbacks remain
 * valid across `TensorData` moves (`std::optional<TensorData>`, `std::make_shared`)
 * and automatically unregister on `~TensorData()`.
 *
 * @param dm          DataManager that hosts the live source objects
 * @param source_ids  Ordered list of `ContainerEntity` IDs, **one per column**.
 *                    `EntityId{0}` entries mean "no source dependency" (e.g.,
 *                    `interval_property` columns) and are skipped while preserving
 *                    column index alignment.
 */
InvalidationWiringFn buildInvalidationWiringFnForEntities(
        DataManager & dm,
        std::span<EntityId const> source_ids);

/**
 * @brief String-key convenience overload of `buildInvalidationWiringFn`.
 *
 * Resolves each non-empty `source_keys[col]` to its `ContainerEntity` `EntityId`
 * at call time (`""` maps to `EntityId{0}`) and delegates to the `EntityId` overload.
 */
InvalidationWiringFn buildInvalidationWiringFn(
        DataManager & dm,
        std::vector<std::string> const & source_keys);

}// namespace Neuralyzer::TensorBuilders

#endif// NEURALYZER_V2_TENSOR_COLUMN_BUILDERS_HPP

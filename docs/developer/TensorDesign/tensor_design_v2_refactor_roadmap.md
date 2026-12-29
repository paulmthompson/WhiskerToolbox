# `TensorDesign` v2 Refactor Roadmap: Entity Rows & Unified `TransformsV2` Column Pipelines (`[STANDALONE-PREREQ]`)

> **Status:** Active (`[STANDALONE-PREREQ]` superseding [`tensor_design_hardening_and_fuzzing_roadmap.md`](tensor_design_hardening_and_fuzzing_roadmap.md) ahead of [`Entity Phase 6`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) and [`Diagnostics Levels 1.6–5`](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15)).  
> **Core Thesis:** **Rows are produced by one unified Row DAG (`Root -> optional Row TransformPipeline`, emitting `RowDescriptor::EntityId`, `TimeFrameIndex`, or `Ordinal`), and every `ColumnSpec` is ONE type-checked `TransformsV2` `TransformPipeline` (`RowInput -> ... -> float | TensorData [N, K]`).**  
> **Related Docs:** [`TensorDesignBuilder` Reference (`TensorDesignBuilder.qmd`)](TensorDesignBuilder.qmd) · [`TensorColumnBuilders` Reference (`../transforms_v2/TensorColumnBuilders.qmd`)](../transforms_v2/TensorColumnBuilders.qmd) · [Entity & Lineage v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md) · [Uncertainty & Diagnostics Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Workspace JSON Config Loading Roadmap (`../DataManager/IO/json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md)

---

## 1. Motivation: Why `TensorDesign` v1's Combinatorics Exploded

`TensorDesign` v1 was built before `EntityRegistry`, `RowDescriptor::EntityId`, `ProvenanceDag` (`OpNode` arena), physical `ClockTicks` container queries, and `OverlayPayloadProvider` existed. To express trial-aligned and onset-aligned feature tables without those primitives, v1 accumulated three parallel mini-DSLs inside a single `"TensorDesign"` operation:

1. **Ad-hoc `RowType` proliferation without `EntityId`:** v1 exposed five `TensorDesign::RowType`s (`Interval`, `Timestamp`, `DerivedFromSource`, `TimeFrame`, `Ordinal`) that stripped discrete entities of their `EntityId`s and flattened everything into `TimeFrameInterval` or `TimeFrameIndex`. `DerivedFromSource` (`TimeIndexExtractor`) attempted to extract naked `TimeFrameIndex` vectors from every `DataObject`—creating ambiguities on `Overlapping` `DigitalIntervalSeries`, multi-mask-per-frame `RaggedTimeSeries`, `TensorData`, and relative-time `DigitalEventSeries`.
2. **Three string-encoded mini-DAGs per column (`ColumnRecipe`):** Each column carried `pipeline_json`, `row_pipeline_json`, `pipeline_value_bindings[].source_pipeline_json`, and `interval_property`:
   - `row_pipeline_json` existed only because `IntervalToEvent` and `EventToInterval` were container-only transforms that could not sit upstream of an interval slice inside one `TransformPipeline`—forcing bespoke cardinality checks (`RowGatherGeometry`) and adjoint `CouplingStencil` inversion.
   - `pipeline_value_bindings` re-invented `GatherResult::alignmentTimeAt(i)` via `PipelineValueStore` string keys, and silently clipped pre-onset events (`window_start < 0`) when paired with full-interval gather (`trial_relative_event_count`).
3. **Parallel UI/preset type system & split-brain replay:** `IRowModifier`, `IColumnAggregator`, `EffectiveRowType`, and `AggregatorCompositionRules` duplicated `TransformsV2`'s `TypeChainResolver`; `GatherPipelineExecutor` blocked `MaskData`/`LineData`/`PointData` even though `RaggedTimeSeries::createView(source, ClockTicks, ClockTicks)` already exists; and [`CompiledShadowDag.cpp`](../../../src/Diagnostics/ShadowDag/CompiledShadowDag.cpp) maintained a ~270-line duplicate `TensorDesign` evaluator that rejected `row_pipeline_json` and `pipeline_value_bindings`.

### The `TensorDesign` v2 Simplification

1. **One Unified Row DAG (`Row Root -> optional Row TransformPipeline`) Spanning Three Crisp `RowDescriptor` Roles:**
   - **Entity Rows (`RowDescriptor::EntityId`):** Produced when the Row DAG starts from a bound **`EntityContainer`** (`DigitalIntervalSeries`, `DigitalEventSeries`, `MaskData`, `LineData`, `PointData`) or homogeneous **`EntityGroup`** (discrete element subset *or* `ContainerCohort` of `ContainerEntity`s such as 400 sorted units) with an identity (`0`-step) or `BitmaskSurvivor1To1` filtering `row_pipeline`. Every row retains its bound `EntityId` (and SoA `edit_version`) for dirty-row caching, `EntityGroup` comparisons, `MLCore` (`filterRows`), `ScatterPlotWidget`, and Parquet export.
   - **Clock-Grid Signal Rows (`RowDescriptor::TimeFrameIndex`):** Produced from a **`ClockGrid`** (`TimeFrame` `time_key` via `16 B` `DenseTimeIndexStorage`, or an `AnalogTimeSeries` `TimeIndexStorage`), avoiding `20 MB` `TimeEntity` slot allocations on million-sample signal matrices feeding `TensorCAR`, `TensorWhitening`, `TensorCentralDifference`, and `TensorToAnalog`.
   - **Ordinal Derived / Relative-Bin / Summary Rows (`RowDescriptor::Ordinal`):** Produced automatically whenever `row_pipeline` synthesizes derived sub-items without 1:1 session `EntityId` retention (e.g., `Contact -> AdjustDigitalIntervals -> SubdivideDigitalIntervals(2ms)`, or unbound shadow containers in `CompiledShadowDag` where `EntityId == 0` and row count $N^{(k)}$ varies per draw), as well as downstream collapsed/summary tensors (`CollapseTrialTensor -> [T_bins, 1]` with `AxisScale` on Axis 0; `SummarizeTensorEstimand -> [1, P]`; `Autocorrelation -> [L_lags, 1]`).
2. **Every `ColumnSpec` Is ONE `TransformPipeline` Terminating at `float` (`[N, 1]`) OR `TensorData` (`[N, K]`):**
   - Each `ColumnSpec` runs a **single `PipelineDescriptor`** starting at `RowInputDescriptor` (`EntityKind` + dereferenced value type) and statically resolving via `TypeChainResolver` to **either**:
     - **`float`** (`1` scalar column `[N, 1]`), **or**
     - **`TensorData`** (`K` columns `[N, K]` carrying its own column names and optional `AxisDescriptor::scale`, e.g., `EventHistogramTensor` `[N_trials, 200]` with `UniformAxisScale{-199.0, 2.0, "ms"}`, `AnalogGridTensor` `[N_trials, 300]`, `PointXYTensor` `[N, 2]`, or `CountAndExposureTensor` `[N, 2]`).
   - Multiple `ColumnSpec` blocks concatenate horizontally along Axis 1 (`[N, K_1 + K_2 + ...]`); when `columns.size() == 1` and outputs `TensorData`, that `[N, K]` `TensorData` is returned directly with zero concatenation copy—eliminating `SufficiencyBundlePreset`, `TensorDesignSpec::column_axis_scale`, and macro preset expansion registries completely.
   - Cross-container slicing/sampling is a registered `TransformsV2` step (`FilterInInterval`, `FilterAroundTick`, `SampleAtTick`, `TrialEvokedRateContrast`) resolving its external `DataObject` by compiled `EntityId` via `ComputeContext::payload_provider`.
3. **`GatherResult<X>` as an Internal Batched Execution Engine:**
   - `GatherResult<X>` stays strictly internal (`0` new `DataTypeVariant` types in `DataManager`, `0` new `ContainerEntity` slots minted for ephemeral per-trial views): when `CompiledTensorDesignPlan` executes a column crossing `FilterInInterval` or `FilterAroundTick`, it batches the $N$ slices via `GatherResult<X>::createFromClockTicksWindows` and shares/memoizes those zero-copy views across sibling `ColumnSpec`s that slice the same `(window_geometry, source_id)`.

```mermaid
flowchart LR
    subgraph Upstream["Workspace ProvenanceDag (TransformsV2 OpNodes)"]
        U1["Whole-Container & Row-Filtering Steps\n(AnalogFilter, AdjustDigitalIntervals,\nMaskArea, AnalogIntervalThreshold)"]
    end

    subgraph TD2["TensorDesign v2 (CompiledTensorDesignPlan)"]
        RS["1. RowSourceSpec (+ optional row_pipeline)\n• EntityContainer / EntityGroup -> RowDescriptor::EntityId\n• Synthesized / Unbound Row DAG -> RowDescriptor::Ordinal\n• ClockGrid -> RowDescriptor::TimeFrameIndex"]
        CP["2. ColumnSpec = ONE TransformPipeline\nRowInputDescriptor -> [Geometry Steps] ->\n[FilterInInterval / FilterAroundTick / SampleAtTick] ->\n[Sub-DataObject Steps] -> float | TensorData [N, K]"]
        EX["3. Vectorized Execution Shapes\n• Pure Element: 512-elem L1 batch (0 views)\n• Instant Sample: bulk ClockTicks / same-clock scan\n• Sub-DataObject Slice: memoized GatherResult<X>"]
        RS --> CP --> EX
    end

    subgraph Consumers["Consumers & Dual-Engine Fuzzing"]
        LIVE["LazyColumnTensorStorage +\nTensorColumnInvalidation"]
        DAG["Diagnostics::CompiledShadowDag\n(Deletes ~270-LOC duplicate evaluator)"]
        FUZZ["Google FuzzTest +\nShadowOracle v2 (32/32 cmds, Laws M1 & M2)"]
    end

    U1 --> RS
    EX --> LIVE
    EX --> DAG
    EX --> FUZZ
```

---

## 2. Architectural Design (Parnas + LLVM + Google)

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

* **Owning Modules & Tiers:**
  * **`Entity` (`Tier 1` — `src/Entity/EntityRegistry.hpp`):**
    * Exposes a single-lock batch version reader `resolveBatchEditVersions(std::span<EntityId const> ids, std::span<std::uint32_t> out_versions) const` (`0` for unknown/tombstoned slots, `>= 1` for live `EntitySlot::edit_version`; `0 B` `EntitySlot` delta).
  * **`GatherResult` (`Tier 2` — `src/GatherResult/GatherResult.hpp`):**
    * Exposes `GatherResult<T>::createFromClockTicksWindows(source, span<ClockTicksInterval const>)` preserving exact row order `0..N-1` and sub-frame physical `ClockTicks` without `DigitalIntervalSeries` `.start` re-sorting or `window_tf` quantization.
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/`):**
    * Owns 1-to-1 temporal element transforms (`EntityToTick`, `IntervalToTick`, `TickToInterval`, `IntervalMetric`, `ShiftTick`) and payload-bound temporal projection transforms (`FilterInInterval`, `FilterAroundTick`, `SampleAtTick`) registered with `TransformCouplingCatalog` temporal stencils.
    * Resolves target containers inside slice/sample steps via `ComputeContext::payload_provider` (`IPayloadProvider const *`) + pre-resolved `EntityId` so `TransformPipeline` remains decoupled from `DataManager` and replays identically over `OverlayPayloadProvider`.
    * Extends `TypeChainResolver` (`RowInputDescriptor`, `resolveRowPipelineTypeChain`, `rowPipelineProducesColumnBlock`) to start from a **typed row entity (`EntityKind` + optional `ContainerCohort` container `std::type_index`, or `ClockGrid` `ClockTicks`)**—supporting automatic payload dereference (`LineEntity -> Line2D`, `IntervalEntity -> ClockTicksInterval`, `EventEntity -> ClockTicks`, etc.) while retaining entity-level projections (`EntityToTick` via `IPayloadProvider::resolveEntityClockTicks`, `InEntityGroup`, `ConditionFactorLevel`) that raw value structs (`Line2D`, `Mask2D`) lack, and validating terminal scalar (`float` `[N, 1]`) or multi-column block (`TensorData` `[N, K]`) outputs.
    * Enables `GatherPipelineExecutor` across all 7 `ClockTicksViewableDataType` containers (`AnalogTimeSeries`, `RaggedAnalogTimeSeries`, `DigitalEventSeries`, `DigitalIntervalSeries`, `MaskData`, `LineData`, `PointData`).
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):**
    * Owns `RowSourceSpec` (`EntityContainer`, `EntityGroup`, `ClockGrid` + optional nested `row_pipeline`), 2-field `ColumnSpec` (`{ name, pipeline }` nested `PipelineDescriptor`), and `CompiledTensorDesignPlan` (the single `IPayloadProvider`-backed compiler/evaluator for lazy `TensorData` construction, incremental recipe rebuilds, and materialized shadow replay).
    * Stores **only `EntityId`s (`RowDescriptor::EntityId`, `8 B/row`) + parallel SoA `std::vector<std::uint32_t> row_edit_versions` (`4 B/row`)** on entity-backed row axes (never copying `Line2D` or `ClockTicksInterval` vectors into the row axis). Because every v2 column pipeline is strictly row-separable (`col[r] = F(row_entity[r], external_sources)`), the version snapshot powers a **3-level exact cache**:
      1. *Container & clock `VersionedEntityId` short-circuit ($O(1)$)*: instant column/table hit when upstream container & clock revisions match.
      2. *Dirty-row partial recompute ($O(N)$ version compare, $O(\Delta N)$ compute)*: when only a subset of row entities changed (e.g., 1 of 50,000 lines or 1 of 400 cohort units), tombstoned rows (`version == 0`) write `quiet_NaN`, unchanged rows keep their cached `float`, and only version-bumped rows re-evaluate the pipeline.
      3. *Incremental table rebuild (`rebuildLazy`, $O(\Delta N)$)*: rebuilding from the same `TensorDesignSpec` after adding/deleting rows carries over cached floats for all surviving `(EntityId, edit_version)` rows whose column external `VersionedEntityId`s match.
    * Extracts referenced slice/sample `EntityId`s (plus `row_container_id` whenever `$row` is dereferenced) to wire `TensorColumnInvalidation` (`LazyInvalidationRelay`), populate non-colliding `"TensorDesign"` `OpInputEdge` slots (`slot 0` = row source with `mapping_input_slot = 0U`; `slots 1..M` = external data containers), union per-column `CouplingStencil`s via `max` envelope, and register `"BuildTensorDesign"` in `commands::registerCommandSubPayloadValidator`.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp`):**
    * Delegates `"TensorDesign"` `OpNode` compilation and `OverlayPayloadProvider` evaluation to `TensorDesign::CompiledTensorDesignPlan`, deleting its private ~270-line duplicate evaluator.
  * **`DataViews` (`Tier 3` — `src/WhiskerToolbox/DataInspector_Widget/TensorData/`):**
    * `TensorDesigner` and `ColumnConfigDialog` select a `RowSourceSpec` (`EntityContainer`, `EntityGroup`, or `ClockGrid`) and edit one type-checked `TransformPipeline` per column driven by `resolveRowPipelineTypeChain`.
  * **Test & Fuzz Harnesses (`Test` — `tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`, `tests/Entity/oracle_v2/`):**
    * `TensorDesignFuzzFixtures` synthesizes valid and controlled-invalid `RowSourceSpec × ColumnSpec` pipelines across all `EntityKind`s and multi-rate/derived clocks, shared between Google `FuzzTest` (`fuzz_tensor_design_registry`) and `ShadowOracle` v2 (`BuildTensorDesign` in the `32 / 32` command loop + multi-input `verifyTensorDesignMetamorphicLineage` for `Laws M1 & M2`).
* **Cohesion With Sibling Roadmaps:**
  * **[Container Traits, Concepts, & Type-Mapping Consolidation (`container_traits_and_type_consolidation_roadmap.md`)](../DataManager/container_traits_and_type_consolidation_roadmap.md) *(merged)*:**
    * `EntityTrackedContainer<T>` (`DataTypeTraits.hpp`) matches the 5 discrete `RowSourceKind::EntityContainer` types (`DigitalIntervalSeries`, `DigitalEventSeries`, `LineData`, `MaskData`, `PointData`) 1-to-1, and `EntityIdElement` / `getEntityId` (`TimeSeriesConcepts.hpp`) extracts row `EntityId`s without ad-hoc 5-type switches.
    * `ClockTicksViewableContainer<T>` (`ContainerConcepts.hpp`) constrains `FilterInInterval` and `FilterAroundTick` across all 7 viewable containers while rejecting `MediaData` and `TensorData` with `PipelineErrorCode::InputTypeMismatch`.
    * Non-throwing `TypeIndexMapper::try*` (`ContainerTypeIndex.hpp`) and `kDataTypeDescriptors` (`DataManagerTypes.hpp`, including `"TensorData"`) back `resolveRowPipelineTypeChain` and `rowPipelineProducesColumnBlock` (`RowInputDescriptor` maps `DigitalIntervalSeries` rows to pure `typeid(ClockTicksInterval)`—already enrolled in `TransformsV2/core/TransformTypes.hpp`'s `ElementVariant`/`BatchVariant`—rather than `DataTraits::element_type` `ClockTicksIntervalWithId`, matching `DigitalEventSeries -> typeid(ClockTicks)`).
    * `dataTypeClassName` and `dataTypeDisplayName` (`DataManagerTypes.hpp`) replace legacy `snake_case` `convert_data_type_to_string` in `ColumnConfigDialog` `TransformsV2Widget` envelopes and `TensorDesigner` UI labels.
  * **Parallel [`JsonConfigLoading` Refactor (`json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md):** `TensorDesign` (`Tier 2b`) keeps zero CMake dependency on `src/JsonPipeline/` (`Tier 2c`), cleanly rejects 0-frame `DeclareTimeFrame` clock stubs, and enforces monotonic `ClockTicks` in `DerivedTimeFrame.cpp` (`createDerivedTimeFrame`).
  * **[`Entity Phase 6A & 6B` (`entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation):** `RowSourceKind::EntityGroup` natively covers `Phase 6B`'s 400-unit `GroupRole::ContainerCohort` tables (`RowDescriptor::EntityId` with `T_row = DigitalEventSeries` + `TrialEvokedRateContrast`), and `Phase 6A`'s single-`ColumnSpec` block steps (`EventHistogramTensor` / `AnalogGridTensor` `[N_trials, T_bins]` with `AxisScale`) plug directly into `CompiledTensorDesignPlan`'s memoized `GatherResult` execution path.
* **Non-Goals / Forbidden Knowledge:**
  * **Zero edits** to `Tier 0` (`ParameterSchema`, `TimeFrame`, `DataTypeEnum`) or `TensorData` / `RowDescriptor` (`Tier 1`); **`0 B`** per-element SoA payload or `EntitySlot` size delta (only a single-lock read-only `EntityRegistry::resolveBatchEditVersions` helper in `Entity`).
  * **Zero test/fuzz hooks, flags, or contract structs** in `src/` (Mandatory Stop-Rule #1).
  * `TransformsV2` remains `100%` unaware of `TensorDesign`, `Diagnostics`, and Qt; `TensorDesign` remains `100%` unaware of `Diagnostics` and Qt.

---

### 2. Layering, Build-Graph, & Clean-Deletion Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface Added / Modified | Deleted / Retired Surface | `target_link_libraries` Delta |
| :--- | :---: | :--- | :--- | :--- |
| `Tier 0` & `TensorData` (`Tier 1`) | `0–1` | `None` (`0 B` memory delta; `RowDescriptor::EntityId` & `createView(ClockTicks, ClockTicks)` already shipped) | `None` | `None` |
| `Entity` | `Tier 1` | **MODIFY:** `EntityRegistry.hpp` (`resolveBatchEditVersions(span<EntityId const>, span<uint32_t>) const`, 1-lock batch `EntitySlot::edit_version` reader; `0 B` `EntitySlot` delta) | `None` | `None` |
| `DataManager` | `Tier 2` | Guard `!events->storesRelativeTimes()` in `utils/TimeIndexExtractor.cpp` & monotonic `ClockTicks` in `utils/DerivedTimeFrame.cpp` | `None` | `None` |
| `GatherResult` | `Tier 2` | **MODIFY:** `GatherResult.hpp` (`createFromClockTicksWindows(source, span<ClockTicksInterval const>)` preserving row order `0..N-1` & sub-frame physical `ClockTicks` without `DigitalIntervalSeries` `.start` re-sorting or `window_tf` quantization) | `None` | `None` |
| `TransformsV2` | `Tier 2` | **MODIFY:** `core/ComputeContext.hpp` (`IPayloadProvider const *`, `EntityRegistry const *`, `EntityGroupManager const *`), `core/TypeChainResolver.hpp` (`RowInputDescriptor`, `resolveRowPipelineTypeChain`, `rowPipelineProducesColumnBlock`), `core/TensorColumnBuilders.hpp` (unified row-stream scalar & `[N, K]` block builder), `extension/gatherResult/GatherPipelineExecutor.cpp` (`MaskData`/`LineData`/`PointData` gather)<br>**NEW:** `algorithms/Temporal/TemporalSliceTransforms.hpp` (`EntityToTick`, `IntervalToTick`, `TickToInterval`, `IntervalMetric`, `ShiftTick`, `InEntityGroup`, `ConditionFactorLevel`, `FilterInInterval`, `FilterAroundTick`, `SampleAtTick`, `EventHistogramTensor`, `AnalogGridTensor`, `CountAndExposureTensor`, `PointXYTensor`, `TrialEvokedRateContrast`) | **DELETE:** `extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider` | `None` (already links `DataManager` / `Entity` / `GatherResult`) |
| `TensorDesign` | `Tier 2` | **MODIFY:** `TensorDesignSpec.hpp` (`RowSourceKind`, `RowSourceSpec`, `ColumnSpec`), `TensorDesignBuilder.{hpp,cpp}`, `Presets/BuiltInPresets.{hpp,cpp}` (pure pipeline template expanders), `register_tensordesign_commands.cpp` (`registerCommandSubPayloadValidator`)<br>**NEW:** `CompiledTensorDesignPlan.hpp` | **DELETE:** `RowType::DerivedFromSource`, `RowType::Ordinal`, `IRowModifier`, `Presets/JsonRowModifier.{hpp,cpp}`, `EffectiveRowType`, `AggregatorCompositionRules`, `ColumnOutputKind`, `GatheredOutputType` | `None` (`0` `JsonPipeline` link) |
| `Diagnostics` | `Tier 2` | `None` (`ShadowDag/CompiledShadowDag.cpp` delegates `"TensorDesign"` `OpNode`s to `CompiledTensorDesignPlan`) | **DELETE:** ~270-line private `CompiledTensorDesignNode` / `extractRowAxisFromPayload` / `sampleFloatSeriesAtRowTimes` duplicate engine | `None` (already links `PRIVATE WhiskerToolbox::TensorDesign`) |
| `DataViews` (`TensorDesigner`) | `Tier 3` | **MODIFY:** `TensorDesigner.{hpp,cpp}`, `ColumnConfigDialog.{hpp,cpp}` (3-mode `RowSourceSpec` selector + single type-checked column `TransformPipeline` editor) | **DELETE:** Row-modifier combo/stitcher & `pipeline_value_bindings` dialog plumbing | `None` |
| `fuzz_tensor_design_registry` & `test_entity_state_machine` | `Test` | **NEW:** `tests/shared/stochastic/TensorDesignFuzzFixtures.hpp`, `tests/Entity/oracle_v2/TensorDesignFuzzCoverage.test.cpp`<br>**MODIFY:** `CommandFuzzCatalog.hpp`, `ScratchPipelineSynthesizer.hpp`, `MetamorphicLineageVerifier.hpp` | Retire obsolete static 10-pair `FuzzScalarPresetComposition` stub | `None` |

---

### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/Entity/EntityRegistry.hpp
// Single-lock batch reader of 12-byte EntitySlot::edit_version (writes 0 for unknown/tombstoned IDs,
// >= 1 for live entities) powering O(Delta N) dirty-row lazy recompute and incremental table rebuilds.
class EntityRegistry : public std::enable_shared_from_this<EntityRegistry> {
public:
    void resolveBatchEditVersions(
            std::span<EntityId const> ids,
            std::span<std::uint32_t> out_versions,
            EntityId expected_owner_container_id = EntityId{0}) const;
};


// MODIFY: src/GatherResult/GatherResult.hpp
// Row-order-preserving physical ClockTicks gather factory: avoids DigitalIntervalSeries auto-sorting
// (which would swap rows when derived windows around interval ends cross) and avoids quantizing
// sub-frame ClockTicks offsets (+/- 300 ticks, +30000 post-end ticks) onto a coarser row TimeFrame.
template<typename T>
class GatherResult {
public:
    template<typename U = T>
        requires Neuralyzer::Gather::ClockTicksViewableDataType<U>
    [[nodiscard]] static GatherResult createFromClockTicksWindows(
            std::shared_ptr<U> source,
            std::span<ClockTicksInterval const> row_windows,
            std::span<ClockTicks const> alignment_ticks = {});
};


// MODIFY: src/TransformsV2/core/ComputeContext.hpp
// Injects read-only IPayloadProvider, EntityRegistry, and EntityGroupManager handles so payload-bound
// slice/sample and group-membership steps resolve identically on live DataManager and replay overlays.
class EntityGroupManager;
class EntityRegistry;
class IPayloadProvider;

namespace Neuralyzer::Transforms::V2 {
struct ComputeContext {
    // ... existing progress, cancellation, derived_property_cache fields ...
    IPayloadProvider const * payload_provider = nullptr;
    EntityRegistry const * entity_registry = nullptr;
    EntityGroupManager const * entity_groups = nullptr;
};
} // namespace Neuralyzer::Transforms::V2


// NEW: src/TransformsV2/algorithms/Temporal/TemporalSliceTransforms.hpp
// 1-to-1 temporal geometry element transforms + payload-bound DataObject slice/sample steps.
#ifndef NEURALYZER_V2_TEMPORAL_SLICE_TRANSFORMS_HPP
#define NEURALYZER_V2_TEMPORAL_SLICE_TRANSFORMS_HPP

#include "Entity/EntityId.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <string>

namespace Neuralyzer::Transforms::V2 {

enum class IntervalAnchor : std::uint8_t { Start = 0, End = 1, Center = 2 };
enum class IntervalScalarMetric : std::uint8_t { StartTick = 0, EndTick = 1, DurationTicks = 2 };

/// Entity-level group membership indicator: EntityId -> float (1.0f if in group_id, 0.0f otherwise)
struct InEntityGroupParams {
    GroupId group_id{0};
};

/// Entity-level categorical factor level: EntityId -> float (0-based level index in factor_id, or NaN if unlabeled)
struct ConditionFactorLevelParams {
    ConditionFactorId factor_id{0};
};

/// Entity-level temporal projection: timed EntityId (LineEntity, MaskEntity, PointEntity, EventEntity) -> ClockTicks
/// Resolved via IPayloadProvider::resolveEntityClockTicks(eid) so spatial entities whose raw value struct
/// (Line2D, Mask2D, Point2D) lacks a timestamp can still anchor cross-container slices/samples.
struct EntityToTickParams {
    ClockTicks offset{0};
};

/// Element transform: ClockTicksInterval -> ClockTicks
struct IntervalToTickParams {
    IntervalAnchor anchor = IntervalAnchor::Start;
    ClockTicks offset{0};
};

/// Element transform: ClockTicks -> ClockTicksInterval ([tick - pre, tick + post])
struct TickToIntervalParams {
    ClockTicks pre{0};
    ClockTicks post{0};
};

/// Element transform: ClockTicks -> ClockTicks (tick + offset)
struct ShiftTickParams {
    ClockTicks offset{0};
};

/// Element transform: ClockTicksInterval -> float (replaces ColumnRecipe::interval_property)
struct IntervalMetricParams {
    IntervalScalarMetric metric = IntervalScalarMetric::DurationTicks;
};

/// Payload-bound projection: (ClockTicksInterval window, source: X) -> std::shared_ptr<X>
/// Payload-bound projection: (ClockTicksInterval window, source: X) -> std::shared_ptr<X>
/// Zero-copy view via X::createView(source, window.start, window.end) across all 7 viewable types
/// (AnalogTimeSeries, RaggedAnalogTimeSeries, DigitalEventSeries, DigitalIntervalSeries,
/// MaskData, LineData, PointData). When half_open == true, excludes events at exact window.end
/// so contiguous bins ([0, 600), [600, 1200)) never double-count boundary spikes.
struct FilterInIntervalParams {
    std::string source_key;          ///< Authoring key; bound to resolved_source_id at plan compile time
    EntityId resolved_source_id{0};  ///< RenameData- & OverlayPayloadProvider-safe ContainerEntity handle
    bool half_open = false;          ///< True -> [window.start, window.end); False -> [window.start, window.end]
};

/// Multi-column block transforms (sub-DataObject / element -> TensorData [N_rows, K] with AxisScale):
/// Allow a SINGLE ColumnSpec to emit K columns (e.g. 200 PSTH bins, 2 keypoint XY cols, or 2 count/exposure cols).
/// `num_bins` uses StructuralSelector / FixedParameterTag so terminal [T_bins, 1] shapes stay invariant under Sobol sweeps.
struct EventHistogramTensorParams {
    std::size_t num_bins = 200;      ///< Excluded from Sobol perturbation (preserves fixed T_bins output shape)
    SampleRateHz ticks_per_second{30000.0};
    std::string time_unit = "ms";    ///< Populates AxisDescriptor::scale (UniformAxisScale) on Axis 1
};

struct AnalogGridTensorParams {
    std::size_t num_bins = 200;      ///< Excluded from Sobol perturbation (preserves fixed T_bins output shape)
    SampleRateHz ticks_per_second{30000.0};
    std::string time_unit = "ms";
};

struct CountAndExposureTensorParams {
    SampleRateHz ticks_per_second{30000.0}; ///< Emits 2 columns: ["spike_count", "exposure_sec"]
};

struct PointXYTensorParams {
    std::string name_prefix;         ///< Emits 2 columns: ["<prefix>_x", "<prefix>_y"] in one PointData lookup
};

/// Dual of FilterInInterval for ContainerCohort rows (T_row = DigitalEventSeries):
/// Scores each unit container against shared session stimulus vs. baseline DigitalIntervalSeries.
struct TrialEvokedRateContrastParams {
    std::string stim_intervals_key;
    EntityId resolved_stim_id{0};
    std::string base_intervals_key;
    EntityId resolved_base_id{0};
    SampleRateHz ticks_per_second{30000.0};
};

/// Payload-bound projection: (ClockTicks t_0, source: X) -> std::shared_ptr<X> over [t_0 - pre, t_0 + post].
/// When X == DigitalEventSeries and relative_time == true, emits relative event times centered at t_0 = 0
/// (eliminating pipeline_value_bindings while preserving pre-onset events with pre > 0).
struct FilterAroundTickParams {
    std::string source_key;
    EntityId resolved_source_id{0};
    ClockTicks pre{0};
    ClockTicks post{0};
    bool relative_time = true;
};

/// Payload-bound sample: (ClockTicks t_0, source: X) -> float (for AnalogTimeSeries, causal preceding
/// sample within [first_tick, last_tick], NaN out of bounds) or 1-tick sub-DataObject view
/// [t_0 + offset, t_0 + offset] (for RaggedAnalog / PointData / LineData / MaskData).
struct SampleAtTickParams {
    std::string source_key;
    EntityId resolved_source_id{0};
    ClockTicks offset{0};
};

void registerTemporalSliceTransforms();

} // namespace Neuralyzer::Transforms::V2

#endif // NEURALYZER_V2_TEMPORAL_SLICE_TRANSFORMS_HPP


// MODIFY: src/TransformsV2/core/TypeChainResolver.hpp
// Static type-chain validation starting from a typed row EntityKind (or ClockGrid ClockTicks):
// allows both entity-level steps (EntityToTick, group membership) AND automatic payload dereference
// (LineEntity -> Line2D, IntervalEntity -> ClockTicksInterval, ContainerEntity -> cohort container type).
namespace Neuralyzer::Transforms::V2 {

struct RowInputDescriptor {
    std::optional<EntityKind> entity_kind{};      ///< Set for EntityContainer / EntityGroup rows; nullopt for ClockGrid
    std::type_index dereferenced_value_type{typeid(ClockTicks)}; ///< Line2D, Mask2D, ClockTicksInterval, DigitalEventSeries, etc.
};

using ExternalSourceTypeLookupFn =
        std::function<std::optional<std::type_index>(std::string_view source_key, EntityId resolved_id)>;

[[nodiscard]] TypeChainResult resolveRowPipelineTypeChain(
        RowInputDescriptor const & row_input,
        TransformPipeline const & pipeline,
        ExternalSourceTypeLookupFn const & resolve_external_source = {});

/// True when @p pipeline resolves to a scalar float ([N, 1]) OR a 2D TensorData block ([N, K]).
[[nodiscard]] bool rowPipelineProducesColumnBlock(
        RowInputDescriptor const & row_input,
        TransformPipeline const & pipeline,
        ExternalSourceTypeLookupFn const & resolve_external_source = {});

} // namespace Neuralyzer::Transforms::V2


// MODIFY: src/TensorDesign/TensorDesignSpec.hpp
// Unified Row DAG (Root -> optional nested row_pipeline) + 1-pipeline ColumnSpec (-> float | TensorData [N, K]).
// Uses structured PipelineDescriptor objects (no double-escaped JSON strings; supports Commands --var substitution).
#ifndef TENSOR_DESIGN_SPEC_HPP
#define TENSOR_DESIGN_SPEC_HPP

#include "Entity/EntityTypes.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Neuralyzer::TensorDesign {

enum class RowSourceKind : std::uint8_t {
    None = 0,
    EntityContainer = 1, ///< Discrete container -> EntityId (or Ordinal when row_pipeline synthesizes sub-items / unbound)
    EntityGroup = 2,     ///< Homogeneous EntityGroup (element subset OR ContainerCohort) -> EntityId
    ClockGrid = 3        ///< TimeFrame (time_key) or AnalogTimeSeries grid (data_key) -> TimeFrameIndex
};

struct RowSourceSpec {
    RowSourceKind kind = RowSourceKind::None;
    std::string data_key;          ///< Active for EntityContainer or Analog-backed ClockGrid
    std::string time_key;          ///< Active for TimeFrame-backed ClockGrid
    GroupId group_id{0};           ///< Active for EntityGroup
    /// Optional table-wide Row TransformPipeline as a nested JSON object (e.g. AdjustDigitalIntervals -> SubdivideDigitalIntervals)
    std::optional<Transforms::V2::Examples::PipelineDescriptor> row_pipeline{};
};

struct ColumnSpec {
    std::string name;              ///< Column name (for -> float) or prefix/block label (for -> TensorData [N, K])
    /// Single nested PipelineDescriptor JSON object: RowInput -> ... -> float | TensorData [N, K]
    Transforms::V2::Examples::PipelineDescriptor pipeline{};
};

struct TensorDesignSpec {
    std::string tensor_key;
    std::string output_time_key = "default";
    RowSourceSpec row_source;
    std::vector<ColumnSpec> columns;
};

} // namespace Neuralyzer::TensorDesign

#endif // TENSOR_DESIGN_SPEC_HPP


// NEW: src/TensorDesign/CompiledTensorDesignPlan.hpp
// Single canonical IPayloadProvider-backed compiler/evaluator shared by TensorDesignBuilder (lazy)
// and Diagnostics::CompiledShadowDag / MetamorphicLineageVerifier (materialized counterfactuals).
#ifndef NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP
#define NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <memory>
#include <typeindex>
#include <vector>

class DataManager;
class EntityGroupManager;
class EntityRegistry;
class IPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

struct ResolvedTensorDesignProvenance {
    std::vector<Entity::Lineage::OpInputEdge> input_edges;
    std::vector<std::vector<EntityId>> per_column_observed_entities;
    Entity::Lineage::MappingDescriptor row_mapping{Entity::Lineage::PiecewiseRunMap{}};
    Entity::Lineage::CouplingStencil composed_stencil{Entity::Lineage::PointwiseCoupling{}};
    std::uint16_t mapping_input_slot = 0U; ///< Always slot 0 (never kAllElementInputSlots)
};

class CompiledTensorDesignPlan {
public:
    /// Compile and type-check a TensorDesignSpec against live DataManager containers/groups/clocks,
    /// binding every external slice/sample source_key to its ContainerEntity EntityId.
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromSpec(DataManager const & dm, TensorDesignSpec const & spec);

    /// Recompile from a recorded "TensorDesign" OpNode using versioned OpInputEdge slots
    /// (immune to post-commit RenameData / RenameTimeFrame during CompiledShadowDag replay).
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromOpNode(
            Entity::Lineage::OpNode const & op,
            IPayloadProvider const & base_payloads,
            EntityRegistry const & registry,
            EntityGroupManager const * groups = nullptr);

    /// Return the static Step-0 row input descriptor (EntityKind + dereferenced value type_index).
    [[nodiscard]] Transforms::V2::RowInputDescriptor rowInputDescriptor() const noexcept;

    /// Assemble a lazy-column TensorData bound to @p payloads (with dirty-row edit_version caching
    /// and optional DataManager observer wiring via TensorColumnInvalidation).
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            DataManager * dm_for_observers = nullptr) const;

    /// Rebuild a lazy TensorData from the same recipe while carrying over cached column floats for
    /// all surviving (EntityId, edit_version) rows whose external slice/clock VersionedEntityIds match.
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    rebuildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            TensorData const & previous_tensor,
            Entity::Lineage::OpNode const & previous_op,
            DataManager * dm_for_observers = nullptr) const;

    /// Evaluate all columns immediately into contiguous 2D ArmadilloTensorStorage against @p payloads
    /// (shares memoized GatherResult<X> views across columns; allocates 0 EntityRegistry slots).
    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateMaterialized(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) const;

    [[nodiscard]] ResolvedTensorDesignProvenance const & provenance() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl const> _impl;
};

} // namespace Neuralyzer::TensorDesign

#endif // NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP


// NEW: tests/shared/stochastic/TensorDesignFuzzFixtures.hpp
// Shared stochastic generator & invariant oracle for Google FuzzTest and ShadowOracle v2.
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP

#include "TensorDesign/TensorDesignSpec.hpp"
#include "stochastic/PipelineFuzzFixtures.hpp"
#include "stochastic/StochasticDataBuilders.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class DataManager;
class TensorData;

namespace Neuralyzer::TestStochastic {

struct FuzzColumnPipelineSpec {
    std::uint8_t geometry_selector = 0;   ///< Direct T_row, IntervalToTick, TickToInterval, IntervalMetric
    std::uint8_t projection_selector = 0; ///< None (pure element/cohort), FilterInInterval, FilterAroundTick, SampleAtTick
    std::uint8_t target_slot_selector = 0;
    std::int16_t window_pre = 0;
    std::int16_t window_post = 0;
    bool allow_type_mismatch = false;     ///< Controlled negative fuzzing of TypeChainResolver rejections
    std::vector<FuzzStepSpec> post_slice_steps;
    std::uint16_t reduction_selector = 0;
};

struct FuzzTensorDesignWorkspaceSpec {
    std::uint8_t primary_clock_mode = 0;
    std::uint8_t secondary_clock_mode = 3;
    std::vector<FuzzContainerSpec> containers;
};

struct FuzzTensorDesignInput {
    std::uint8_t row_kind_selector = 0;   ///< EntityContainer (all 5 discrete types), EntityGroup, ClockGrid, + negative None
    std::uint8_t row_source_selector = 0;
    bool explicit_output_time_key = false;
    std::vector<FuzzColumnPipelineSpec> columns;
};

void populateFuzzTensorDesignWorkspace(DataManager & dm, FuzzTensorDesignWorkspaceSpec const & ws_spec);
[[nodiscard]] TensorDesign::TensorDesignSpec decodeFuzzTensorDesignSpec(DataManager & dm, FuzzTensorDesignInput const & input);
[[nodiscard]] std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>> collectTensorDesignJsonSeeds();
[[nodiscard]] std::optional<std::string> verifyDesignedTensorInvariants(
        DataManager & dm,
        TensorDesign::TensorDesignSpec const & spec,
        TensorData & lazy_tensor);

} // namespace Neuralyzer::TestStochastic

#endif // NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP
```

---

### 4. Alternatives Considered

* **Ephemeral Trial-Slice Sub-Containers vs. Persistent `ContainerEntity` Cohort Rows:**
  * *Selected:* Persistent session containers in an `EntityGroup` (`ContainerCohort`, e.g., 400 sorted unit `DigitalEventSeries` containers) use their existing `ContainerEntity` `EntityId`s as rows (`RowSourceKind::EntityGroup`), whereas ephemeral sub-container views sliced per trial by `FilterInInterval` / `FilterAroundTick` remain unbound (`EntityId{0}`), zero-copy `GatherResult<X>` views keyed by the **row entity's `EntityId`** (e.g., `trial_id[i]`).
  * *Rejected:* Minting new `ContainerEntity` slots in `EntityRegistry` for every `(row, column)` slice view (breaks cross-column `EntityId` identity on row `i`, bloats `ContainerMeta` by $O(N \cdot K)$ per table, and violates the zero-lock, `0`-allocation invariant across $K = 1{,}000$ `CompiledShadowDag` Monte Carlo draws).
* **Clock-Grid Signal Tensors (`RowDescriptor::TimeFrameIndex`) vs. Forcing `TimeEntity` Allocation:**
  * *Selected:* Keep `RowSourceKind::ClockGrid` emitting `RowDescriptor::TimeFrameIndex` (`16 B` `DenseTimeIndexStorage` + `TimeFrameEntity` clock edge) while all discrete tabular sources emit `RowDescriptor::EntityId`.
  * *Rejected:* Minting $1{,}000{,}000$ `TimeEntity` slots (`20 MB` overhead) to represent a `[1,000,000 × 64]` voltage matrix, which also breaks downstream signal transforms (`TensorCentralDifference`, `TensorTemporalNeighbors`, `TensorToAnalog`) that require `RowType::TimeFrameIndex`.
* **External `DataObject` Resolution Inside Column Pipelines:**
  * *Selected:* Payload-bound slice/sample steps (`FilterInInterval`, `FilterAroundTick`, `SampleAtTick`) store `source_key` for JSON authoring, bind `resolved_source_id` (`EntityId`) at plan compilation, and fetch payloads via `ComputeContext::payload_provider` (`IPayloadProvider const *`).
  * *Rejected:* (a) Keeping `ColumnRecipe::source_key` + `row_pipeline_json` + `pipeline_value_bindings` as separate fields outside `TransformPipeline` (splits one logical pipeline across three JSON strings and blocks pure element/cohort columns that need no second container); (b) passing `DataManager *` into `TransformPipeline` (breaks `OverlayPayloadProvider` shadow replay and couples `TransformPipeline` to mutable key strings).
* **Cardinality-Changing Row Filters (`N_out != N_in`):**
  * *Selected:* Require operations that create, filter, merge, or drop row entities (e.g., `AdjustDigitalIntervals` with `min_duration_ticks`, `AnalogIntervalThreshold`) to run as upstream `TransformsV2` `OpNode`s (or `EntityGroup` filters) *before* `TensorDesign`, while column pipelines strictly map `1` `T_row` $\to$ `1` `float` (`NaN` on missing data).
  * *Rejected:* Allowing per-column pipelines to drop or duplicate rows (causes column length mismatches within the same `TensorData` and breaks Monte Carlo replay whenever a perturbation changes intermediate interval counts $N^{(k)}$).

---

## 3. Unified Column Pipeline Examples & v1 $\to$ v2 JSON Comparison

### Supported Row Domains & Column Pipeline Chains

| `RowSourceSpec` | Row `T_row` (`std::type_index`) | `RowDescriptor` | Example Single-Pipeline Column (`pipeline`) | Execution Shape |
| :--- | :--- | :--- | :--- | :--- |
| `EntityContainer("masks")` | `Mask2D` | `EntityId` (`MaskEntity`) | `MaskSkeletonize -> MaskToLine -> LineLength` | 512-elem L1 batch (`0` views) |
| `EntityContainer("whiskers")` | `Line2D` | `EntityId` (`LineEntity`) | `LineCurvature` (`position = 0.5`) | 512-elem L1 batch (`0` views) |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalMetric(DurationTicks)` | 512-elem L1 batch (`0` views) |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `FilterInInterval("curvature") -> RangeReduction("MeanValue")` | Memoized `GatherResult<Analog>` |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `FilterInInterval("masks") -> MaskArea -> RangeReduction("MaxValue")` | Memoized `GatherResult<MaskData>` *(newly unlocked)* |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalToTick(Start) -> SampleAtTick("angle")` | Bulk `ClockTicks` sample (`0` views) |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalToTick(Start) -> SampleAtTick("nose_kp") -> PointCoordinate("X") -> RangeReduction("FirstValue")` | 1-tick view / direct point projection |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalToTick(Start) -> FilterAroundTick("spikes", pre=50, post=150, relative=true) -> RangeReduction("EventCountInWindow", [-50, 150])` | Memoized relative `GatherResult<Event>` *(fixes pre-onset clipping)* |
| `EntityContainer("stimuli")` | `ClockTicks` | `EntityId` (`EventEntity`) | `TickToInterval(pre=100, post=200) -> FilterInInterval("lfp") -> RangeReduction("MaxValue")` | `GatherResult<Analog>` on event rows *(newly unlocked)* |
| `EntityGroup(cohort_400_units)` | `DigitalEventSeries` | `EntityId` (`ContainerEntity`) | `RangeReduction("EventCount")` | Direct per-unit container evaluation |
| `ClockGrid(time_key="camera")` | `ClockTicks` | `TimeFrameIndex` (`16 B` dense) | `SampleAtTick("lfp")` | $O(N)$ same-clock copy or bulk `ClockTicks` scan |

### JSON Schema Simplification (Before vs. After)

**v1 (3 nested JSON-in-JSON pipelines + `pipeline_value_bindings` — clips negative `window_start`):**
```json
{
  "name": "onset_spikes",
  "source_key": "spikes",
  "pipeline_json": "{\"steps\":[{\"step_id\":\"norm\",\"transform_name\":\"NormalizeDigitalEventSeriesRelative\",\"parameters\":{\"alignment_time\":0},\"param_bindings\":{\"alignment_time\":\"row_alignment_time\"}}],\"range_reduction\":{\"reduction_name\":\"EventCountInWindow\",\"parameters\":{\"window_start\":-50.0,\"window_end\":150.0}}}",
  "pipeline_value_bindings": [
    {
      "source_key": "contacts",
      "source_pipeline_json": "{\"steps\":[{\"step_id\":\"s\",\"transform_name\":\"IntervalToEvent\",\"parameters\":{\"point\":\"start\"}}]}",
      "store_key": "row_alignment_time"
    }
  ]
}
```

**v2 (1 flat, statically type-checked `TransformPipeline` — preserves pre-onset `[-50, 0)` spikes):**
```json
{
  "name": "onset_spikes",
  "pipeline": {
    "steps": [
      { "step_id": "onset", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
      { "step_id": "slice", "transform_name": "FilterAroundTick", "parameters": { "source_key": "spikes", "pre": 50, "post": 150, "relative_time": true } }
    ],
    "range_reduction": {
      "reduction_name": "EventCountInWindow",
      "parameters": { "window_start": -50.0, "window_end": 150.0 }
    }
  }
}
```
*(Note: Allowing `"pipeline"` to be an inline JSON object rather than a double-escaped JSON-in-JSON string also makes hand-authored and fuzzed `BuildTensorDesign` configs dramatically cleaner.)*

---

## 4. Concrete Scenarios: Row & Column Pipeline Pseudocode

Walking through end-to-end scenarios makes explicit what state a row holds, what `ColumnSpec::pipeline` executes, and which C++ pieces already exist vs. need to be built.

### Scenario 1: Features of Lines in `LineData` (Each Row Is a `LineEntity`, Column Is Length)

**Dataset Setup (Multi-Line Video Frames):**
`"whiskers"` is a `LineData` container on the `"camera"` `TimeFrame` with multiple tracked whiskers per frame:
- Frame `10`: `e_101` (C1 `Line2D`), `e_102` (C2 `Line2D`), `e_103` (C3 `Line2D`)
- Frame `11`: `e_104` (C1 `Line2D`), `e_105` (C2 `Line2D`)
- Total entries: **$N = 5$ lines (`5` `LineEntity`s)** across `2` timestamps.

*(Why v1 failed here: v1's `DerivedFromSource` called `getTimesWithData()`, creating only `2` timestamp rows `[10, 11]`, allocated an intermediate `RaggedAnalogTimeSeries` via `CalculateLineLength`, and sampled only the first float per frame—silently dropping 3 of the 5 lines.)*

#### 1. What Is a Row? (Unified Versioned-Entity Row Snapshot)
Every entity-backed table—whether `LineData`, `DigitalIntervalSeries`, `MaskData`, `PointData`, `DigitalEventSeries`, or `EntityGroup`—uses the **exact same `FrozenEntityRowAxis`** storing **only `EntityId`s (`8 B/row`) + SoA `edit_version`s (`4 B/row`)** (zero copies of `Line2D` or `ClockTicksInterval` payloads!):

```cpp
// Shared across ALL EntityContainer and EntityGroup tables:
struct FrozenEntityRowAxis {
    VersionedEntityId row_container_vid;                    // {containerId("whiskers"), whiskers->version()} (0 for multi-container group)
    VersionedEntityId row_clock_vid;                        // {clockId("camera"), camera_tf_version}
    EntityKind row_entity_kind;                             // EntityKind::LineEntity (Scenario 1) or IntervalEntity (Scenario 2)
    std::shared_ptr<std::vector<EntityId> const> entity_ids;// [e_101, e_102, e_103, e_104, e_105] (N = 5)
    std::vector<std::uint32_t> build_edit_versions;         // Queried in 1 lock via EntityRegistry::resolveBatchEditVersions
    RowDescriptor row_descriptor;                           // RowDescriptor::fromEntityIds(entity_ids, camera_tf)
    bool is_full_single_container = true;
};
```

#### 2. What Is the Column Pipeline? (Design JSON & Static Type Chain)
```json
{
  "tensor_key": "whisker_line_features",
  "row_source": { "kind": "entity_container", "data_key": "whiskers" },
  "columns": [
    {
      "name": "length",
      "pipeline": {
        "steps": [
          { "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }
        ]
      }
    },
    {
      "name": "distal_curvature",
      "pipeline": {
        "steps": [
          { "step_id": "tip", "transform_name": "ExtractLineSubsegment", "parameters": { "start_position": 0.7, "end_position": 1.0 } },
          { "step_id": "curv", "transform_name": "CalculateLineCurvature", "parameters": { "position": 0.5 } }
        ]
      }
    }
  ]
}
```
- **Static Type Chain (`resolveRowPipelineTypeChain`):**
  - Step 0 starts at `RowInputDescriptor{ .entity_kind = LineEntity, .dereferenced_value_type = typeid(Line2D) }`:
  - `"length"`: `LineEntity` $\xrightarrow{\text{deref}}$ `typeid(Line2D)` $\xrightarrow{\text{CalculateLineLength}}$ `typeid(float)` $\implies$ valid (`0` `RangeReduction` needed).
  - `"distal_curvature"`: `LineEntity` $\xrightarrow{\text{deref}}$ `typeid(Line2D)` $\xrightarrow{\text{ExtractLineSubsegment}}$ `typeid(Line2D)` $\xrightarrow{\text{CalculateLineCurvature}}$ `typeid(float)` $\implies$ valid.
  - *(And if a third column on this same table starts with `EntityToTick()`, `LineEntity` projects its timestamp `ClockTicks` via `resolveEntityClockTicks(eid)` before slicing/sampling another container!)*

#### 3. Lazy Column Evaluation Pseudocode (With Dirty-Row `edit_version` Cache)
```cpp
struct VersionedColumnCache {
    VersionedEntityId cached_container_vid{};
    std::vector<std::uint32_t> cached_row_versions;
    std::vector<float> values;
};

std::vector<float> evaluateLineElementColumn(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        FrozenEntityRowAxis const & rows,
        CompiledElementChain<Line2D, float> const & chain,
        VersionedColumnCache & cache)
{
    std::size_t const n_rows = rows.entity_ids->size();
    auto const line_data = payloads.getLatestPayloadAs<LineData>(rows.row_container_vid.id);
    if (!line_data) {
        return std::vector<float>(n_rows, quiet_NaN); // container deleted after tensor build
    }

    // LEVEL 1 — Container VersionedEntityId short-circuit (O(1), 0 row checks):
    VersionedEntityId const live_vid{rows.row_container_vid.id, line_data->version()};
    if (!cache.values.empty() && cache.cached_container_vid == live_vid) {
        return cache.values;
    }

    // INITIAL FULL-CONTAINER FAST PATH (O(N) contiguous L1-chunked SoA scan, 0 ID lookups):
    if (cache.values.empty() && rows.is_full_single_container && live_vid == rows.row_container_vid) {
        cache.values = chain.executeContiguousBatch512(line_data->owningDataSpan());
        cache.cached_container_vid = live_vid;
        cache.cached_row_versions = rows.build_edit_versions;
        return cache.values;
    }

    // LEVEL 2 — Per-row edit_version diff (1 mutex lock -> recomputes ONLY dirty rows!):
    std::vector<std::uint32_t> live_versions(n_rows, 0U);
    registry.resolveBatchEditVersions(*rows.entity_ids, live_versions);

    if (cache.values.size() != n_rows) {
        cache.values.assign(n_rows, quiet_NaN);
        cache.cached_row_versions.assign(n_rows, 0U);
    }

    IndexedBatch512<Line2D> dirty_batch;
    for (std::size_t r = 0; r < n_rows; ++r) {
        if (live_versions[r] == 0U) { // tombstoned entity -> NaN
            cache.values[r] = quiet_NaN;
            continue;
        }
        if (live_versions[r] == cache.cached_row_versions[r]) {
            continue; // UNCHANGED ROW -> reuse cached float!
        }
        if (auto line_ref = line_data->getDataByEntityId((*rows.entity_ids)[r])) {
            dirty_batch.push(r, line_ref->get());
            if (dirty_batch.full()) dirty_batch.flushThrough(chain, cache.values);
        } else {
            cache.values[r] = quiet_NaN;
        }
    }
    dirty_batch.flushThrough(chain, cache.values);
    cache.cached_container_vid = live_vid;
    cache.cached_row_versions = std::move(live_versions);
    return cache.values;
}
```

#### 4. What Scenario 1 Reveals Needs to Be Implemented
* **Already exists in `src/`:**
  * `CalculateLineLength`, `ExtractLineSubsegment`, `CalculateLineCurvature` (`ElementRegistry`), `RowDescriptor::fromEntityIds`, `RaggedTimeSeries::owningDataSpan()` / `getDataByEntityId(EntityId)`, 12-byte `EntitySlot::edit_version`, and 512-element `IParamExecutor::executeBatch`.
* **New / updated plumbing required:**
  1. **Single-lock `EntityRegistry::resolveBatchEditVersions` & element `edit_version` audit:** Batch-read `EntitySlot::edit_version` (`0` if tombstoned) and verify every in-place discrete-element mutator bumps the element's `edit_version`.
  2. **`RowInputDescriptor` in `TypeChainResolver`:** Start from `{ EntityKind::LineEntity, typeid(Line2D) }` (allowing direct `Line2D` element steps as well as `EntityToTick` timestamp projection).
  3. **Direct dirty-row element-chain executor (`TensorColumnBuilders`):** Evaluate `T_row -> ... -> float` directly into `std::vector<float>(N)` with Level-1 container `VersionedEntityId` + Level-2 per-row `edit_version` caching (eliminating intermediate `RaggedAnalogTimeSeries` allocation and timestamp re-indexing).
  4. **Row-container observer & slot-0 provenance:** Subscribe `per_column_observed_entities[c]` to `row_container_vid.id` and commit `slot 0 = row_container_vid` (`mapping_input_slot = 0U`, `AffineBijection1To1(N)` or `BitmaskSurvivor1To1`).

---

### Scenario 2: Trial-Aligned Spike Counts at Multiple Anchors (`Start ± 300`, `End ± 300`, `End + 30000 ± 300` `ClockTicks`)

**Dataset Setup (Cross-Clock `30 Hz` Trial Intervals $\times$ `30 kHz` Spike Events, With Overlapping Trials):**
- `"trials"` is a `DigitalIntervalSeries` on a `30 Hz` `"camera"` `TimeFrame` (`1` frame = `1,000` `ClockTicks`):
  - Row `0` (`e_201@v1`): frames `[10, 90]` $\to$ dereferences to `ClockTicksInterval{ 10'000, 90'000 }`
  - Row `1` (`e_202@v1`): overlapping sub-bout frames `[20, 40]` $\to$ dereferences to `ClockTicksInterval{ 20'000, 40'000 }`
- `"spikes"` is a `DigitalEventSeries` on a `30 kHz` `"ephys"` `TimeFrame` (`1` sample = `1` `ClockTick`, recording out to `1'200'000` ticks even if `"camera"` stops at `1'000'000` ticks).
- **Goal (3 columns):**
  1. `"spikes_start_pm300"`: spike count in `[start - 300, start + 300]` `ClockTicks`
  2. `"spikes_end_pm300"`: spike count in `[end - 300, end + 300]` `ClockTicks`
  3. `"spikes_post_end_30k_pm300"`: spike count in `[end + 30'000 - 300, end + 30'000 + 300]` `ClockTicks`

*(Three v1 bugs exposed by this scenario: (a) `EventToInterval` operated in `TimeFrameIndex` units on `"camera"`, so `±300` `ClockTicks` (`0.3` camera frames!) collapsed to `0` frames and `end + 30'000` clamped at the camera clock's end; (b) `IntervalToEvent("end")` built an intermediate `DigitalEventSeries`, which deduplicates equal timestamps and drops rows whenever two overlapping trials share an end tick; (c) `EventToInterval` built an intermediate `DigitalIntervalSeries`, which **auto-sorts by `.start`**—silently swapping Row `0` (`end = 90'000`) and Row `1` (`end = 40'000`) in Columns 2 & 3!)*

#### 1. What Is a Row? (Exact Same `FrozenEntityRowAxis` — Only `EntityId`s + `edit_version`s!)
Scenario 2 uses the **exact same `FrozenEntityRowAxis` struct as Scenario 1** (`row_entity_kind = EntityKind::IntervalEntity`, `entity_ids = [e_201, e_202]`, `build_edit_versions = [1, 1]`)—**no `vector<ClockTicksInterval>` copy**! Interval bounds are dereferenced dynamically by `EntityId` from `"trials"` (`getIntervalByEntityId(eid)`), so:
- Adding/deleting intervals in `"trials"` never changes the tensor's 2-row `entity_ids` axis (`0` `LazyColumnTensorStorage` shape-mismatch crash; deleted `e_202` becomes `NaN`).
- Editing `e_201`'s end boundary in `"trials"` bumps `e_201` to `v2`, invalidates `"trials"` observers, and recomputes **only Row `0`** while reusing Row `1` (`e_202@v1`)!

#### 2. What Are the Column Pipelines? (Design JSON & Static Type Chains)
All three columns compose the **exact same four steps** (`IntervalToTick` $\to$ `TickToInterval` $\to$ `FilterInInterval` $\to$ `EventCount`):

```json
{
  "tensor_key": "trial_anchor_spike_counts",
  "row_source": { "kind": "entity_container", "data_key": "trials" },
  "columns": [
    {
      "name": "spikes_start_pm300",
      "pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } },
          { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
        ],
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_end_pm300",
      "pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } },
          { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
        ],
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_post_end_30k_pm300",
      "pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 30000 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } },
          { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
        ],
        "range_reduction": { "reduction_name": "EventCount" }
      }
    }
  ]
}
```
- **Static Type Chain (`resolveRowPipelineTypeChain`):**
  `IntervalEntity` $\xrightarrow{\text{deref}}$ `typeid(ClockTicksInterval)` $\xrightarrow{\text{IntervalToTick}}$ `typeid(ClockTicks)` $\xrightarrow{\text{TickToInterval}}$ `typeid(ClockTicksInterval)` $\xrightarrow{\text{FilterInInterval("spikes")}}$ `typeid(DigitalEventSeries)` $\xrightarrow{\text{EventCount}}$ `typeid(int) -> float` $\implies$ valid.

#### 3. Lazy Column Evaluation Pseudocode (Dereferencing `IntervalEntity` + Row-Order `GatherResult`)
```cpp
std::vector<float> evaluateIntervalSliceColumn(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        FrozenEntityRowAxis const & rows,
        CompiledElementChain<ClockTicksInterval, ClockTicksInterval> const & window_prefix,
        EntityId target_source_id,                     // resolved containerId("spikes")
        TransformPipeline const & post_slice_pipeline, // [] + RangeReduction("EventCount")
        VersionedSliceColumnCache & cache)
{
    std::size_t const n_rows = rows.entity_ids->size();
    auto const trials = payloads.getLatestPayloadAs<DigitalIntervalSeries>(rows.row_container_vid.id);
    auto const spikes = payloads.getLatestPayloadAs<DigitalEventSeries>(target_source_id);
    if (!trials || !trials->getTimeFrame() || !spikes || !spikes->getTimeFrame()) {
        return std::vector<float>(n_rows, quiet_NaN);
    }

    VersionedEntityId const live_trials_vid{rows.row_container_vid.id, trials->version()};
    VersionedEntityId const live_spikes_vid{target_source_id, spikes->version()};
    bool const spikes_changed = (cache.cached_target_vid != live_spikes_vid);
    if (!cache.values.empty() && !spikes_changed && cache.cached_row_container_vid == live_trials_vid) {
        return cache.values; // LEVEL 1 — O(1) hit: neither trials nor spikes changed
    }

    // Determine which rows need evaluation (all live rows if spikes changed; ONLY dirty trial IDs if only trials changed):
    std::vector<std::uint32_t> live_row_versions(n_rows, 0U);
    registry.resolveBatchEditVersions(*rows.entity_ids, live_row_versions);

    std::vector<std::size_t> dirty_rows;
    std::vector<ClockTicksInterval> dirty_windows;
    if (cache.values.size() != n_rows) {
        cache.values.assign(n_rows, quiet_NaN);
        cache.cached_row_versions.assign(n_rows, 0U);
    }
    for (std::size_t r = 0; r < n_rows; ++r) {
        if (live_row_versions[r] == 0U) {
            cache.values[r] = quiet_NaN;
            continue;
        }
        if (!spikes_changed && live_row_versions[r] == cache.cached_row_versions[r]) {
            continue; // Trial e_r unchanged & spikes unchanged -> keep cached float!
        }
        if (auto const iv = trials->getIntervalByEntityId((*rows.entity_ids)[r])) {
            dirty_rows.push_back(r);
            dirty_windows.push_back(window_prefix.executeSingle(*iv));
        } else {
            cache.values[r] = quiet_NaN;
        }
    }

    // Gather ONLY dirty_windows in exact physical ClockTicks & row order (no DigitalIntervalSeries re-sorting!):
    // E.g. for Col 2 on initial build: dirty_windows = [{89'700, 90'300}, {39'700, 40'300}]
    if (!dirty_windows.empty()) {
        auto const gathered = GatherResult<DigitalEventSeries>::createFromClockTicksWindows(
                spikes, dirty_windows);
        for (std::size_t k = 0; k < dirty_rows.size(); ++k) {
            cache.values[dirty_rows[k]] = evaluatePostSliceAndReduce(gathered[k], post_slice_pipeline);
        }
    }

    cache.cached_row_container_vid = live_trials_vid;
    cache.cached_target_vid = live_spikes_vid;
    cache.cached_row_versions = std::move(live_row_versions);
    return cache.values;
}
```

#### 4. What Scenario 2 Reveals Needs to Be Implemented
* **Already exists in `src/`:**
  * `DigitalIntervalSeries::getIntervalByEntityId(EntityId)` ($O(1)$ via `LazyEntityIdIndex` returning physical `ClockTicksInterval`) and `DigitalIntervalSeries::view()`.
  * `DigitalEventSeries::createView(source, ClockTicks start, ClockTicks end)` ($O(\log M)$ physical `ClockTicks` binary search on `"ephys"`).
  * `RangeReductionRegistry` `"EventCount"` (`EventRangeReductions.hpp`) and `EntitySlot::edit_version` bumps on in-place interval edits (`Digital_Interval_Series.cpp`).
* **New / updated plumbing required:**
  1. **Row-order-preserving `GatherResult<T>::createFromClockTicksWindows(source, span<ClockTicksInterval const>)`:** Mandatory so `End`-anchored windows on overlapping trials (`[{89'700, 90'300}, {39'700, 40'300}]`) are never re-sorted by `.start` and `±300` sub-frame `ClockTicks` offsets are never quantized onto `"camera"`'s `30 Hz` grid.
  2. **Pure `ClockTicks` element geometry steps (`IntervalToTick`, `TickToInterval`, `ShiftTick`):** Execute 1-to-1 on `ClockTicksInterval` / `ClockTicks` without intermediate `DigitalEventSeries` (which deduplicates equal anchor ticks!) or `DigitalIntervalSeries` (which re-sorts rows!).
  3. **Prefix/Suffix split at `FilterInInterval` + multi-source observer subscription:** Split the column pipeline at `FilterInInterval("spikes")` into geometry prefix (`ClockTicksInterval -> ClockTicksInterval`) + sub-`DataObject` suffix (`DigitalEventSeries -> float`), and subscribe `TensorColumnInvalidation` to **both** `rows.row_container_vid.id` (`"trials"`) and `target_source_id` (`"spikes"`).
  4. **Forward query-offset `CouplingStencil` envelope:** `IntervalToTick(End, offset = +30'000)` + `TickToInterval(pre = 300, post = 300)` dilates `IntervalWindowCoupling` by `past_extent = 300` (Col 1) and **`future_extent = 30'300`** (Col 3: `+offset + post`).

---

### Scenario 3: Comparing Trial Spike Counts & PSTH Rows Across `EntityGroup`s / `ConditionFactor`s

Because Scenario 2's tensor carries **`RowDescriptor::EntityId`** (`[e_201, e_202, ...]`), comparing those spike-count (or multi-bin PSTH) columns across experimental conditions (`"Lick_Left"` vs. `"Lick_Right"`, or `"Rewarded"` vs. `"Unrewarded"`) works in **two complementary ways** without ever re-slicing `"spikes"`:

#### 1. Zero-Rebuild Consumer Partitioning (Downstream Plots, `CollapseTrialTensor`, & `MLCore`)
Any consumer holding the `TensorData` and `EntityGroupManager` partitions rows directly by foreign-key `EntityId` ($O(N)$ hash lookup, `0` tensor rebuilds when trials are interactively re-grouped):

```cpp
// Compare Column c ("spikes_start_pm300") across mutually exclusive ConditionFactor levels
// (e.g. factor "TrialChoice" -> level_0 = "Lick_Left", level_1 = "Lick_Right"):
std::span<EntityId const> const row_ids = tensor.rows().entityIds();
std::span<float const> const col_vals = tensor.getColumn("spikes_start_pm300");

for (std::size_t r = 0; r < row_ids.size(); ++r) {
    if (auto const level_gid = groups.getEntityFactorLevel(trial_choice_factor_id, row_ids[r])) {
        summary_by_level[*level_gid].accumulate(col_vals[r]);
    }
}
```
*(This is the exact mechanism already used by `MLCore` `LabelSourceEntityGroups` and `ScatterPlotWidget` point coloring/joining, and generalizes `CollapseTrialTensor` to emit per-condition PSTH curves from a single `[N_trials, T_bins]` trial matrix.)*

#### 2. In-Table Group / Condition Indicator Columns (For Design Matrices, GLMs, & Parquet Export)
Because Step 0 of every column pipeline receives the row's `EntityId` (and `ComputeContext` carries `EntityGroupManager const * entity_groups`), group ownership can also be materialized as an ordinary lazy column alongside the 3 spike-count columns:

```json
{
  "name": "is_rewarded",
  "pipeline": {
    "steps": [
      { "step_id": "grp", "transform_name": "InEntityGroup", "parameters": { "group_id": 7 } }
    ]
  }
},
{
  "name": "choice_condition",
  "pipeline": {
    "steps": [
      { "step_id": "fac", "transform_name": "ConditionFactorLevel", "parameters": { "factor_id": 2 } }
    ]
  }
}
```

- **Independent Cache & Provenance Invalidation:**
  - `EntityGroupManager` already tracks `groupEditVersion(group_id)` / `factorEditVersion(factor_id)` and exposes `getGroupObservers()` (`ObserverData &`), and `ProvenanceDag` already defines `OpInputKind::ConditionFactor`.
  - `"is_rewarded"` caches against `groupEditVersion(GroupId{7})` and subscribes only to `getGroupObservers()`: reassigning trials between groups recomputes `"is_rewarded"` in microseconds while `"spikes_start_pm300"`, `"spikes_end_pm300"`, and `"spikes_post_end_30k_pm300"` remain **100% cached (`0` spike binary searches)**.

---

### Scenario 4: Multi-Column `TensorData` Column Blocks (`1` `ColumnSpec` = `200` PSTH Bins) & Complete 12-Tutorial Uncertainty Coverage

When a `ColumnSpec` pipeline terminates in a `TensorData`-producing block transform (`EventHistogramTensor`, `AnalogGridTensor`, `PointXYTensor`, `CountAndExposureTensor`), **one `ColumnSpec` generates $K$ columns (`[N_rows, K]`) plus `AxisDescriptor::scale` (`UniformAxisScale`) in a single pass**—eliminating 200-column JSON repetition, `SufficiencyBundlePreset`, and `TensorDesignSpec::column_axis_scale`:

```json
{
  "tensor_key": "peri_stim_psth_matrix",
  "row_source": { "kind": "entity_container", "data_key": "stim_onsets" },
  "columns": [
    {
      "name": "psth_bin",
      "pipeline": {
        "steps": [
          { "step_id": "win",   "transform_name": "TickToInterval",       "parameters": { "pre": 6000, "post": 6000 } },
          { "step_id": "slice", "transform_name": "FilterInInterval",     "parameters": { "source_key": "spikes", "half_open": true } },
          { "step_id": "hist",  "transform_name": "EventHistogramTensor", "parameters": { "num_bins": 200, "ticks_per_second": 30000.0, "time_unit": "ms" } }
        ]
      }
    }
  ]
}
```
- **Output of `BuildTensorDesign`:** `[N_trials, 200]` `TensorData` with **`RowDescriptor::EntityId`** (`stim_onsets` IDs, or `Ordinal(N^(k))` on unbound shadow draws) on Axis 0 and `UniformAxisScale{-199.0, 2.0, "ms"}` on Axis 1.
- **Output after `TransformsV2::CollapseTrialTensor`:** `[200, 1]` `TensorData` promoting Axis 1's `UniformAxisScale` onto Axis 0 with **`RowDescriptor::Ordinal(200)`**.

#### Complete 12-Tutorial Uncertainty Scorecard ([`uncertainty_and_diagnostics_roadmap.md`](../architecture/uncertainty_and_diagnostics_roadmap.md))

| Tutorial | Row DAG (`Root -> row_pipeline`) | `RowDescriptor` | `ColumnSpec`s (`# specs` $\to$ shape) | Downstream Unary `TransformsV2` (`RowDescriptor`) |
| :--- | :--- | :--- | :--- | :--- |
| **1. L1 3-Keypoint Angle** | `ClockGrid("camera")` | `TimeFrameIndex` | `3` specs (`PointXYTensor` $\times 3$) $\to$ `[N, 6]` | `TensorThreePointAngle` `[N, 1]` (`TimeFrameIndex`) |
| **2. L1.7 Sobol Sensitivity** *(G9)* | `EntityContainer("cues")` | `EntityId` | `1` spec (`EventHistogramTensor`) $\to$ `[N_tr, 200]` | `CollapseTrialTensor` `[200, 1]` (`Ordinal` + `AxisScale`) |
| **3. L2 Photometry Collapse** *(G7)* | `EntityContainer("cues")` *(on `RobustZ` `dff`)* | `EntityId` | `1` spec (`AnalogGridTensor`) $\to$ `[N_tr, 300]` | `CollapseTrialTensor` `[300, 1]` (`Ordinal` + `AxisScale`) |
| **4. L2 Upstream Surrogates** *(G2)* | `EntityContainer("bouts") -> SubdivideDigitalIntervals` | `Ordinal` | `2` specs (`filt_x`, `filt_y`) $\to$ `[N, 2]` | `SummarizeTensorEstimand(Corr)` `[1, 1]` (`Ordinal`) |
| **5. L3 PSTH Bleed & Bias** *(G6)* | `EntityContainer("stim_onsets")` | `EntityId` | `1` spec (`EventHistogramTensor`) $\to$ `[N_tr, 200]` | `CollapseTrialTensor -> SmoothTensorAxis` `[200, 1]` (`Ordinal`) |
| **6. L3 Nonlinear `arccos` Bias** | `ClockGrid("camera")` | `TimeFrameIndex` | `3` specs (`PointXYTensor` $\times 3$) $\to$ `[N, 6]` | `TensorThreePointAngle` `[N, 1]` (`TimeFrameIndex`) |
| **7. L4 Shot Noise `< LLOQ`** *(G5)* | `ClockGrid("bins_20ms")` | `TimeFrameIndex` | `2` specs (`CountAndExposureTensor`, `kin`) $\to$ `[N, 3]` | `SummarizeTensorEstimand(ExcessVarCorr)` `[1, 2]` (`Ordinal`) |
| **8. L4 Timing & Classifier Noise** | `EntityContainer("Predicted:Contact")` | `EntityId` / `Ordinal(N^k)` | `1` spec (`EventHistogramTensor`) $\to$ `[N^k, 200]` | `CollapseTrialTensor` `[200, 1]` (`Ordinal` + `AxisScale`) |
| **9. L4 State-Boundary Leakage** *(G1)* | `EntityContainer("Contact") -> AdjustDigitalIntervals -> SubdivideDigitalIntervals` | `Ordinal(N^k)` | `2` specs (`curvature`, `spike_presence`) $\to$ `[N^k, 2]` | `SummarizeTensorEstimand(BinaryLogitSlope)` `[1, 2]` (`Ordinal`) |
| **10. L5 Double-Averaging** *(G3)* | `EntityContainer("trials")` | `EntityId` | `2` specs (`MeanPointXYTensor`, `CountAndExposureTensor`) $\to$ `[N, 4]` | `Bin2DSpatialGrid [36, 4]` $\to$ `TrialCVSummary [1, P]` (`Ordinal`) |
| **11. L5 Condition Stereotypy** *(G4)* | `EntityContainer("trials")` | `EntityId` | `2` specs (`AnalogGridTensor` `[25]`, `EventHistogramTensor` `[25]`) $\to$ `[N_tr, 50]` | `ResidualizeTensorByCondition -> BlockCorr` `[1, 1]` (`Ordinal`) |
| **12. L5 400-Unit Deconvolution** *(G8)* | `EntityGroup(cohort_400_units)` *(all 400 `OpInputEdge`s)* | `EntityId` | `1` spec (`TrialEvokedRateContrast`) $\to$ `[400, 1]` | `PropagateUncertainty [400, 5]` $\to$ `EmpiricalBayesShrinkage [400, 4]` (`EntityId`) |

---

## 5. Resolved Design Decisions

1. **`RowDescriptor::EntityId` Whenever a Row Has an `EntityId` (Confirmed):** Emit `RowDescriptor::EntityId` for every bound discrete container (`DigitalIntervalSeries`, `DigitalEventSeries`, `MaskData`, `LineData`, `PointData`) and `EntityGroup` whose Row DAG preserves 1-to-1 entity identity (identity or `BitmaskSurvivor1To1` filtering). Rows omit `EntityId` **only** when no `EntityId` exists: `RowSourceKind::ClockGrid` sample axes (`RowDescriptor::TimeFrameIndex`) and ephemeral sub-items synthesized inside `row_pipeline` (e.g., `SubdivideDigitalIntervals`) or unbound shadow draws (`RowDescriptor::Ordinal`).
2. **Clean v2 JSON Schema Cut — Zero Legacy Translation Shim (Confirmed):** Make a clean break directly to `TensorDesignSpec` v2 (`RowSourceSpec` + `ColumnSpec`), updating unit tests and built-in presets straight to v2 and deleting v1's `pipeline_json` / `row_pipeline_json` / `pipeline_value_bindings` / `interval_property` / `"derived_from_source"` parser paths without a legacy shim.
3. **Nested JSON `PipelineDescriptor` Objects (`"pipeline"` & `"row_pipeline"`) (Confirmed):** Represent `ColumnSpec::pipeline` and optional `RowSourceSpec::row_pipeline` directly as nested `PipelineDescriptor` JSON objects via `reflect-cpp` rather than double-escaped JSON strings—matching `RunTransformsV2PipelineParams::inline_pipeline` and enabling `Commands` `--var` / `${variable}` typed parameter substitution inside transform steps.

---

## 6. Phased Execution Checklist & Verification Gates

### Phase 1: `Entity` Batch Version Reader, `GatherResult` Row-Order Windows, & `TransformsV2` Slice Steps
- [x] **Batch `EntitySlot::edit_version` Reader & In-Place Element Version Audit (`src/Entity/`, `src/DataObjects/`):** Implement single-lock `EntityRegistry::resolveBatchEditVersions(span<EntityId const>, span<uint32_t>, EntityId expected_owner = EntityId{0}) const` (`0` for tombstoned/unknown/transferred-away IDs) and verify every in-place discrete-element mutator across `RaggedTimeSeries` and `Digital*` bumps `EntitySlot::edit_version` when preserving an `EntityId` (fixed missing element `bumpVersions` in `LineData`/`PointData`/`MaskData::changeImageSize`, `RaggedTimeSeries::mergeOverwriteTo` cross-time `EntityId` overwrites, and physical-timestamp-shifting `moveByEntityIds*` transfers).
- [ ] **Row-Order-Preserving `ClockTicks` Gather, Slice Steps, & Multi-Column Block Builders (`src/GatherResult/`, `src/TransformsV2/`):** Add `GatherResult<T>::createFromClockTicksWindows(source, span<ClockTicksInterval const>)`; add `IPayloadProvider const *`, `EntityRegistry const *`, and `EntityGroupManager const *` to `ComputeContext`; and register `EntityToTick`, `IntervalToTick`, `TickToInterval`, `IntervalMetric`, `ShiftTick`, `InEntityGroup`, `ConditionFactorLevel`, `SubdivideDigitalIntervals`, `FilterInInterval` (with `half_open`), `FilterAroundTick`, `SampleAtTick` (`PointwiseCoupling` when `offset == 0`), `EventHistogramTensor`, `AnalogGridTensor`, `CountAndExposureTensor`, `PointXYTensor`, and `TrialEvokedRateContrast` with `TransformCouplingCatalog` stencils.
- [ ] **Unlock All 7 Viewable Containers & `RowInputDescriptor` `TypeChainResolver`:** Include `Mask_Data.hpp`, `Line_Data.hpp`, and `Point_Data.hpp` in `GatherPipelineExecutor.cpp` and constrain slice dispatch on `Neuralyzer::Concepts::ClockTicksViewableContainer<T>`; implement `resolveRowPipelineTypeChain(RowInputDescriptor, ...)` and `rowPipelineProducesColumnBlock` (`-> float` or `-> TensorData [N, K]`) in `TypeChainResolver.{hpp,cpp}` over non-throwing `TypeIndexMapper::try*` (mapping `DigitalIntervalSeries` rows to pure `typeid(ClockTicksInterval)`).
- [ ] **Gate 1:** Add Catch2 unit tests verifying `resolveBatchEditVersions`, `createFromClockTicksWindows` on out-of-order `End`-anchored windows, `TypeChainResolver` on `RowInputDescriptor` (`float` and `TensorData` block outputs), pure element rows (`Mask2D -> MaskArea`), `FilterInInterval` (`half_open = true`) over `MaskData -> MaskArea -> MaxValue`, and 200-bin `EventHistogramTensor` (`UniformAxisScale`). Run `arch-reviewer`, `clang-format`, `run-clang-tidy`, and `ctest -R "Entity|GatherResult|TransformsV2"`.

### Phase 2: `TensorDesign` v2 Core (`RowSourceSpec` Row DAG, Multi-Column `CompiledTensorDesignPlan`, Versioned Row Cache, & Clean Deletions)
- [ ] **Implement `TensorDesignSpec` v2 & `CompiledTensorDesignPlan` (`src/TensorDesign/`):** Implement `RowSourceSpec` (`EntityContainer` constrained via `EntityTrackedContainer<T>` + `EntityIdElement`, `EntityGroup` including `ContainerCohort`, `ClockGrid`) + optional table-wide `row_pipeline` emitting `RowDescriptor::EntityId`, `TimeFrameIndex`, or `Ordinal`; support both scalar (`-> float`) and multi-column (`-> TensorData [N, K]` with `AxisScale`) `ColumnSpec` pipelines with horizontal Axis-1 block concatenation; implement Level-1 container `VersionedEntityId` + Level-2 per-row `edit_version` dirty-row caching and `rebuildLazy` incremental recipe rebuilds; wire `TensorColumnInvalidation` (including `EntityGroupManager::getGroupObservers()`); and emit exact `"TensorDesign"` `OpNode`s (`mapping_input_slot = 0U`, all $M$ member `OpInputEdge`s on `ContainerCohort`, `max`-envelope `CouplingStencil`).
- [ ] **Unify `Diagnostics::CompiledShadowDag` & Delete Legacy v1 Plumbing:** Route `CompiledShadowDag.cpp` through `CompiledTensorDesignPlan::compileFromOpNode` + `evaluateMaterialized` (deleting its ~270-line duplicate evaluator); lower built-in presets (`whisker_contact_feature_table`, `point_xy`, `multi_point_xy`, `trial_relative_event_count`) to pure `ColumnSpec` expansions; register `"BuildTensorDesign"` via `commands::registerCommandSubPayloadValidator`; and delete `RowGatherGeometry.{hpp,cpp}`, `pipeline_value_bindings`, `row_pipeline_json`, `interval_property`, `IRowModifier`, and `JsonRowModifier.{hpp,cpp}`.
- [ ] **Gate 2:** Verify live row-source mutation/deletion immunity, `RenameData` + Mode-2 `InPlaceRevision` invalidation across slice sources, `resolveElementToRoots` on `ClockGrid` + sparse `PointData` (`0` out-of-bounds indices), `EntityGroup` element & `ContainerCohort` tables, and `CompiledShadowDag` / `PropagateUncertainty` replay over `whisker_contact_feature_table`. Run `arch-reviewer`, `run-clang-tidy`, and `ctest -R "TensorDesign|TransformsV2|Diagnostics|Entity"`.

### Phase 3: `TensorDesigner` UI Simplification (`Tier 3`)
- [ ] **Update `TensorDesigner` & `ColumnConfigDialog` (`src/WhiskerToolbox/DataInspector_Widget/TensorData/`):** Replace the 5-mode row combo with `EntityContainer` / `EntityGroup` / `ClockGrid`, remove the separate row-modifier & value-binding widgets, drive column step selection from `resolveRowPipelineTypeChain(plan_row_item_type, ...)`, and replace legacy `convert_data_type_to_string` calls with `dataTypeClassName` (for `TransformsV2Widget` envelopes) and `dataTypeDisplayName` (for UI labels).
- [ ] **Gate 3:** Update `ColumnConfigDialog.test.cpp` / `TensorDesigner` widget tests; verify `arch-reviewer`, `run-clang-tidy`, and `ctest -R "TensorDesigner|ColumnConfigDialog|DataInspector"`.

### Phase 4: Shared Stochastic Fixtures & Dual-Engine Fuzzing (`Google FuzzTest` + `ShadowOracle` v2)
- [ ] **Shared `TensorDesignFuzzFixtures` & `fuzz_tensor_design_registry` (`tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`):** Implement multi-clock workspace synthesis (`primary_clock_mode`, `secondary_clock_mode`, derived/linear/stub clocks), `RowSourceSpec × ColumnSpec` synthesis across all 5 discrete `EntityKind`s + `EntityGroup` + `ClockGrid` (plus controlled negative `TypeChainResolver` mismatches), `verifyDesignedTensorInvariants` (`getColumn`, `materializeFlat`, lazy-vs-eager bitwise parity, post-`RenameData` re-evaluation), `FuzzTypedTensorDesignExecution`, and `FuzzArbitraryTensorDesignJson`.
- [ ] **Enroll `BuildTensorDesign` in `ShadowOracle` v2 (`32 / 32` Commands + `Laws M1 & M2`):** Register `BuildTensorDesign` in `CommandFuzzCatalog.cpp` and `ScratchPipelineSynthesizer.cpp`; implement `verifyTensorDesignMetamorphicLineage` in `MetamorphicLineageVerifier.cpp` (filtering direct `OpInputKind::DataContainer` edges and skipping `OpInputKind::TimeFrameClock` edges) via `OverlayPayloadProvider` + `CompiledTensorDesignPlan::evaluateMaterialized` (`0` `EntityRegistry` allocations); add `TensorDesignFuzzCoverage.test.cpp`; and enroll in `tools/ci/run_nightly_fuzz.py`.
- [ ] **Gate 4 & Sibling Roadmap Sync:** Run `fuzz_tensor_design_registry` (`60 s` local coverage-guided burn), `test_entity_state_machine` (`1,000`-seed `RegistryCommandFuzzer` + `TensorDesignFuzzCoverage`), `python3 tools/ci/run_nightly_fuzz.py --profile smoke`, and `run-clang-tidy`; update `TensorDesignBuilder.qmd`, `TensorColumnBuilders.qmd`, `fuzzing.qmd`, `entity_lineage_v2_roadmap.md`, `shadow_oracle_v2_roadmap.md`, and `uncertainty_and_diagnostics_roadmap.md` (retiring `tensor_design_hardening_and_fuzzing_roadmap.md`).

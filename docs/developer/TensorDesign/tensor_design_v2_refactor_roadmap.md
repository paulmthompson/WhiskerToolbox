# `TensorDesign` v2 Refactor Roadmap: Unified Row Sources & `TransformsV2` Column Pipelines (`[STANDALONE-PREREQ]`)

> **Status:** Active — **Phases 1 & 1.5 (`1.0` & `1a–1k` + Gate 1) Complete** (archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md)); **Phases 2–4 Active** (`[STANDALONE-PREREQ]` superseding [`tensor_design_hardening_and_fuzzing_roadmap.md`](tensor_design_hardening_and_fuzzing_roadmap.md) ahead of [`Entity Phase 6`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) and [`Diagnostics Levels 1.6–5`](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15)).  
> **Core Thesis:** **`DesignSpec::row_source` points strictly to a hosted workspace input (`DataContainer`, `TimeFrame`, or `EntityGroup`); every `ColumnSpec` is ONE type-checked `TransformsV2` `TransformPipeline` (`RowInputDescriptor -> ... -> float | TensorData [N, K]`); and `CompiledTensorDesignPlan` deterministically derives the output `TensorData`'s Axis-0 metadata (`tensor.rowType()` $\in$ `{ EntityId, TimeFrameIndex, Ordinal }`).**  
> **Completed Diary & Shipped Phase 1 / 1.5 Signatures:** [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md)  
> **Related Docs:** [`TensorDesignBuilder` (`TensorDesignBuilder.qmd`)](TensorDesignBuilder.qmd) · [`CompiledTensorDesignPlan` (`CompiledTensorDesignPlan.qmd`)](CompiledTensorDesignPlan.qmd) · [`TensorColumnInvalidation` (`../transforms_v2/TensorColumnInvalidation.qmd`)](../transforms_v2/TensorColumnInvalidation.qmd) · [Entity & Lineage v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md) · [Uncertainty & Diagnostics Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Workspace JSON Config Loading Roadmap (`../DataManager/IO/json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md)

---

## 1. Motivation & 3-Stage Dataflow (`Input Spec` $\to$ `Pipeline Step-0` $\to$ `Output TensorData`)

`TensorDesign` v1 predated `EntityRegistry`, `TensorData`'s `RowType::EntityId`, `ProvenanceDag` (`OpNode`), physical `ClockTicks` container queries, and `OverlayPayloadProvider`. As a result, v1 conflated input selection with output row types across five `RowType`s (`Interval`, `Timestamp`, `DerivedFromSource`, `TimeFrame`, and an unimplemented `Ordinal` stub), accumulated three nested string-encoded mini-DAGs per column (`pipeline_json`, `row_pipeline_json`, `pipeline_value_bindings[].source_pipeline_json`, plus `interval_property`), maintained a parallel UI composition type system (`IRowModifier`, `EffectiveRowType`, `AggregatorCompositionRules`), and duplicated ~270 lines of `TensorDesign` evaluation inside [`CompiledShadowDag.cpp`](../../../src/Diagnostics/ShadowDag/CompiledShadowDag.cpp).

### Clean Separation of Input Source vs. Pipeline Step-0 Input vs. Output `TensorData::rows()`

`TensorDesign` v2 separates **where rows come from in the workspace** (the *input* recipe in `TensorDesignSpec.hpp`) from **what Step 0 of each column pipeline receives** (`RowInputDescriptor` in `TypeChainResolver.hpp`) and **what Axis-0 metadata is stored on the built output `TensorData`** (`tensor.rows()` / `tensor.rowType()`, defined by Tier-1 [`RowDescriptor.hpp`](../../../src/DataObjects/Tensors/RowDescriptor.hpp)):

1. **Stage 1 — Input Row Source (`TensorDesignSpec::row_source`, Tier 2 `TensorDesignSpec.hpp`):**
   Names *strictly which hosted workspace registry handle seeds the table*, mapping **1-to-1** to a single lookup key on `RowSourceSpec` (`0` anonymous table-wide `row_pipeline` containers; any `Entity -> (new) Entity` row-container transformation runs as an upstream `TransformsV2` `OpNode` in `DataManager` so minted `EntityId`s always belong to a real owning container):
   - **`RowSourceKind::DataContainer` (`data_key`):** Any supported `DataObject` in `DataManager` (`DigitalIntervalSeries`, `DigitalEventSeries`, `LineData`, `MaskData`, `PointData`, `AnalogTimeSeries`, or 2D `TensorData`).
   - **`RowSourceKind::TimeFrame` (`time_key`):** All `0..N-1` frames of a registered `TimeFrame` clock in `DataManager`.
   - **`RowSourceKind::EntityGroup` (`group_id`):** A homogeneous `EntityGroup` in `EntityGroupManager` (either a `GroupRole::ContainerCohort` population where `1 container = 1 row`, such as 400 sorted spike units, or a homogeneous discrete element group).
2. **Stage 2 — Column Pipeline Step-0 Input (`Transforms::V2::RowInputDescriptor`, Tier 2 `TypeChainResolver.hpp`):**
   Running Stage 1 yields $N$ row items with a concrete Step-0 value type (`ClockTicksInterval`, `ClockTicks`, `Line2D`, `Mask2D`, `Point2D<float>`, `TensorData`, or a cohort container type) plus an optional `EntityKind`. Every `ColumnSpec::pipeline` is a **single `PipelineDescriptor`** statically validated from that `RowInputDescriptor` to terminal **`float` (`[N, 1]`)** or **2D `TensorData` (`[N, K]`)** via `rowPipelineProducesColumnBlock`.
3. **Stage 3 — Output `TensorData` Row-Axis Metadata (`tensor.rows()` / `tensor.rowType()`, Tier 1 `RowDescriptor.hpp`):**
   The caller never specifies an output row type in `TensorDesignSpec`; `CompiledTensorDesignPlan` deterministically constructs the output `TensorData`'s `RowDescriptor`:
   - **`RowType::EntityId` (`RowDescriptor::fromEntityIds`):** Emitted whenever rows carry live `EntityId`s owned by a hosted container in `DataManager` (`DataContainer` on a bound discrete container or `EntityId`-row `TensorData`, or `EntityGroup`). Retains `EntityId`s (`8 B/row`) + parallel SoA `edit_version`s (`4 B/row`) for dirty-row caching, `EntityGroup` / `ConditionFactor` comparisons, `MLCore` (`filterRows`), `ScatterPlotWidget`, and Parquet export, while multi-hop `ProvenanceDag` `OpNode`s trace lineage back to upstream root entities.
   - **`RowType::TimeFrameIndex` (`RowDescriptor::fromTimeIndices`):** Emitted when rows represent sample indices on a clock (`RowSourceKind::TimeFrame` via `16 B` `DenseTimeIndexStorage`, or `RowSourceKind::DataContainer` pointing to an `AnalogTimeSeries` or time-indexed `TensorData`), avoiding `20 MB` `TimeEntity` allocations on million-sample signal matrices feeding `TensorCAR`, `TensorWhitening`, `TensorCentralDifference`, and `TensorToAnalog`.
   - **`RowType::Ordinal` (`RowDescriptor::ordinal(N, scale)`):** First-class coordinate-free or physical-scale row axis emitted automatically whenever output rows carry neither hosted `EntityId`s nor clock sample indices—such as collapsed PSTHs (`CollapseTrialTensor` `[T_bins, 1]`), lag curves (`Autocorrelation` `[L_lags, 1]`), summary estimands (`[1, P]`), imported `.npy`/`.csv` ordinal `TensorData`, or unbound generative `OverlayPayloadProvider` shadow draws (`EntityId == 0`).

| **Stage 1: Input `RowSourceSpec` (`TensorDesignSpec`)** | Active Field | **Stage 2: Pipeline Step-0 Input (`RowInputDescriptor`)** | **Stage 3: Output `TensorData::rows()` (`tensor.rowType()`)** |
| :--- | :---: | :--- | :--- |
| `DataContainer` (hosted discrete container, including upstream `TransformsV2` derived containers such as `EventToInterval`, `MaskToLine`, `PruneOverlappingIntervals`) | `data_key` | `ClockTicksInterval`, `ClockTicks`, `Line2D`, `Mask2D`, or `Point2D<float>` (+ hosted `EntityKind`) | `RowType::EntityId` |
| `DataContainer` (unbound discrete container, e.g. generative `OverlayPayloadProvider` shadow draw with `EntityId == 0`) | `data_key` | Same concrete element type (`entity_kind = nullopt`) | `RowType::Ordinal` |
| `DataContainer` (`TensorData` with `RowType::Ordinal`, e.g. PSTH `[T_bins, 1]` or imported matrix) | `data_key` | `TensorData` (`ContainerEntity`) | `RowType::Ordinal` *(preserves `ordinalScale()`)* |
| `DataContainer` (`AnalogTimeSeries` or time-indexed `TensorData`) | `data_key` | `ClockTicks` (`entity_kind = nullopt`) | `RowType::TimeFrameIndex` *(reuses `TimeIndexStorage`)* |
| `TimeFrame` | `time_key` | `ClockTicks` (`entity_kind = nullopt`) | `RowType::TimeFrameIndex` *(`16 B` `DenseTimeIndexStorage(0..N-1)`)* |
| `EntityGroup` (`ContainerCohort` or homogeneous element group) | `group_id` | Cohort container type (e.g. `DigitalEventSeries`) or element type (+ `EntityKind`) | `RowType::EntityId` |

```mermaid
flowchart LR
    subgraph Stage1["Stage 1: Input Spec (TensorDesignSpec::row_source)"]
        S1["RowSourceKind\n• DataContainer (data_key)\n• TimeFrame (time_key)\n• EntityGroup (group_id)"]
    end

    subgraph Stage2["Stage 2: Column Pipelines (CompiledTensorDesignPlan)"]
        S2["RowInputDescriptor -> ColumnSpec::pipeline\n• Pure Element: 512-elem L1 batch (0 views)\n• Instant Sample: SampleAtTick / same-clock scan\n• Sub-DataObject Slice: memoized GatherResult<X>\n-> float [N, 1] | TensorData [N, K]"]
    end

    subgraph Stage3["Stage 3: Output TensorData (Tier 1)"]
        S3["TensorData [N, sum(K_c)]\n+ derived tensor.rows() (RowDescriptor):\n• RowType::EntityId\n• RowType::TimeFrameIndex\n• RowType::Ordinal"]
    end

    S1 --> S2 --> S3
```

---

## 2. Remaining Architectural Design (Parnas + LLVM + Google)

*(Completed Phase 1 & 1.5 primitives in `Entity`, `GatherResult`, `DataManager`, and `TransformsV2` (`resolveBatchEditVersions`, `createFromClockTicksWindows`, `IntervalToTick`, `TickToInterval`, `IntervalMetric`, `EntityTimestamp`, `SampleAtTick`, `PointCoordinate`, `FirstValue`, `PipelineDescriptor.hpp`, 7-container `GatherPipelineExecutor`, and `RowInputDescriptor` `TypeChainResolver`) are archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md).)*

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

* **Owning Modules & Tiers for Remaining Phases (`2–4`):**
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):**
    * Owns `RowSourceSpec` (`DataContainer`, `TimeFrame`, `EntityGroup`), explicit `ColumnSpec` (`{ name, source_key, window_pipeline, half_open, pipeline }`), `CompiledTensorDesignPlan` (`DataManager` & `OverlayPayloadProvider` public entry points: `compile`, `describeRowSource`, `buildLazy`, `buildLazyReadOnly`, `rebuildLazy`, `materialize`), and `CompiledTensorDesignShadowOp` (`TensorDesignShadowReplay.hpp` for recorded `OpNode` replay), with provenance/row/column/cache internals isolated under `src/TensorDesign/detail/`.
    * Stores **only `EntityId`s (`8 B/row`) + parallel SoA `std::vector<std::uint32_t> row_edit_versions` (`4 B/row`)** on entity-backed row axes (`0` copies of `Line2D` or `ClockTicksInterval` payloads), powering the **3-level exact cache**:
      1. *Level 1 — Container & clock `VersionedEntityId` short-circuit ($O(1)$)*: instant column hit when upstream container/clock revisions match.
      2. *Level 2 — Dirty-row partial recompute ($O(N)$ single-lock version compare via `EntityRegistry::resolveBatchEditVersions`, $O(\Delta N)$ compute)*: tombstoned rows (`version == 0`) write `quiet_NaN`, unchanged rows reuse cached floats, and only version-bumped rows re-evaluate.
      3. *Level 3 — Incremental table rebuild (`rebuildLazy`, $O(\Delta N)$)*: carries over cached floats for all surviving `(EntityId, edit_version)` rows whose external `VersionedEntityId`s match.
    * Supports **both** memoized zero-copy `GatherResult<X>` window views across sibling `ColumnSpec`s (`0` `EntityRegistry` locks/allocations) **and** fast $O(N)$ bulk `ClockTicks` sampling when `source_key` + `pipeline` produces an `AnalogTimeSeries` without `window_pipeline` on a `ClockTicks`-bearing row axis (e.g., `PointCoordinateReduction` across $N = 50{,}000$ frames in the 3-keypoint angle pilot: `PointwiseCoupling{}`, `0` `GatherResult` CoW sub-views) plus row-query-driven `[N, K]` block reductions (`EventHistogramTensor`, `AnalogGridTensor`, `CountAndExposureTensor`, `PointXYTensor` in `Entity Phase 6A`).
    * Subscribes `TensorColumnInvalidation` (`LazyInvalidationRelay`) to each column's external slice/sample `ContainerEntity` IDs plus the distinct owning `ContainerEntity` IDs of the row axis whenever `$row` is dereferenced (**never** `EntityGroupManager::getGroupObservers()`, so interactively re-grouping rows for condition comparisons causes `0` cache flushes).
    * Commits `"TensorDesign"` `OpNode`s (`slot 0` = row source with `mapping_input_slot = 0U`; `slots 1..M` = deduplicated external data containers or `ContainerCohort` member edges; unioned `max`-envelope `CouplingStencil`) and registers `"BuildTensorDesign"` in `commands::registerCommandSubPayloadValidator`.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp`):**
    * Routes `"TensorDesign"` `OpNode` compilation and `OverlayPayloadProvider` replay through `CompiledTensorDesignShadowOp::compile(op, base_payloads)` + `evaluate(overlay)`, deleting its ~270-line duplicate evaluator.
  * **`DataViews` (`Tier 3` — `src/WhiskerToolbox/DataInspector_Widget/TensorData/`):**
    * `TensorDesigner` and `ColumnConfigDialog` select `RowSourceKind` (`DataContainer`, `TimeFrame`, `EntityGroup`) and edit one type-checked `ColumnSpec` driven by `CompiledTensorDesignPlan::describeRowSource` + `resolveRowPipelineTypeChain`, replacing legacy `convert_data_type_to_string` with `dataTypeClassName` / `dataTypeDisplayName`.
  * **Test & Fuzz Harnesses (`Test` — `tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`, `tests/Entity/oracle_v2/`):**
    * `TensorDesignFuzzFixtures` drives both Google `FuzzTest` (`fuzz_tensor_design_registry`) and `ShadowOracle` v2 (`BuildTensorDesign` `32 / 32` commands + `verifyTensorDesignMetamorphicLineage` for `Laws M1 & M2`).
* **Non-Goals / Forbidden Knowledge:**
  * **Zero edits** to `Tier 0` (`ParameterSchema`, `TimeFrame`, `DataTypeEnum`, `DataTypeTraits`) or `TensorData` / `RowDescriptor` (`Tier 1`); **`0 B`** per-element SoA payload or `EntitySlot` size delta.
  * **Zero test/fuzz hooks, flags, or contract structs** in `src/` (Mandatory Stop-Rule #1).
  * `TransformsV2` remains `100%` unaware of `TensorDesign`, `Diagnostics`, and Qt; `TensorDesign` remains `100%` unaware of `Diagnostics`, `JsonPipeline`, and Qt.

---

### 2. Remaining Layering, Build-Graph, & Clean-Deletion Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface Added / Modified | Deleted / Retired Surface | `target_link_libraries` Delta |
| :--- | :---: | :--- | :--- | :--- |
| `Tier 0` & `Tier 1` (`Entity`, `DataObjects`) | `0–1` | `None` | `None` | `None` |
| `TransformsV2` | `Tier 2` | **MODIFY (`2a-1`):** `core/TransformPipeline.hpp` (`executeElementBatch` over `steps[begin..end)`), `extension/gatherResult/GatherPipelineExecutor.hpp` (`executeContainerPipelineToScalar`) | **DELETE (Phase 3b):** `extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider` | `None` |
| `TensorDesign` | `Tier 2` | **NEW:** `CompiledTensorDesignPlan.hpp`, `TensorDesignShadowReplay.hpp` (+ `detail/*`)<br>**MODIFY:** `TensorDesignSpec.hpp` (`RowSourceKind`, `RowSourceSpec`, `ColumnSpec`, `DesignSpec`, `parseDesignSpecJson`, `serializeDesignSpecJson`), `TensorDesignBuilder.{hpp,cpp}`, `DesignPresetRegistry.{hpp,cpp}`, `ColumnRecipePresetRegistry.{hpp,cpp}`, `Presets/BuiltInPresets.{hpp,cpp}`, `register_tensordesign_commands.cpp` (`registerCommandSubPayloadValidator`) | **DELETE (Phase 3b):** `TensorDesign::RowType` (`DerivedFromSource`, `Ordinal`, etc.), `IRowModifier`, `RowModifierRegistry`, `EffectiveRowType`, `AggregatorCompositionRules`, `ColumnOutputKind`, `GatheredOutputType` | `None` (`0` `JsonPipeline` link) |
| `Diagnostics` | `Tier 2` | `None` (`ShadowDag/CompiledShadowDag.cpp` delegates `"TensorDesign"` `OpNode`s to `CompiledTensorDesignShadowOp`) | **DELETE (Phase 2b):** ~270-line private `CompiledTensorDesignNode` / `extractRowAxisFromPayload` / `sampleFloatSeriesAtRowTimes` duplicate engine | `None` |
| `DataViews` (`TensorDesigner`) | `Tier 3` | **MODIFY:** `TensorDesigner.{hpp,cpp}`, `ColumnConfigDialog.{hpp,cpp}` (3-mode `RowSourceKind` selector + single type-checked `ColumnSpec` pipeline editor) | **DELETE (Phase 3a):** `DesignerRowType` 5-mode enum, row-modifier combo/stitcher, `interval_property` group, and `pipeline_value_bindings` dialog plumbing | `None` |
| `fuzz_tensor_design_registry` & `test_entity_state_machine` | `Test` | **NEW:** `tests/shared/stochastic/TensorDesignFuzzFixtures.hpp`, `tests/Entity/oracle_v2/TensorDesignFuzzCoverage.test.cpp`<br>**MODIFY:** `CommandFuzzCatalog.hpp`, `ScratchPipelineSynthesizer.hpp`, `MetamorphicLineageVerifier.hpp` | Retire obsolete static 10-pair `FuzzScalarPresetComposition` stub | `None` |

---

### 3. Literal C++ Header Sketches for Remaining Phases (Google)

```cpp
// MODIFY: src/TransformsV2/core/TransformPipeline.hpp & GatherPipelineExecutor.hpp (Phase 2a-1)
// Keeps ElementRegistry / IParamExecutor / BatchVariant ping-ponging inside TransformsV2 so
// TensorDesign never duplicates executor or RangeReduction dispatch loops.
class TransformPipeline {
public:
    [[nodiscard]] std::expected<BatchVariant, PipelineError> executeElementBatch(
            BatchVariant input,
            ComputeContext const & ctx = {},
            std::size_t begin_step = 0U,
            std::optional<std::size_t> end_step = std::nullopt) const;
};

namespace Neuralyzer::Gather {
[[nodiscard]] std::expected<float, Transforms::V2::PipelineError>
executeContainerPipelineToScalar(
        DataTypeVariant const & source,
        Transforms::V2::TransformPipeline const & pipeline,
        Transforms::V2::ComputeContext const & ctx = {});
} // namespace Neuralyzer::Gather


// MODIFY: src/TensorDesign/TensorDesignSpec.hpp (Phase 2a-2 / 2b-1a)
// Pure INPUT design recipe: selects a hosted workspace row source (1-to-1 with active handle field)
// + per-column TransformPipeline descriptors. Any Entity -> (new) Entity row-container transform
// runs upstream as a hosted TransformsV2 OpNode in DataManager.
// (Output TensorData row-axis metadata `tensor.rows()` / `RowType` in Tier-1 `RowDescriptor.hpp`
// is derived automatically by `CompiledTensorDesignPlan` — never specified here.)
#ifndef TENSOR_DESIGN_SPEC_HPP
#define TENSOR_DESIGN_SPEC_HPP

#include "TransformsV2/io/PipelineDescriptor.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Neuralyzer::TensorDesign {

/// Which workspace registry seeds the table's rows (1-to-1 with the active key field on RowSourceSpec).
enum class RowSourceKind : std::uint8_t {
    None = 0,
    DataContainer = 1, ///< `DataManager` data object via `data_key` (discrete containers, `AnalogTimeSeries`, or 2D `TensorData`)
    TimeFrame = 2,     ///< `DataManager` clock via `time_key` (dense `0..N-1` frames)
    EntityGroup = 3    ///< `EntityGroupManager` group via `group_id` (`ContainerCohort` or homogeneous elements)
};

struct RowSourceSpec {
    RowSourceKind kind = RowSourceKind::None;
    std::string data_key;       ///< Active iff `kind == RowSourceKind::DataContainer`
    std::string time_key;       ///< Active iff `kind == RowSourceKind::TimeFrame`
    std::uint64_t group_id = 0U;///< Active iff `kind == RowSourceKind::EntityGroup` (`GroupId::id`)
};

struct ColumnSpec {
    std::string name;       ///< Column name (for `-> float`) or prefix/block label (for `-> TensorData [N, K]`)
    std::string source_key; ///< Optional external container key sliced via `GatherResult` (empty = direct row pipeline)
    /// Optional pure element pipeline mapping each row (`RowInputDescriptor`) -> `ClockTicksInterval` when `source_key` is set.
    std::optional<Transforms::V2::Examples::PipelineDescriptor> window_pipeline{};
    bool half_open = false; ///< When `true` (and `source_key` is set), slices `[start, end)` half-open `ClockTicks` windows
    /// Pipeline producing `float` | `TensorData [N, K]` (directly on the row when `source_key` is empty, or on each gathered `source_key` slice).
    Transforms::V2::Examples::PipelineDescriptor pipeline{};
};

struct DesignSpec {
    std::string tensor_key;
    std::string output_time_key = "default";
    RowSourceSpec row_source;
    std::vector<ColumnSpec> columns;
};

} // namespace Neuralyzer::TensorDesign

#endif // TENSOR_DESIGN_SPEC_HPP


// NEW: src/TensorDesign/CompiledTensorDesignPlan.hpp & TensorDesignShadowReplay.hpp (Phase 2a)
// Public domain compiler/evaluator speaks strictly in DataManager & OverlayPayloadProvider terms;
// provenance internals live under src/TensorDesign/detail/ and OpNode replay in TensorDesignShadowReplay.hpp.
#ifndef NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP
#define NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

#include "TensorDesign/TensorDesignSpec.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <expected>
#include <memory>
#include <string>
#include <vector>

class DataManager;
class OverlayPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

class CompiledTensorDesignPlan {
public:
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compile(DataManager const & dm, DesignSpec const & spec);

    [[nodiscard]] static std::expected<Transforms::V2::RowInputDescriptor, Transforms::V2::PipelineError>
    describeRowSource(DataManager const & dm, RowSourceSpec const & row_source);

    [[nodiscard]] DesignSpec const & spec() const noexcept;
    [[nodiscard]] Transforms::V2::RowInputDescriptor rowInputDescriptor() const noexcept;
    [[nodiscard]] std::vector<std::string> expandedColumnNames() const;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazy(DataManager & dm) const;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazyReadOnly(DataManager const & dm) const;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    rebuildLazy(DataManager & dm, TensorData const & previous_tensor) const;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    materialize(DataManager const & dm) const;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    materialize(OverlayPayloadProvider const & overlay) const;
};

class CompiledTensorDesignShadowOp {
public:
    [[nodiscard]] static std::expected<CompiledTensorDesignShadowOp, Transforms::V2::PipelineError>
    compile(Entity::Lineage::OpNode const & op, IPayloadProvider const & base_payloads);

    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluate(OverlayPayloadProvider const & overlay) const;
};

} // namespace Neuralyzer::TensorDesign

#endif // NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP


// NEW: tests/shared/stochastic/TensorDesignFuzzFixtures.hpp (Phase 4a-1)
// Reuses StochasticWorkspaceSeeder + PipelineFuzzFixtures / SchemaParamSynthesizer; zero Catch2/FuzzTest coupling.
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP

#include "TensorDesign/TensorDesignSpec.hpp"
#include "stochastic/PipelineFuzzFixtures.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class DataManager;
class TensorData;

namespace Neuralyzer::TestStochastic {

struct FuzzColumnPipelineSpec {
    std::uint8_t geometry_selector = 0;   ///< Direct T_row, EntityTimestamp, IntervalToTick, TickToInterval, IntervalMetric
    std::uint8_t projection_selector = 0; ///< None ($row batch/cohort), source_key window gather, SampleAtTick, bulk AnalogTimeSeries sample, or [N, K] TensorData block
    std::uint8_t target_slot_selector = 0;
    std::int16_t window_pre = 0;
    std::int16_t window_post = 0;
    bool half_open = false;
    bool allow_type_mismatch = false;     ///< Controlled negative fuzzing of TypeChainResolver rejections
    std::vector<FuzzStepSpec> post_slice_steps;
    std::uint16_t reduction_selector = 0;
};

struct FuzzTensorDesignWorkspaceSpec {
    std::uint64_t rng_seed = 1ULL;
    std::uint8_t extra_clock_mode = 0;    ///< Optional 0-frame stub / derived clock atop seedAllWorkspaceFamilies()
    std::uint8_t upstream_hop_mode = 0;   ///< Optional 1-hop hosted TransformsV2 derived container (EventToInterval, MaskToLine, PruneOverlappingIntervals)
};

struct FuzzTensorDesignInput {
    std::uint8_t row_kind_selector = 0;   ///< DataContainer (5 discrete + AnalogTimeSeries + 2D TensorData + 1-hop derived), TimeFrame, EntityGroup (ElementGroup + ContainerCohort), + negative None
    std::uint8_t row_source_selector = 0;
    bool explicit_output_time_key = false;
    std::vector<FuzzColumnPipelineSpec> columns;
};

void populateFuzzTensorDesignWorkspace(DataManager & dm, FuzzTensorDesignWorkspaceSpec const & ws_spec);
[[nodiscard]] TensorDesign::DesignSpec decodeFuzzTensorDesignSpec(DataManager & dm, FuzzTensorDesignInput const & input);
[[nodiscard]] std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>> collectTensorDesignJsonSeeds();
[[nodiscard]] std::optional<std::string> verifyDesignedTensorInvariants(
        DataManager & dm,
        TensorDesign::DesignSpec const & spec,
        TensorData & lazy_tensor);

} // namespace Neuralyzer::TestStochastic

#endif // NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP


// MODIFY: tests/Entity/oracle_v2/MetamorphicLineageVerifier.hpp (Phase 4a-2 — shared by FuzzTest 4a-3 & ShadowOracle 4b)
// Reuses MetamorphicLineageVerifier's 7-container non-ancestor perturber + OverlayPayloadProvider + CompiledTensorDesignShadowOp
// (`0` EntityRegistry allocations) so Google FuzzTest and ShadowOracle v2 share one multi-hop cell-lineage oracle.
namespace Neuralyzer::Entity::OracleV2 {

[[nodiscard]] MetamorphicVerificationReport verifyTensorDesignMetamorphicLineage(
        DataManager const & dm,
        EntityId tensor_container_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_rows = 12U);

} // namespace Neuralyzer::Entity::OracleV2
```

---

### 4. Key Design Decisions & Alternatives Considered

1. **Pure Input `RowSourceKind` vs. Hosted Output Identity (`RowDescriptor`) vs. Multi-Hop Provenance Lineage (`OpNode`):** `RowSourceKind` (`DataContainer`, `TimeFrame`, `EntityGroup`) describes **only** which hosted workspace registry seeds the rows, never smuggling output row-axis metadata into the input enum and never creating anonymous intermediate `row_pipeline` containers whose elements lack an owning `DataManager` container. Output tensors strictly separate **(a) Output Axis Identity**—whenever rows carry `RowType::EntityId`, those `EntityId`s belong to a real hosted container in `DataManager` (while `RowType::TimeFrameIndex` indexes a clock and `RowType::Ordinal` + optional `AxisScale` represents coordinate-free or physical-bin axes such as PSTHs, lag curves, summary estimands, and unbound generative shadow draws)—from **(b) Provenance Lineage** (multi-hop `OpNode` `MappingDescriptor` + `CouplingStencil`, which traces each row/cell back through upstream `TransformsV2` nodes to its root entities and causal time windows).
2. **Ephemeral Trial-Slice Views & Bulk Timestamp Sampling vs. Persistent `ContainerCohort` Rows:** Persistent containers in an `EntityGroup` (`ContainerCohort`) use their existing `ContainerEntity` `EntityId`s as rows, whereas ephemeral per-trial sub-container views sliced via `ColumnSpec::source_key` + `window_pipeline` remain unbound (`EntityId{0}`), zero-copy `GatherResult<X>` views (`0` `EntityRegistry` locks across $K = 1{,}000$ shadow draws). When `source_key` is set *without* `window_pipeline` on a `ClockTicks`-bearing row axis and `pipeline` outputs an `AnalogTimeSeries` (e.g., `PointCoordinateReduction`), `CompiledColumn` samples the resulting `AnalogTimeSeries` across all $N$ row `ClockTicks` in one $O(N)$ pass (`PointwiseCoupling{}`, `0` `GatherResult` views); similarly, `Entity Phase 6A` multi-column `[N, K]` peri-event/keypoint block steps (`EventHistogramTensor`, `AnalogGridTensor`, `CountAndExposureTensor`, `PointXYTensor`) operate as row-query-driven block reductions `(target_container, row_ticks_or_windows, params) -> TensorData [N, K]` rather than unary container transforms that cannot see the row axis.
3. **Owner-Container Observer Wiring (Not `EntityGroupManager::getGroupObservers()`):** A built `TensorData`'s row axis is snapshotted at build time (`num_rows = N`), so interactively re-grouping rows for condition comparisons must **not** flush lazy column caches. Columns on `EntityGroup` tables subscribe `TensorColumnInvalidation` to the distinct owning `ContainerEntity` IDs of the snapshotted row entities (when `$row` is dereferenced) plus any external `source_key` / `SampleAtTick` target `ContainerEntity` IDs.
4. **Clean v2 JSON Schema Cut & Nested `PipelineDescriptor` Objects:** `ColumnSpec::pipeline` and optional `ColumnSpec::window_pipeline` serialize directly as nested `PipelineDescriptor` JSON objects via `reflect-cpp` (supporting `Commands` `--var` substitution), with zero legacy v1 JSON translation shim once v1 plumbing is deleted in Phase 3b.

### 5. Cross-Cutting Architectural Hard Edges (`Edges A–I`)

All nine cross-cutting design edges surfaced during the cross-roadmap and code-level audit are tracked below (`Edges A–I` all resolved):

1. **Resolved Edge A — `Ordinal`-Only `AxisScale` Identity & Forwarding (`Entity Phase 6A`):**
   - `AxisScale` applies exclusively to ordinal axes: `RowDescriptor::ordinal(count, std::optional<AxisScale>)` owns Axis-0 scale (`dimensions().axis(0).scale` is populated iff `rows().type() == RowType::Ordinal`, and `RowDescriptor::operator==` compares `ordinalScale()` so mismatched ordinal grids cannot silently zip). Single-block `[N, K]` columns preserve Axis-1 `AxisDescriptor` (`name` + `AxisScale`) via zero-copy `TensorData::withRowDescriptor(...)` and compile-time block metadata (`scale = std::nullopt` when horizontally concatenating multiple `ColumnSpec`s), and external `TensorData` `source_key` blocks validate full `RowDescriptor` compatibility.
2. **Resolved Edge B — Hosted `RowType::EntityId` Identity vs. Multi-Hop `OpNode` Lineage (`Sub-Step 2b-1a` Shipped + `Phase 4` Cell-Lineage Fuzzer):**
   - Because `EntityRegistry`'s 12-byte `EntitySlot` stores `{owner_or_meta_idx, edit_version, kind}` while the owning container in `DataManager` holds all element geometry and timestamps, an anonymous `RowSourceSpec::row_pipeline` container cannot mint valid `EntityId`s (which would immediately dangle) and cannot reuse pre-transform `EntityId`s without contradicting `EntityTimestamp` and causal `CouplingStencil` direction (e.g., `ShiftDigitalEventSeries(+200)`). Retiring `RowSourceSpec::row_pipeline` (`Choice 1`, shipped in `2b-1a`) enforces the invariant that *whenever* a tensor's rows carry `RowType::EntityId`, those `EntityId`s live in a real hosted `DataManager` container (`MaskToLine`, `EventToInterval`, `ShiftDigitalEventSeries`, `PruneOverlappingIntervals`, `AdjustDigitalIntervals`, and `SubdivideDigitalIntervals` execute as upstream `TransformsV2` `OpNode`s in `DataManager`), while `RowType::Ordinal` (+ optional `AxisScale`) and `RowType::TimeFrameIndex` remain first-class. Multi-hop `OpNode` traversal (`resolveElementToRoots` + `resolveInfluenceWindow`) traces both element ancestry and causal temporal dilation cleanly across 2+ hops.
3. **Resolved Edge C — `EntityRegistry`-Owned `EntityGroupManager` (`Sub-Step 2b-0`) & 1-to-1 Shadow `EntityId` Continuity (`Diagnostics`):**
   - (i) **`EntityRegistry` owns the session `EntityGroupManager`** (`std::unique_ptr<EntityGroupManager>` forward-declared in `EntityRegistry.hpp` with `groupManager()` / `groupManager() const`, cleared by `EntityRegistry::clear()`, keeping lock domains separate; `DataManager::getEntityGroupManager()` forwards `&_entity_registry->groupManager()`, while standalone tests may still default-construct scratch `EntityGroupManager` instances). Because `IPayloadProvider` and `TransformsV2::ComputeContext` already expose `EntityRegistry`, `CompiledDesignCore`, `CompiledTensorDesignShadowOp`, and `TransformsV2::ResidualizeTensorByCondition` all access `registry.groupManager()` directly with `0` edits to `IPayloadProvider` or `ComputeContext`.
   - (ii) **1-to-1 shadow perturbations preserve foreign-key element `EntityId`s:** Unbound `OverlayPayloadProvider` clones (`containerId() == EntityId{0}`, `0` `EntityRegistry` locks/tombstones) produced by 1-to-1 element perturbations carry forward the base element `EntityId`s so `RowType::EntityId`, `ElementGroup` lookups, `EntityTimestamp`, and `ResidualizeTensorByCondition` stay continuous across shadow draws; non-1-to-1 generative perturbations leave synthesized elements at `EntityId{0}` (`RowType::Ordinal`).
4. **Resolved Edge D — Non-Coalescing Trial Bootstrap Over `[N_trials, T_bins]` `TensorData` (`Diagnostics Level 3` Gotcha 6 & `Level 5` Gotcha 3):**
   - Trial bootstrap with replacement resamples row indices `[i_0, ..., i_{N-1}]` directly on the intermediate `[N_trials, T_bins]` `TensorData` checkpoint (`0` duplicate-interval coalescing, `0` redundant raw-spike re-binning across $K = 1{,}000$ draws, and preserved foreign-key `row_ids[i_m]` for condition-stratified bootstrap).
5. **Resolved Edge E — Close `createDenseFromZero` Timestamp Fabrication Loophole in `TensorToAnalog` & `TensorThreePointAngle` (`Sub-Step 2b-1` / `TransformsV2`):**
   - `TensorToAnalog` and `TensorThreePointAngle` previously fell back to `TimeIndexStorageFactory::createDenseFromZero(num_rows)` for any `rowType() != RowType::TimeFrameIndex` and then paired those fabricated `0..N-1` indices with `input.getTimeFrame()`. Restrict `createDenseFromZero` strictly to un-timed `RowType::Ordinal` (`timeFrame() == nullptr`), rejecting `RowType::EntityId` / `RowType::Interval` (unless resolved to strictly increasing 1-per-frame storage indices) instead of fabricating timestamps on a `TimeFrame`.
6. **Resolved Edge F — Avoid Double `[N, K]` Block Evaluation Across `compile()` and `buildLazy`/`materialize` (`Entity Phase 6A`):**
   - Let `[N, K]` block reductions declare static output-column metadata `(params, target_clock) -> { width, column_names, axis_1_descriptor }` at `compile()` time (also supplying `buildLazy`'s `AxisScale`), and reuse/seed the compile-time probe result when a general `Container -> TensorData` pipeline lacks static width metadata.
7. **Resolved Edge G — `DataContainer`-Root Shadow Traversal, `ComputeContext` Forwarding, & Strict `PinnedRevision` Staleness Policy (`Sub-Step 2b-3` Shipped):**
   - (i) *`DataContainer`-only shadow perturbation roots:* Hardware TTL `TimeFrame` clocks are reference coordinate frames, while timing uncertainty in Neuralyzer perturbs `DigitalEventSeries` / `DigitalIntervalSeries` `DataContainer`s (thresholding parameters, spike-sorting FP/FN/jitter, classifier bout boundaries). Speculative `ClockSyncJitterModel` / `TimeFrameClock` perturbation roots were retired, keeping `CompiledShadowDag::compile` roots strictly `DataContainer`s.
   - (ii) *`ComputeContext` forwarding:* `CompiledShadowDag::executeTransformsV2Node` forwards `ComputeContext{.payload_provider = &overlay, .entity_registry = overlay.entityRegistry()}`, and `RunTransformsV2Pipeline`, `RunTransformsV2PipelineAtTime`, and `DataManagerPipelineExecutor::makeComputeContext` populate `property_cache`, `payload_provider`, and `entity_registry`.
   - (iii) *Strict `PinnedRevision` staleness:* `resolveDesignPayload` (`DesignProvenance.cpp`), `GroupOwnerPayloadCache` (`RowSourceExtractor.cpp`), and `resolveOverlayPayload` / `CompiledShadowDag::compile` (`CompiledShadowDag.cpp`) enforce exact `getPayload(vid)` lookup whenever `vid.version != 0U`, rejecting stale in-place-mutated unperturbed base containers instead of silently leaking `getLatestPayload(vid.id)`.
8. **Resolved Edge H — Keep `window_pipeline` Strictly `-> ClockTicksInterval` & Retire `RasterEventsRelativeAggregator` (`Sub-Step 2b-2` / `Phase 3b`):**
   - `ColumnSpec::window_pipeline` always outputs `ClockTicksInterval` (no special-case `ClockTicks` overload); tables whose rows are timestamps (`TimeFrame`, `DigitalEventSeries`, or an upstream `IntervalToEvent(start)` `DigitalEventSeries` container) use bulk `ClockTicks` sampling directly, while mixed full-interval + onset-sampled tables (`whisker_contact_feature_table`) use `window_pipeline: IntervalToTick(Start) -> TickToInterval(0, 0)` + `PointCoordinate -> FirstValue`. Retire `RasterEventsRelativeAggregator` (`ColumnOutputKind::GatheredDataObject`) outright alongside `pipeline_value_bindings`.
9. **Resolved Edge I — Fixed-Row-Count Lazy Invalidation Contract on Shape-Changing Source Mutations:**
   - `LazyColumnTensorStorage` fixes `numRows() == N` at construction time: `DirtyRowColumnCache`-backed `RowType::EntityId` columns preserve their `N` snapshotted `EntityId`s (`quiet_NaN` for tombstoned rows), whereas non-dirty-cached lazy columns (`TensorBlockColumn`, `AnalogTimeSeries`, pre-reduction pipelines) return `quiet_NaN` + warning if the live source container's element count changes ($N \to N'$) prior to `rebuildLazy`.

---

## 3. End-to-End Row Domains & Canonical Scenarios

### Input Source $\to$ Step-0 Type $\to$ Output `TensorData::rows()` & Column Examples

| **1. Input `RowSourceSpec`** | **2. Step-0 `T_row`** | **3. Output `tensor.rowType()`** | **4. Example Column (`ColumnSpec::pipeline`)** | **5. Execution Shape** |
| :--- | :--- | :--- | :--- | :--- |
| `DataContainer("masks")` | `Mask2D` (`MaskEntity`) | `RowType::EntityId` | `MaskSkeletonize -> MaskToLine -> CalculateLineLength` | 512-elem L1 batch (`0` views) |
| `DataContainer("whiskers")` | `Line2D` (`LineEntity`) | `RowType::EntityId` | `CalculateLineCurvature` (`position = 0.5`) | 512-elem L1 batch (`0` views) |
| `DataContainer("keypoints")` | `Point2D<float>` (`PointEntity`) | `RowType::EntityId` | `PointCoordinate` (`coordinate = "X"`) | 512-elem L1 batch (`0` views) |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `IntervalMetric(DurationTicks)` | 512-elem L1 batch (`0` views) |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "curvature"`, `pipeline: RangeReduction("MeanValue")` | Memoized `GatherResult<Analog>` |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "masks"`, `pipeline: CalculateMaskArea -> RangeReduction("MaxValue")` | Memoized `GatherResult<MaskData>` |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `IntervalToTick(Start) -> SampleAtTick("angle")` | Bulk `ClockTicks` sample (`0` views) |
| `DataContainer("whiskers")` | `Line2D` (`LineEntity`) | `RowType::EntityId` | `EntityTimestamp -> SampleAtTick("lfp")` | Bulk `ClockTicks` sample (`0` views) |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "nose_kp"`, `window_pipeline: IntervalToTick(Start) -> TickToInterval(0, 0)`, `pipeline: PointCoordinate("X") -> RangeReduction("FirstValue")` | 1-tick `GatherResult<PointData>` view |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "spikes"`, `window_pipeline: IntervalToTick(Start) -> TickToInterval(pre=50, post=150)`, `pipeline: RangeReduction("EventCount")` | Memoized `GatherResult<Event>` *(preserves pre-onset `[-50, 0)` spikes)* |
| `DataContainer("stimuli")` | `ClockTicks` (`EventEntity`) | `RowType::EntityId` | `source_key: "lfp"`, `window_pipeline: TickToInterval(pre=100, post=200)`, `pipeline: RangeReduction("MaxValue")` | `GatherResult<Analog>` on event rows |
| `DataContainer("stim_windows")` *(from upstream `EventToInterval`)* | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` *(new hosted `IntervalEntity`, 2-hop lineage to `EventEntity`)* | `source_key: "spikes"`, `pipeline: RangeReduction("EventCount")` | `GatherResult<Event>` on expanded windows |
| `DataContainer("psth_bins")` *(ordinal `TensorData`)* | `TensorData` (`ContainerEntity`) | `RowType::Ordinal` *(preserves `ordinalScale()`)* | `TensorCentralDifference` | Direct `[T_bins, K]` block transform |
| `DataContainer("lfp")` (`AnalogTimeSeries`) | `ClockTicks` (`nullopt`) | `RowType::TimeFrameIndex` | `SampleAtTick("angle")` | $O(N)$ same-clock copy or bulk `ClockTicks` scan |
| `TimeFrame("camera")` | `ClockTicks` (`nullopt`) | `RowType::TimeFrameIndex` | `SampleAtTick("lfp")` | $O(N)$ same-clock copy or bulk `ClockTicks` scan |
| `EntityGroup(cohort_400_units)` | `DigitalEventSeries` (`ContainerEntity`) | `RowType::EntityId` | `RangeReduction("EventCount")` | Direct per-unit container evaluation |

---

### Scenario 1: Multi-Line `LineData` Features (`DataContainer("whiskers")` $\to$ Output `RowType::EntityId`)

`"whiskers"` (`LineData` on `"camera"`) holds `5` tracked lines across `2` frames (`[e_101, e_102, e_103]` at frame `10`; `[e_104, e_105]` at frame `11`). Every entity-backed output tensor shares the same internal `FrozenEntityRowAxis` (`8 B` `EntityId` + `4 B` `edit_version` per row, `0` payload copies):

```cpp
struct FrozenEntityRowAxis {
    VersionedEntityId row_container_vid;                     // {containerId("whiskers"), whiskers->version()} (0 for multi-container group)
    VersionedEntityId row_clock_vid;                         // {clockId("camera"), camera_tf_version}
    EntityKind row_entity_kind;                              // EntityKind::LineEntity
    std::shared_ptr<std::vector<EntityId> const> entity_ids; // [e_101..e_105] (N = 5)
    std::vector<std::uint32_t> build_edit_versions;          // Queried in 1 lock via EntityRegistry::resolveBatchEditVersions
    RowDescriptor output_row_descriptor;                     // Output TensorData::rows() -> RowDescriptor::fromEntityIds(entity_ids, camera_tf)
    bool is_full_single_container = true;
};
```

```json
{
  "tensor_key": "whisker_line_features",
  "row_source": { "kind": "DataContainer", "data_key": "whiskers" },
  "columns": [
    {
      "name": "length",
      "pipeline": {
        "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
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

- **Initial evaluation:** When `is_full_single_container && live_vid == row_container_vid`, evaluates `line_data->owningDataSpan()` in contiguous `512`-element L1 chunks (`0` `EntityId` lookups, `0` intermediate `RaggedAnalogTimeSeries` allocations).
- **Post-edit lazy re-evaluation:** If `live_vid != cached_container_vid`, `registry.resolveBatchEditVersions(*rows.entity_ids, live_versions)` diffs row versions under **1 mutex lock**—tombstoned rows (`0`) write `quiet_NaN`, unchanged rows keep their cached `float`, and only dirty rows dereference `getDataByEntityId` into a `512`-element batch.

---

### Scenario 2: Cross-Clock Overlapping Trial Spike Counts (`DataContainer("trials")` $\to$ Output `RowType::EntityId`)

`"trials"` (`DigitalIntervalSeries` on `30 Hz` `"camera"`, `1` frame = `1,000` `ClockTicks`) has overlapping intervals `e_201 = [10'000, 90'000]` and `e_202 = [20'000, 40'000]`; `"spikes"` (`DigitalEventSeries` on `30 kHz` `"ephys"`) is sliced around three anchors:

```json
{
  "tensor_key": "trial_anchor_spike_counts",
  "row_source": { "kind": "DataContainer", "data_key": "trials" },
  "columns": [
    {
      "name": "spikes_start_pm300",
      "source_key": "spikes",
      "window_pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
      },
      "pipeline": {
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_end_pm300",
      "source_key": "spikes",
      "window_pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
      },
      "pipeline": {
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_post_end_30k_pm300",
      "source_key": "spikes",
      "window_pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 30000 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
      },
      "pipeline": {
        "range_reduction": { "reduction_name": "EventCount" }
      }
    }
  ]
}
```

- Each column explicitly names `source_key: "spikes"`, an element-only `window_pipeline` (`ClockTicksInterval -> ClockTicksInterval`), and a container `pipeline` (`DigitalEventSeries -> EventCount -> float`), evaluating row windows via `GatherResult<DigitalEventSeries>::createFromClockTicksWindows` so Row `0` (`[89'700, 90'300]`) and Row `1` (`[39'700, 40'300]`) are **never** re-sorted by `.start` and `±300` sub-frame `ClockTicks` offsets are **never** quantized onto `"camera"`.

---

### Scenario 3: Condition-Grouped Row Partitioning & `[N, K]` `TensorData` Column Blocks

- **`EntityGroup` / `ConditionFactor` Partitioning (`0` Rebuilds):** Because Scenario 2's output `TensorData` has `tensor.rowType() == RowType::EntityId` (`[e_201, e_202]`), downstream consumers (`MLCore` `LabelSourceEntityGroups`, `ScatterPlotWidget`, summary tools) partition `tensor.rows().entityIds()` via `groups.getEntityFactorLevel(factor_id, row_ids[r])` in $O(N)$ with zero tensor rebuilds or cache invalidations when trials are re-grouped.
- **Multi-Column `TensorData [N, K]` Column Blocks:** Because `rowPipelineProducesColumnBlock` accepts terminal `float` (`[N, 1]`) or 2D `TensorData` (`[N, K]`), `CompiledTensorDesignPlan` horizontally concatenates `[N, K_c]` blocks along Axis 1 (or returns a single `[N, K]` block directly when `columns.size() == 1`). Downstream domain container transforms (e.g., peri-event histogram / analog-grid transforms in [`Entity Phase 6A`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation)) plug in as separate one-transform-per-commit modules later without modifying `TensorDesign`.

---

## 4. Remaining Phased Execution Checklist & Verification Gates

*(Every sub-phase below is scoped to a single cohesive responsibility and leaves the entire repository compiling and passing tests after each commit.)*

### Phases 1 & 1.5: `Entity`, `GatherResult`, `DataManager`, & `TransformsV2` Prerequisites *(✅ Complete)*
- [x] **1.0 & `1a–1k` (+ Gate 1):** Completed and verified; archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md).

### Phase 2: `TensorDesign` v2 Core Engine, Built-In Presets, & `CompiledShadowDag` Unification
*(Decomposed into small ~70–300 LOC sub-commits so `TensorDesign` delegates execution to `TransformsV2` rather than duplicating executor loops, and `Tier 2` + `Tier 3` build cleanly after every step.)*

- [x] **2a-1. `TransformPipeline` Execution Categorization, Shared Batch-Loop Refactor, `executeElementBatch`, & `executeContainerPipelineToScalar` (`src/TransformsV2/`):** Grouped `TransformPipeline`'s execution surfaces under Doxygen `@name` categories (`Container-to-Container`, `Row-Ordered Batch`, `Lazy Range and View`, and `Per-Element Scalar Value Projection`) with `@see` cross-references; factored out `compileElementBatchSteps` and `runCompiledBatchSteps` across `executeFused`, `executeFusedImpl`, `executeImpl`, `execute`, and `TransformPipeline::executeElementBatch(BatchVariant, ComputeContext const &, begin_step, end_step)` (with `512`-element L1 chunking); and exposed `Neuralyzer::Gather::executeContainerPipelineToScalar` in `GatherPipelineExecutor.{hpp,cpp}` (reused inside `executeGatheredRows`). Verified with unit tests in `tests/TransformsV2/test_row_pipeline_type_chain.test.cpp`, `arch-reviewer`, `clang-tidy`, and `ctest`.
- [x] **2a-2. Minimal Core `CompiledTensorDesignPlan` (`DataContainer` & `TimeFrame` $\to$ Scalar `float` Columns) (`src/TensorDesign/`):** Added `RowSourceKind`, `RowSourceSpec`, `ColumnSpec` (`name`, optional `source_key`, optional `window_pipeline`, `half_open`, `pipeline`), `DesignSpec` (`TensorDesignSpec.hpp`), `RowSourceExtractor.{hpp,cpp}` (isolating `EntityTrackedContainer` / `AnalogTimeSeries` / `TimeFrame` row extraction), `TransformPipeline::computeCouplingStencil()`, `Entity::Lineage::composeCouplingStencils` / `unionCouplingStencils` (`CouplingStencil.{hpp,cpp}`) & `detail/ContainerMappingDerivation.{hpp,cpp}` (relocated out of `TransformPipeline.hpp`, with `composeSequentialMappings` folded into `Entity::Lineage::composeFlatIndexMappings`), and compact `CompiledTensorDesignPlan.{hpp,cpp}` sharing **one** `(IPayloadProvider, EntityRegistry)` compiler across `compileFromSpec` and `compileFromOpNode`, plus `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-3. Layer `row_pipeline` & `EntityGroup` (`ContainerCohort` + Element Groups) Onto `CompiledTensorDesignPlan` (`src/TensorDesign/`):** Added optional table-wide `row_pipeline` (`RowType::EntityId` on same-domain 1:1 `AffineBijection1To1`/`BitmaskSurvivor1To1` survivors, including exact `BitmaskSurvivor1To1` emission in `PruneOverlappingIntervals`; `RowType::Ordinal` on cross-domain/synthesized outputs such as `EventToInterval`) and `RowSourceKind::EntityGroup` (`GroupRole::ContainerCohort` via `executeContainerPipelineToScalar` with headless `OpNode` slot-0 replay + multi-container homogeneous discrete element groups subscribing only to owning `ContainerEntity` IDs), verified in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-4. Layer Multi-Column `[N, K]` `TensorData` Block Concatenation (`src/TensorDesign/`):** Added 2D `TensorData` row-source extraction (`RowSourceExtractor.cpp`) and `[N, K]` `TensorData` block column support in `CompiledTensorDesignPlan.cpp` (both direct row-container `-> TensorData` and external `source_key` `-> TensorData` pipelines, returning `[N, K]` directly when `columns.size() == 1` and horizontally concatenating along Axis 1 alongside scalar columns otherwise, with shared `LazyBlockCache` observer invalidation across lazy sub-columns), verified in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-5. Layer Per-Row `edit_version` Dirty-Row Cache & `rebuildLazy` (`src/TensorDesign/`):** Added isolated `DirtyRowColumnCache.{hpp,cpp}` (`Level 1` $O(1)$ `VersionedEntityId` short-circuit, `Level 2` single-lock `EntityRegistry::resolveBatchEditVersions` dirty-row partial recompute writing `quiet_NaN` on tombstoned `version == 0` rows and surviving container length changes, and `Level 3` `CompiledTensorDesignPlan::rebuildLazy` surviving-row carryover from both lazy sidecar caches and materialized `OpNode` snapshots), verified in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-6. Provider Split (`DataManager/detail/IPayloadProvider` + `DataManager/Replay/OverlayPayloadProvider`) & `TensorDesign` `detail/` Modularization:** Extracted `OverlayPayloadProvider.{hpp,cpp}` out of `IPayloadProvider.hpp` into `src/DataManager/Replay/`, moved `IPayloadProvider.{hpp,cpp}` to `src/DataManager/detail/`, moved `DesignProvenance`, `RowSourceExtractor`, `CompiledRowSource`, `CompiledColumn`, `DirtyRowColumnCache`, and `CompiledDesignCore` into `src/TensorDesign/detail/`, narrowed public `CompiledTensorDesignPlan.hpp` (`124` LOC) strictly to `DataManager` & `OverlayPayloadProvider` entry points (`compile`, `describeRowSource`, `buildLazy`, `buildLazyReadOnly`, `rebuildLazy(dm, prev)`, `materialize(dm)`, `materialize(overlay)`), and isolated `OpNode` shadow replay in `TensorDesignShadowReplay.hpp` (`CompiledTensorDesignShadowOp`).
- [x] **2b-0. Move Session `EntityGroupManager` Ownership Into `EntityRegistry` (`src/Entity/`, `src/DataManager/`, `src/TensorDesign/`, `src/WhiskerToolbox/GroupManagementWidget/`):** Forward-declared `class EntityGroupManager;` in `EntityRegistry.hpp` (`std::unique_ptr<EntityGroupManager>` owned by `EntityRegistry` with `groupManager()` / `groupManager() const`, cleared inside `EntityRegistry::clear()` after releasing `m_mutex`); removed `_entity_group_manager` ownership from `DataManager` (`DataManager::getEntityGroupManager()` forwards `&_entity_registry->groupManager()`) and removed redundant `EntityGroupManager` parameters/ownership from `GroupManager` and inspector/line-grouping test fixtures; and simplified `CompiledDesignCore::compile` / `CompiledTensorDesignShadowOp::compile` to read `registry.groupManager()` directly (verified discrete `ElementGroup` shadow replay via `CompiledTensorDesignShadowOp` in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`).
- [x] **2b-1a. Retire `RowSourceSpec::row_pipeline` & Enforce Hosted `RowType::EntityId` Identity vs. Multi-Hop `OpNode` Lineage (`src/TensorDesign/`, `tests/TensorDesign/`):** Removed `RowSourceSpec::row_pipeline`, `detail::applyRowPipelineSurvivorIds`, and `CompiledRowSource::hasRowPipeline` so `RowType::EntityId` rows always belong to a hosted `DataManager` container while `RowType::Ordinal` and `RowType::TimeFrameIndex` remain first-class; verified multi-hop `TransformsV2 -> DataManager -> CompiledTensorDesignPlan` identity and 2–3-hop `resolveElementToRoots` / `resolveInfluenceWindow` lineage across `MaskToLine`, `ExtractLineSubsegment`, `PruneOverlappingIntervals`, `ShiftDigitalEventSeries(+200)`, and `EventToInterval(1, 3)` in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2b-1b. Bulk `ClockTicks` `AnalogTimeSeries` Sampling & `createDenseFromZero` Timestamp-Fabrication Fix (`src/TensorDesign/detail/`, `src/TransformsV2/`):**
  - Added `detail::BulkSeriesSampler` (`sampleFloatSeriesAtRowAxis`) and `BulkClockSampleColumn` in `detail::CompiledColumn` for fast $O(N)$ bulk `ClockTicks` / same-clock index-space sampling whenever `ColumnSpec::source_key` is set without `window_pipeline` on a `ClockTicks`-bearing row axis and `ColumnSpec::pipeline` outputs `AnalogTimeSeries` or `RaggedAnalogTimeSeries` (e.g., `PointCoordinateReduction` in the 3-keypoint angle pilot: `PointwiseCoupling{}`, `0` `GatherResult` views, `quiet_NaN` on occluded sparse frames and out-of-bounds cross-clock ticks).
  - Closed the `TimeIndexStorageFactory::createDenseFromZero` + `setTimeFrame` timestamp-fabrication loophole in `TensorToAnalog.{hpp,cpp}` and `TensorThreePointAngle.{hpp,cpp}` (`Hard Edge E`), restricting `createDenseFromZero` strictly to untimed `RowType::Ordinal` tensors (`timeFrame == nullptr`) and rejecting `RowType::EntityId`, `RowType::Interval`, and clock-bound `RowType::Ordinal` tensors.
- [x] **2b-2a. Layer v2 `DesignSpec` Overloads Onto `TensorDesignBuilder` & Add v2 Preset Lowering (`src/TensorDesign/`, `tests/TensorDesign/`):**
  - Kept existing v1 `TensorDesignSpec` overloads intact so `TensorDesigner` UI (until `3a`), `CompiledShadowDag` (until `2b-3`), and unmigrated v1 tests continue compiling and passing with zero breakage.
  - Added `DesignSpec` overloads on `TensorDesignBuilder.{hpp,cpp}` (`resolveOutputTimeKey`, `buildTensor`, `buildTensorFromDesignSpecJson`, `registerDesignedTensor` committing v2 `"TensorDesign"` `OpNode`s from `CompiledDesignCore::provenance`, `populateDataManager`, and `parseAndExpandDesignSpecJson`) plus direct v2 `ColumnSpec` / `DesignSpec` lowering (`expandPresetToColumnSpecs`, `expandPresetJsonToColumnSpecs`, `DesignPresetRegistry::expandToDesignSpec` / `expandJsonToDesignSpec`) for `whisker_contact_feature_table` and built-in column presets (`mean_value`, `event_count`, `event_presence`, `analog_sample`, `point_xy`, `multi_point_xy`, `trial_relative_event_count`; retiring `raster_events_relative` on v2 per `Hard Edge H`).
  - Verified in `test_design_preset_registry.cpp` and `test_tensor_whisker_contact_scenario.cpp` (`populateDataManager` $\to$ `OpNode` $\to$ `CompiledTensorDesignShadowOp` bit-exact replay parity).
- [x] **2b-2b. Cut `BuildTensorDesign` Command (+ `registerCommandSubPayloadValidator`) & Command Callers Over to v2 `DesignSpec` (`src/TensorDesign/Commands/`, `src/DataManager/JsonPipeline/`, `src/Diagnostics/ShadowDag/`, `tests/`):**
  - Added `CompiledTensorDesignShadowOp` dispatch bridge in `CompiledShadowDag.cpp` so v2 `"TensorDesign"` `OpNode`s replay immediately ahead of `2b-3`'s full v1 evaluator deletion.
  - Switched `BuildTensorDesign` (`BuildTensorDesign.cpp`) to `parseAndExpandDesignSpecJson` + `CompiledTensorDesignPlan` + v2 `registerDesignedTensor`, registered `BuildTensorDesign` in `commands::registerCommandSubPayloadValidator` (`register_tensordesign_commands.cpp`), and wired `JsonPipelineValidator.cpp` to invoke `findCommandSubPayloadValidator("BuildTensorDesign")` during dry-run validation.
  - Migrated `tests/TensorDesign/test_build_tensor_design_command.cpp`, `tests/TensorDesign/profile_add_keypoints.cpp`, `src/TransformsV2/algorithms/TensorThreePointAngle/TensorThreePointAngle.test.cpp`, and the 3 `Diagnostics` `BuildTensorDesign` test fixtures (`MonteCarloPropagator.test.cpp`, `DeltaIntervalPropagator.test.cpp`, `PropagateUncertaintyCommand.test.cpp`) to v2 `DesignSpec` JSON.
- [x] **2b-2c. Migrate Column-Preset, `RegistryCommandFuzzer`, & Core `TensorDesignBuilder` Tests Over to v2 `DesignSpec` (`tests/TensorDesign/`, `tests/Entity/oracle_v2/`):**
  - Migrated `tests/TensorDesign/test_column_recipe_preset_registry.cpp` (asserting direct `ColumnSpec` lowering and `raster_events_relative` retirement), `tests/Entity/oracle_v2/RegistryCommandFuzzer.test.cpp` (`RenameData` / `RenameTimeFrame` / `InPlaceRevision` / LIFO `undo()` chain over v2 `DesignSpec` lazy `TensorData`), and the first half of `tests/TensorDesign/test_tensor_design_builder.cpp` (row-source parsing, cross-clock interval & onset gathers, `IntervalMetric`, `TimeFrame`/`AnalogTimeSeries`/`DigitalEventSeries` bulk sampling, preset lowering, and shifted `IntervalToTick -> SampleAtTick` columns) to v2 `DesignSpec` JSON.
- [x] **2b-2d. Finish Migrating Remaining `test_tensor_design_builder.cpp` Cases Over to v2 `DesignSpec` (`tests/TensorDesign/`):**
  - Migrated the remaining provenance, `resolveOutputTimeKey`, `serializeDesignSpecJson` round-trip, `trial_relative_event_count`, `half_open` upper-bound exclusion, `RenameData` lazy invalidation & squatter-key isolation, `OverlayPayloadProvider` materialization, row `EntityId` tombstoning/deletion, and cross-clock physical `ClockTicks` scenarios in `tests/TensorDesign/test_tensor_design_builder.cpp` to v2 `DesignSpec` (`0` v1 `TensorDesignSpec` references remaining in `test_tensor_design_builder.cpp`; retaining only minimal v1 `TensorDesignSpec` adapter glue required by `TensorDesigner` UI until `Phase 3a` and `fuzz_tensor_design_registry.cpp` until `Phase 4a`).
- [x] **2b-3. Review `Open Edge G` & Cut `Diagnostics::CompiledShadowDag` Exclusively Over to `CompiledTensorDesignShadowOp` (+ Gate 2) (`src/Diagnostics/`, `src/TensorDesign/detail/`, `src/TransformsV2/`, `tests/Diagnostics/`):** Resolved `Edge G` (retired speculative `TimeFrameClock` root jitter since timing uncertainty perturbs `DataContainer`s; forwarded `ComputeContext` across `CompiledShadowDag`, `RunTransformsV2Pipeline`, `RunTransformsV2PipelineAtTime`, and `DataManagerPipelineExecutor`; enforced strict `PinnedRevision` lookup without `getLatestPayload` fallback on stale unperturbed base containers), deleted `CompiledShadowDag.cpp`'s ~390-line duplicate v1 `"TensorDesign"` evaluator so `"TensorDesign"` `OpNode`s route exclusively through `CompiledTensorDesignShadowOp`, verified with TDD red-to-green tests in `tests/Diagnostics/MonteCarloPropagator.test.cpp`, and passed **Gate 2** (`run-clang-tidy`, `ctest -R "TensorDesign|TransformsV2|Diagnostics|Entity"`).

### Phase 3: `TensorDesigner` UI Simplification & Clean v1 Plumbing Deletion
- [x] **3a. Update `TensorDesigner` & `ColumnConfigDialog` (`src/WhiskerToolbox/DataInspector_Widget/TensorData/`):** Replaced the 5-mode `DesignerRowType` combo with `DataContainer` / `TimeFrame` / `EntityGroup` (`RowSourceSpec`), removed the separate row-modifier, `interval_property`, and `pipeline_value_bindings` dialog widgets, drove column pipeline editing and validation from `CompiledTensorDesignPlan::describeRowSource` + `resolveRowPipelineTypeChain` / `rowPipelineProducesColumnBlock` (`validateCurrentSpec`), switched builds and rebuilds onto `CompiledTensorDesignPlan::buildLazy` / `rebuildLazy` + v2 `registerDesignedTensor`, replaced legacy `convert_data_type_to_string` with `dataTypeClassName` / `dataTypeDisplayName`, and updated `ColumnConfigDialog.test.cpp`.
- [x] **3b. Delete Retired v1 Plumbing (+ Gate 3):** Deleted legacy `TensorDesignSpec` / `TensorDesign::RowType` overloads, `src/TransformsV2/extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `src/TensorDesign/Presets/{JsonPresetDto.hpp,JsonColumnAggregator.{hpp,cpp}}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider`, `IRowModifier`, `RowModifierRegistry`, `ColumnAggregatorRegistry`, `EffectiveRowType`, `AggregatorCompositionRules`, `RasterEventsRelativeAggregator`, and `DesignPresetExpansion`; updated `tests/TransformsV2/test_tensor_column_builders.test.cpp`, `tests/TensorDesign/test_column_recipe_preset_registry.cpp`, `tests/TensorDesign/test_design_preset_registry.cpp`, and `tests/fuzz/integration/TensorDesign/fuzz_tensor_design_registry.cpp`; and verified **Gate 3** (`arch-reviewer`, `run-clang-tidy`, `ctest`).
- [x] **3c. Dead-Code & Developer Documentation Sweep (`src/TransformsV2/`, `src/DataManager/`, `tests/TransformsV2/`, `docs/`):** Retired unreferenced v1 `src/TransformsV2/core/TensorColumnBuilders.{hpp,cpp}`, `src/DataManager/utils/TimeIndexExtractor.{hpp,cpp,test.cpp}`, and `src/TransformsV2/core/RegisteredTransforms.hpp` (preserving standalone `TensorColumnInvalidation`, `GatherPipelineExecutor`, `IntervalRangeReductions`, `EventPresence`, and `LineLength` test suites in `tests/TransformsV2/`); deleted superseded v1 `TensorColumnBuilders.qmd`, `row_gather_geometry.qmd`, and `column_row_pipeline*.qmd`; and added/updated `CompiledTensorDesignPlan.qmd`, `TensorDesignBuilder.qmd`, `ColumnRecipePresetRegistry.qmd`, `DesignPresetRegistry.qmd`, `TensorColumnInvalidation.qmd`, `tensor_stack.qmd`, `tensor_inspector.qmd`, and `whisker_contact.qmd`.

### Phase 4: Shared Stochastic Fixtures & Dual-Engine Fuzzing (`Google FuzzTest` + `ShadowOracle` v2)
*(Decomposed into compact ~120–250 LOC sub-steps reusing `StochasticWorkspaceSeeder`, `PipelineFuzzFixtures` / `SchemaParamSynthesizer`, and `MetamorphicLineageVerifier` so zero container-seeding or non-ancestor perturbation logic is duplicated across `FuzzTest` and `ShadowOracle`.)*

- [x] **4a-1. Shared `TensorDesignFuzzFixtures` Synthesis & Functional/Cache/Replay Oracle (`tests/shared/stochastic/`, `tests/TensorDesign/`):** Layer `populateFuzzTensorDesignWorkspace` atop `StochasticWorkspaceSeeder::seedAllWorkspaceFamilies` (+ `ElementGroup`, `ContainerCohort`, optional 0-frame/derived clock, and 1-hop upstream `TransformsV2` derived container), `decodeFuzzTensorDesignSpec` / `collectTensorDesignJsonSeeds` across `DataContainer` (all 5 discrete types + `AnalogTimeSeries` + 2D `TensorData`), `TimeFrame`, and `EntityGroup` + controlled negative `TypeChainResolver` mismatches, and `verifyDesignedTensorInvariants` (derived `RowDescriptor` contract, 3-way bit-exact parity across `buildLazy(dm)` vs. `materialize(dm)` vs. `CompiledTensorDesignShadowOp::evaluate(unperturbed_overlay)`, single-row dirty mutation + `rebuildLazy` parity, and post-`RenameData` lazy column invariance), verified with deterministic Catch2 property tests in `test_tensor_design`.
- [x] **4a-2. Shared Multi-Hop `"TensorDesign"` Cell-Lineage Subset Verifier (`Law M1` on Tensor Cells) (`tests/Entity/oracle_v2/`):** Extend `MetamorphicLineageVerifier.{hpp,cpp}` with `verifyTensorDesignMetamorphicLineage` (reusing its 7-container non-ancestor perturber + `OverlayPayloadProvider` + `CompiledTensorDesignShadowOp`, `0` `EntityRegistry` allocations) to audit multi-hop `slot 0` `resolveElementToRoots` ancestry, multi-clock `resolveInfluenceWindow` (`[min_tick, max_tick]`) exclusion across `slots 1..M` `DataContainer`s (filtering out `TimeFrameClock` edges), `ContainerCohort` per-row slot isolation, and `GlobalMomentCoupling` skips; verify with targeted 2-hop (`EventToInterval` / `MaskToLine` $\to$ `TensorDesign`), cross-clock window, and `ContainerCohort` Catch2 tests.
- [x] **4a-3. Upgrade `fuzz_tensor_design_registry` (`Google FuzzTest`) (`tests/fuzz/integration/TensorDesign/`):** Wire `TensorDesignFuzzFixtures` + `verifyTensorDesignMetamorphicLineage` into `fuzz_tensor_design_registry.cpp`, replacing the temporary preset-only stub with `FuzzTypedTensorDesignExecution` (positive invariant + cell-lineage checks, plus clean `PipelineError` rejection on negative type-mismatch inputs) and `FuzzArbitraryTensorDesignJson` (seed corpus + arbitrary JSON string mutation under ASan).
- [ ] **4b. Enroll `BuildTensorDesign` in `ShadowOracle` v2 (`32 / 32` Commands + `Laws M1 & M2`), Gate 4, & Roadmap Retirement:** Register `BuildTensorDesign` in `CommandFuzzCatalog.cpp` and `ScratchPipelineSynthesizer.cpp` (invoking `verifyTensorDesignMetamorphicLineage` from `4a-2`); add `TensorDesignFuzzCoverage.test.cpp`; enroll in `tools/ci/run_nightly_fuzz.py`; verify **Gate 4** (`60 s` local `fuzz_tensor_design_registry` burn, `1,000`-seed `RegistryCommandFuzzer`, `python3 tools/ci/run_nightly_fuzz.py --profile smoke`, `run-clang-tidy`); and sync `fuzzing.qmd` and sibling roadmaps (retiring `tensor_design_hardening_and_fuzzing_roadmap.md` and archiving `tensor_design_v2_refactor_roadmap.md`).

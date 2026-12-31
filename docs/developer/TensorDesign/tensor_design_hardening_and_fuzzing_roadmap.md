# `TensorDesign` Hardening, Provenance Repair, & Dual-Engine Fuzzing Roadmap (`[STANDALONE-PREREQ]`)

> **Status:** **Superseded by [`tensor_design_v2_refactor_roadmap.md`](tensor_design_v2_refactor_roadmap.md)** *(Phase 1 `B1` immutable interval snapshots, `B2` shared `(TimeIndexStorage, TimeFrame)` cross-clock `ClockTicks` sampling + `TransformsV2` type-chain deduplication, and `TensorColumnInvalidation` extraction are merged; `TimeIndexExtractor` is retired alongside v1 `DerivedFromSource` in `TensorDesign` v2 Phase 3b; the standalone monotonic non-decreasing `ClockTicks` guard on `DerivedTimeFrame::createDerivedTimeFrame(intervals)` for `Overlapping` `edge = END` tracks under [`json_config_loading_refactor_roadmap.md`](../DataManager/IO/json_config_loading_refactor_roadmap.md); and all remaining `CompiledTensorDesignPlan` / `CompiledTensorDesignShadowOp`, Entity-row + unified `TransformsV2` column-pipeline work, and dual-engine `FuzzTest` + `ShadowOracle` v2 enrollment now live in [`tensor_design_v2_refactor_roadmap.md`](tensor_design_v2_refactor_roadmap.md)).*  
> **Scope:** Resolves five latent `TensorDesign` / `TensorColumnBuilders` / `CompiledShadowDag` bugs (live-interval `LazyColumnTensorStorage` `std::runtime_error` crashes, naked cross-clock `TimeFrameIndex` sampling, stale/unobserved `pipeline_value_bindings` & empty `store_key` presets, bogus `RowType::TimeFrame` & ragged `DerivedFromSource` `resolveElementToRoots` mappings, and adjoint `row_pipeline_json` / parallel-column `CouplingStencil` + split-brain `CompiledShadowDag` evaluation) and establishes both **coverage-guided Google `FuzzTest`** and **stateful `ShadowOracle` v2 (`BuildTensorDesign` + multi-input `Laws M1 & M2`)** fuzzing across all row types.  
> **Related Docs:** [`TensorDesignBuilder` Reference (`TensorDesignBuilder.qmd`)](TensorDesignBuilder.qmd) · [`TensorColumnInvalidation` Reference (`../transforms_v2/TensorColumnInvalidation.qmd`)](../transforms_v2/TensorColumnInvalidation.qmd) · [Workspace JSON Config Loading Roadmap (`../DataManager/IO/json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md) · [Entity & Lineage v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md) · [Uncertainty & Diagnostics Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Fuzz Testing (`../fuzz/fuzzing.qmd`)](../fuzz/fuzzing.qmd)

---

## 1. Current Testing Gaps & Latent Bugs Uncovered by Audit

### Current Testing & Row-Type Fuzzing Matrix

Today, [`fuzz_tensor_design_registry.cpp`](../../../tests/fuzz/integration/TensorDesign/fuzz_tensor_design_registry.cpp) contains a single `FUZZ_TEST` (`FuzzScalarPresetComposition`) over `InRange<uint16_t>(0, 4409)` (`10` allowlisted preset pairs × `21 × 21` integer window offsets) against **one fixed `DataManager`** (`3` intervals on `1` identity `TimeFrame`)—and it **never reads the built tensor's values** (`getColumn()` / `materializeFlat()` is never called, so lazy `ColumnProviderFn` closures never execute). Meanwhile, `BuildTensorDesign` is unenrolled in `ShadowOracle` v2 (`register_tensordesign_commands()` is not called in [`RegistryCommandFuzzer.test.cpp`](../../../tests/Entity/oracle_v2/RegistryCommandFuzzer.test.cpp)), and [`MetamorphicLineageVerifier.cpp`](../../../tests/Entity/oracle_v2/MetamorphicLineageVerifier.cpp) only audits unary `TransformsV2` pipelines.

| `TensorDesign::RowType` | `RowDescriptor` `::RowType` | Valid Column / Source Mechanics | Current Fuzz Coverage |
| :--- | :--- | :--- | :--- |
| `Interval` (`DigitalIntervalSeries`) | `RowType::Interval` | `interval_property`, `range_reduction` over gatherable types (`Analog`, `RaggedAnalog`, `DigitalEvent`, `DigitalInterval`—**not** `Points`/`Line`/`Mask`), or `row_pipeline_json -> DigitalEventSeries` (which *forbids* `range_reduction`). | **Partial** (`10` preset pairs on `1` static dataset; lazy columns never evaluated; `0%` negative compatibility fuzzing) |
| `Timestamp` (`DigitalEventSeries`) | `RowType::TimeFrameIndex` | Float-producing pipeline without `range_reduction`; forbids `interval_property` & `row_pipeline_json`. | **None (`0%`)** |
| `DerivedFromSource` (`Analog`, `Event`, `Interval`, `Points`, `Line`, `Mask`) | `RowType::TimeFrameIndex` | Extracts timestamps via [`TimeIndexExtractor.cpp`](../../../src/DataManager/utils/TimeIndexExtractor.cpp); drops `RaggedAnalogTimeSeries` and `TensorData`. | **None (`0%`)** |
| `TimeFrame` (`TimeKey`) | `RowType::TimeFrameIndex` | Dense `0..total_frames-1` rows; slot-0 provenance input is `OpInputKind::TimeFrameClock` (`0` slot-0 `DataContainer`). | **None (`0%`)** |
| `Ordinal` | `RowType::Ordinal` | Accepted by `parseDesignJson("ordinal")`, rejected by `buildRowContext` (`"ordinal row type is not yet supported"`). | **None (`0%`)** |
| *(Not yet in `TensorDesignSpec`)* | `RowType::EntityId` | Shipped in Tier-1 [`RowDescriptor.hpp`](../../../src/DataObjects/Tensors/RowDescriptor.hpp), awaiting `TensorDesign` entity-row refactor (`Entity Phase 6`). | **None (`0%`)** |

### Five Latent Production Bugs & Unstable Seams

| ID | Bug / Unstable Seam | Root Cause in Current `src/` | Planned Fix |
| :---: | :--- | :--- | :--- |
| **B1** | **In-place row-source `DigitalIntervalSeries` edit throws `std::runtime_error` on lazy read** | [`TensorDesignBuilder.cpp`](../../../src/TensorDesign/TensorDesignBuilder.cpp) freezes `num_rows = N_0` in `RowDescriptor` while passing the *live mutable* `shared_ptr<DigitalIntervalSeries const>` into [`TensorColumnBuilders.cpp`](../../../src/TransformsV2/core/TensorColumnBuilders.cpp) (`buildIntervalPropertyProvider` / `buildIntervalPipelineProvider`). Any subsequent `AddInterval`, `ClearIntervalRange`, or `DeleteByEntityIds` changes `intervals->size()` to `N_1 != N_0`, throwing `std::runtime_error` inside [`LazyColumnTensorStorage.cpp`](../../../src/DataObjects/Tensors/storage/LazyColumnTensorStorage.cpp) (and desynchronizing plain interval columns from `row_pipeline_json` columns, which snapshot detached windows at build time). | Snapshot an unbound, immutable `DigitalIntervalSeries` (`createOverlapping(tfi_intervals, tf)`, `0` `EntityRegistry` slots) in `buildRowContext` / `CompiledTensorDesignPlan` so `RowDescriptor`, `interval_property`, full-interval gather, and `row_pipeline_json` all share one immutable `N_0`-row geometry. |
| **B2** | **Cross-clock silent wrong answers on `Timestamp`, `DerivedFromSource`, and `TimeFrame` rows** | Even after upstream privatized `AnalogTimeSeries::getAtTime(TimeFrameIndex)`, `TensorDesignBuilder` / `TensorColumnBuilders` / `CompiledShadowDag` passed naked `std::vector<TimeFrameIndex> row_times` across container boundaries without pairing them with `row_time_frame`—forcing column sampling to interpret row indices on **`output_tf`** (the *column's* clock rather than the *row source's* clock!), duplicating `N`-element index vectors across every column closure, and forcing `Interval -> Event` `row_pipeline_json` through a lossy `sampleTimesToTimeFrameIndices` round-trip. | Share `RowDescriptor`'s `std::shared_ptr<TimeIndexStorage const>` (`16 B` `DenseTimeIndexStorage` on `RowType::TimeFrame`) paired with `row_time_frame` across all column providers: evaluate same-clock columns directly in bulk index space ($O(N)$ contiguous copy / $O(1)$ dense lookup / $O(N + M)$ sorted two-pointer merge with `0` `ClockTicks` binary searches), and translate row indices through physical `ClockTicks` on the fly with `[first_tick, last_tick]` preceding-sample lookup across heterogeneous clocks. |
| **B3** | **`pipeline_value_bindings` stale cache, missing invalidation observers, & empty `store_key` preset bug** | `buildPipelineValueRowStores` ([`TensorColumnBuilders.cpp`](../../../src/TransformsV2/core/TensorColumnBuilders.cpp)) freezes `row_stores` once at build time; `buildInvalidationWiringFnForEntities` ([`TensorDesignBuilder.cpp`](../../../src/TensorDesign/TensorDesignBuilder.cpp)) never observes `binding.source_key`; and [`BuiltInPresets.cpp`](../../../src/TensorDesign/Presets/BuiltInPresets.cpp) (`RasterEventsRelativeAggregator` / `TrialRelativeEventCountAggregator`) emits `"alignment_time": ""` when `args.store_key` is omitted (whereas `intervalStartBinding` defaults to `"row_alignment_time"`). | Pre-resolve bindings to `(EntityId, optional<TransformPipeline>, store_key)`, evaluate dynamically inside `ColumnProviderFn` via `IPayloadProvider` (returning `NaN` column on post-build deletion/shape change), subscribe all per-column `EntityId`s (`source_key` + binding sources) in `LazyInvalidationRelay`, and normalize empty `store_key` via `bindingStoreKey(args)`. |
| **B4** | **Bogus `resolveElementToRoots` lineage on `RowType::TimeFrame`, incomplete/exception-prone `TimeIndexExtractor`, & ragged `DerivedFromSource` misalignment** | On `RowType::TimeFrame`, [`TensorDesignBuilder.cpp`](../../../src/TensorDesign/TensorDesignBuilder.cpp) leaves `mapping_input_slot = kAllElementInputSlots`, causing [`EntityRegistry.cpp`](../../../src/Entity/EntityRegistry.cpp) (`resolveElementToRoots`) to project clock frame indices `0..F-1` as raw flat array indices onto sparse/ragged column `DataContainer`s (`slots 1..k`). On ragged `DerivedFromSource` with `>1` entry/frame, `AffineBijection1To1(numRows())` misaligns flat element indices, and [`TimeIndexExtractor.cpp`](../../../src/DataManager/utils/TimeIndexExtractor.cpp) drops `RaggedAnalogTimeSeries`/`TensorData`, emits duplicate start timestamps on `Overlapping` intervals, calls `events->getStoredEvent(i)` without guarding `!events->storesRelativeTimes()` (throwing `std::runtime_error`), and materializes an $O(N)$ `analog->getTimeSeries()` vector copy instead of sharing `TimeIndexStorage`. | Always set `mapping_input_slot = 0U` on `"TensorDesign"` `OpOutputEdge`s: emit `PiecewiseRunMap{}` (empty element map) for `RowType::TimeFrame` (where slot `0` is a `TimeFrameClock`), `TimeGroupedMapping` (`AllToOneByTime`) for ragged `DerivedFromSource`, and `PiecewiseRunMap` when `Overlapping` interval starts deduplicate; upgrade `TimeIndexResult` to carry `std::shared_ptr<TimeIndexStorage>` ($O(1)$ zero-copy on `AnalogTimeSeries` and `TimeFrameIndex`-backed `TensorData`), support `RaggedAnalogTimeSeries`, and guard `!events->storesRelativeTimes()`. |
| **B5** | **Adjoint `row_pipeline_json` stencil inversion, serial-vs-parallel column stencil sum, & split-brain `CompiledShadowDag`** | [`TensorDesignBuilder.cpp`](../../../src/TensorDesign/TensorDesignBuilder.cpp) (`computeTensorDesignStencil`) applies data-pipeline stencil signs to `row_pipeline_json` (`ShiftDigitalEventSeries(+10)` shifts the *row query* into the future, requiring `past_extent <-> future_extent` swap) and sums parallel columns with `composeCouplingStencils` (`+`) instead of envelope `max`; `registerDesignedTensor` collides `pipeline_value_bindings` edges onto `slot_idx = c + 1`; and [`CompiledShadowDag.cpp`](../../../src/Diagnostics/ShadowDag/CompiledShadowDag.cpp) duplicates ~270 lines of `TensorDesign` execution while rejecting `row_pipeline_json` and `pipeline_value_bindings`. | Swap `WindowStencil` `past_extent <-> future_extent` for query-side shifts in `row_pipeline_json`, combine parallel columns via `unionCouplingStencils` (`max` envelope), assign distinct binding slots (`columns.size() + 1 + b`), and extract `CompiledTensorDesignPlan` in `src/TensorDesign/` shared by `TensorDesignBuilder` and `CompiledShadowDag`. |

```mermaid
flowchart LR
    subgraph Prod["Tier-2 Production Consolidation (Zero Tier-0/1 Edits)"]
        TCB["TensorColumnBuilders\n(Immutable row geometry,\nClockTicks cross-clock sampling,\ndynamic EntityId value bindings)"]
        CTDP["CompiledTensorDesignPlan\n(Single IPayloadProvider engine\nwith row_pipeline_json &\npipeline_value_bindings)"]
        TDB["TensorDesignBuilder +\nBuildTensorDesign\n(Exact slot-0 mapping,\nadjoint row stencils,\nnon-colliding binding slots)"]
        CSD["Diagnostics::CompiledShadowDag\n(Delegates to CompiledTensorDesignPlan;\ndeletes ~270-LOC duplicate evaluator)"]
    end

    subgraph Fuzz["Shared Test & Dual-Engine Fuzzing (Zero src/ Hooks)"]
        FIX["tests/shared/stochastic/\nTensorDesignFuzzFixtures\n(All RowTypes x multi-clock x\nTransformsV2 recipes + invariants)"]
        GFT["Google FuzzTest\nfuzz_tensor_design_registry\n(Typed domain + mutated JSON\n+ materializeFlat / RenameData)"]
        SO["ShadowOracle v2\ntest_entity_state_machine\n(BuildTensorDesign in 32-cmd loop +\nLaws M1 & M2 multi-input verifier)"]
    end

    TCB --> CTDP
    CTDP --> TDB
    CTDP --> CSD
    TDB --> FIX
    FIX --> GFT
    FIX --> SO
```

---

## 2. Architectural Design (Parnas + LLVM + Google)

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/core/` & `extension/gatherResult/`):**
    * `TransformPipeline`, `TypeChainResolver`, and `GatherPipelineExecutor` own static pipeline step-name extraction (`TransformPipeline::getStepNames()`), data-free `pipelineProducesFloat(input_type, pipeline)` resolution, and canonical interval-gather / float-reduction compatibility queries (`supportsIntervalGather`, `reductionElementTypeForContainer`, `isFloatCompatibleReductionOutput`).
    * `TensorColumnBuilders.{hpp,cpp}` owns per-column lazy `ColumnProviderFn` closures over `IPayloadProvider`, zero-copy `(TimeIndexStorage, row_time_frame)` bulk row sampling (fast index-space bulk copy/scan on matching clocks; on-the-fly physical `ClockTicks` preceding-sample alignment across heterogeneous clocks), immutable row-interval snapshots, and dynamic `EntityId`-bound `PipelineValueStore` row evaluation.
    * `TensorColumnInvalidation.{hpp,cpp}` owns `DataManager` `ObserverData` → `LazyInvalidationRelay` multi-source-per-column subscription and deterministic callback teardown (`0` `TransformPipeline` or `GatherResult` coupling).
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):** Owns `CompiledTensorDesignPlan` (the **single** `IPayloadProvider`-backed compiler/evaluator for all `RowType`s, `row_pipeline_json`, `pipeline_value_bindings`, and cross-clock `ClockTicks` alignment), `TensorDesignBuilder` (JSON/preset expansion, lazy `TensorData` assembly, exact slot-0 `MappingDescriptor` + adjoint/parallel `CouplingStencil` `OpNode` commitment), `BuiltInPresets` store-key normalization, and static `BuildTensorDesign` sub-payload registration into `commands::registerCommandSubPayloadValidator` (`Commands/Core/Validation.hpp`, preserving zero dependency between `TensorDesign` and Tier-2c `JsonPipeline`).
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp`):** Delegates `"TensorDesign"` `OpNode` compilation and `OverlayPayloadProvider` replay to `TensorDesign::CompiledTensorDesignPlan`, retiring its private ~270-line duplicate evaluator while keeping subgraph DFS and `OverlayPayloadProvider` orchestration internal to `Diagnostics`.
  * **Test & Fuzz Harnesses (`Test` — `tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`, `tests/Entity/oracle_v2/`):**
    * `TensorDesignFuzzFixtures` owns framework-agnostic `TensorDesignSpec` synthesis across all `RowType`s, multi-rate & derived/linear/stub clocks, `TransformsV2` column/row pipelines, presets, and lazy-vs-eager invariant verification so Google `FuzzTest` and `ShadowOracle` v2 share one generator with zero duplicated compatibility rules.
    * `test_entity_state_machine` (`oracle_v2`) owns `BuildTensorDesign` enrollment in `CommandFuzzCatalog` (`32 / 32` registered commands, alongside `DeclareTimeFrame`, `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, and `CreateMaxValueTimeFrame`) and multi-input counterfactual lineage verification (`Laws M1 & M2`) in `MetamorphicLineageVerifier` (filtering direct `"TensorDesign"` edges by `OpInputKind::DataContainer` so derived `TimeFrameClock` edges are never misinterpreted as `DataContainer` payloads).
* **Cohesion & Non-Overlap with Parallel [`JsonConfigLoading` Refactor (`json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md):**
  * **Acyclic Tier-2 CMake Boundary:** `TensorDesign` (`Tier 2b`) links `DataManager`, `TransformsV2`, `Commands`, and `TensorData` with **zero** dependency on `JsonConfigLoading` / `src/JsonPipeline/` (`Tier 2c`), and Phases 1–4 touch zero files modified by IO Phases 2–4.
  * **0-Frame `DeclareTimeFrame` Stub & Derived-Clock Invariants:** `TensorDesignBuilder` cleanly rejects 0-frame `DeclareTimeFrame` stubs on `RowType::TimeFrame` (`std::nullopt`) and returns `NaN` columns on 0-frame column clocks. Note for `DerivedTimeFrame.cpp`: `createDerivedTimeFrame(intervals)` on an `Overlapping` `DigitalIntervalSeries` with `edge = END` must enforce monotonic non-decreasing `ClockTicks` (rejecting or sorting inverted interval ends) so `TimeFrame::resolveIndexAtTime` / `getIndexAtTime` `lower_bound` invariants hold across all cross-clock consumers.
* **Non-Goals / Forbidden Knowledge:**
  * **Zero edits** to `Tier 0` (`ParameterSchema`, `TimeFrame`, `DataTypeEnum`) or `Tier 1` (`Entity`, `TensorData`, `DigitalTimeSeries`, `LazyColumnTensorStorage`); **`0 B`** per-element memory delta on hot SoA buffers.
  * **Zero test/fuzz enums, flags, or contract structs** inside `src/TensorDesign/`, `src/TransformsV2/`, or `src/Diagnostics/` (Mandatory Stop-Rule #1).
  * `TensorDesign` remains `100%` unaware of `Diagnostics`, `PropagatedUncertainty`, and Qt (`Tier 3`).

### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Tier 0` & `Tier 1` (`Entity`, `TensorData`, etc.) | `0–1` | `None` (`0 B` memory delta) | `None` | **Zero** Tier-0/1 rebuild |
| `DataManager` | `Tier 2` | **MODIFY:** `utils/TimeIndexExtractor.hpp` (`TimeIndexResult` carries zero-copy `std::shared_ptr<TimeIndexStorage>` + `indices()` helper); `TimeIndexExtractor.cpp` adds `RaggedAnalog`, `Tensor`, sorted-unique `Overlapping` interval starts, & `!storesRelativeTimes()` guard (plus monotonic tick guard in `utils/DerivedTimeFrame.cpp` for `Overlapping` `edge = END`) | `None` | `TimeIndexExtractor.cpp` + `2` callers (`TensorDesignBuilder.cpp`, `TensorDesigner.cpp`) |
| `TransformsV2` | `Tier 2` | **NEW:** `core/TensorColumnInvalidation.hpp` (multi-entity per-column `buildInvalidationWiringFnForColumnEntities`, split out of `TensorColumnBuilders`)<br>**MODIFY:** `core/TensorColumnBuilders.hpp` (shared `(TimeIndexStorage, row_time_frame)` bulk row overloads), `core/TransformPipeline.hpp` (`getStepNames()`), `core/TypeChainResolver.hpp` (`resolvePipelineTypeChain`, `pipelineProducesFloat`), `extension/gatherResult/GatherPipelineExecutor.hpp` (`supportsIntervalGather`, `reductionElementTypeForContainer`, `isFloatCompatibleReductionOutput`) | `None` | `TransformsV2` + `TensorDesign` |
| `TensorDesign` | `Tier 2` | **NEW:** `CompiledTensorDesignPlan.hpp` (`IPayloadProvider` + `EntityId` compiled plan)<br>**MODIFY:** `Presets/BuiltInPresets.cpp`, `TensorDesignBuilder.cpp`, `register_tensordesign_commands.cpp` (`commands::registerCommandSubPayloadValidator("BuildTensorDesign", ...)`, `0` `.hpp` delta) | `None` (already links `DataManager`, `TransformsV2`, `Commands`, `TensorData`; `0` `JsonPipeline` link) | `TensorDesign` + `Diagnostics` + `TableDesignerWidget` |
| `Diagnostics` | `Tier 2` | `None` (`ShadowDag/CompiledShadowDag.cpp` replaces internal `CompiledTensorDesignNode` with `CompiledTensorDesignPlan`) | `None` (already links `PRIVATE WhiskerToolbox::TensorDesign`) | `1` `.cpp` file (`CompiledShadowDag.cpp`) |
| `fuzz_tensor_design_registry` | `Test` | Consumes **NEW** `tests/shared/stochastic/TensorDesignFuzzFixtures.hpp` + `PipelineFuzzFixtures.hpp` | `None` (compiles `StochasticDataBuilders.cpp`, `SchemaParamSynthesizer.cpp`, `PipelineFuzzFixtures.cpp`, `TensorDesignFuzzFixtures.cpp`) | Single leaf fuzz binary |
| `test_entity_state_machine` | `Test` | **MODIFY:** `oracle_v2/CommandFuzzCatalog.hpp`, `oracle_v2/ScratchPipelineSynthesizer.hpp`, `oracle_v2/MetamorphicLineageVerifier.hpp`<br>**NEW:** `oracle_v2/TensorDesignFuzzCoverage.test.cpp` + shared `TensorDesignFuzzFixtures.hpp` | `None` (already links `WhiskerToolbox::TensorDesign` and `--whole-archive TransformsV2`) | Single leaf test binary |

* **DAG & Memory Check:** `Tier 2 -> Tier 1 -> Tier 0` strictly downward; `0` `tests/` vocabulary in `src/`; `0 B` per-element data-object impact.

### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/DataManager/utils/TimeIndexExtractor.hpp
// Shares TimeIndexStorage directly in O(1) on AnalogTimeSeries and TimeFrameIndex-backed TensorData
// (eliminating O(N) analog->getTimeSeries() allocations on UI selection and TensorDesign builds).
struct TimeIndexResult {
    std::shared_ptr<TimeIndexStorage> time_storage;
    std::shared_ptr<TimeFrame> time_frame;

    [[nodiscard]] bool empty() const noexcept { return !time_storage || time_storage->size() == 0U; }
    [[nodiscard]] std::size_t size() const noexcept { return time_storage ? time_storage->size() : 0U; }
    [[nodiscard]] std::vector<TimeFrameIndex> indices() const {
        return time_storage ? time_storage->getAllTimeIndices() : std::vector<TimeFrameIndex>{};
    }
};


// MODIFY: src/TransformsV2/core/TypeChainResolver.hpp & extension/gatherResult/GatherPipelineExecutor.hpp
// Hoists static pipeline float-output & interval-gather type validation out of TensorColumnBuilders.cpp
// so TypeChainResolver and GatherPipelineExecutor serve as a single source of truth.
namespace Neuralyzer::Gather {
[[nodiscard]] std::optional<std::type_index> reductionElementTypeForContainer(std::type_index container_type) noexcept;
[[nodiscard]] bool supportsIntervalGather(std::type_index container_type) noexcept;
[[nodiscard]] bool isFloatCompatibleReductionOutput(std::type_index output_type) noexcept;
} // namespace Neuralyzer::Gather

namespace Neuralyzer::Transforms::V2 {
[[nodiscard]] TypeChainResult resolvePipelineTypeChain(std::type_index input_container_type, TransformPipeline const & pipeline);
[[nodiscard]] bool pipelineProducesFloat(std::type_index input_container_type, TransformPipeline const & pipeline);
} // namespace Neuralyzer::Transforms::V2


// NEW: src/TransformsV2/core/TensorColumnInvalidation.hpp
// Standalone DataManager ObserverData -> LazyInvalidationRelay wiring (0 pipeline execution coupling).
namespace Neuralyzer::TensorBuilders {
[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFnForColumnEntities(
        DataManager & dm,
        std::span<std::vector<EntityId> const> per_column_source_ids);
[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFnForEntities(
        DataManager & dm,
        std::span<EntityId const> source_ids);
[[nodiscard]] InvalidationWiringFn buildInvalidationWiringFn(
        DataManager & dm,
        std::vector<std::string> const & source_keys);
} // namespace Neuralyzer::TensorBuilders


// MODIFY: src/TransformsV2/core/TensorColumnBuilders.hpp
// Shares RowDescriptor's TimeIndexStorage (16 B DenseTimeIndexStorage on TimeFrame rows) paired
// with row_time_frame across all lazy column closures: O(N) bulk index-space copy/merge when row
// and output share a TimeFrame, or on-the-fly physical ClockTicks preceding-sample lookup within
// [first_tick, last_tick] across heterogeneous clocks (quiet NaN out of range).
class TimeFrame;
class TimeIndexStorage;

namespace Neuralyzer::TensorBuilders {

[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityId source_id,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline);

[[nodiscard]] std::expected<ColumnProviderFn, Transforms::V2::PipelineError>
buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals);

} // namespace Neuralyzer::TensorBuilders


// NEW: src/TensorDesign/CompiledTensorDesignPlan.hpp
// Single canonical IPayloadProvider-backed TensorDesign compiler/evaluator shared by
// TensorDesignBuilder (lazy & materialized) and Diagnostics::CompiledShadowDag (eliminating
// CompiledShadowDag.cpp's duplicate evaluator while supporting all RowTypes, row_pipeline_json,
// pipeline_value_bindings, and physical ClockTicks cross-clock alignment).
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
#include <vector>

class DataManager;
class EntityRegistry;
class IPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

/// Pre-resolved provenance & dependency metadata emitted alongside a compiled plan.
struct ResolvedTensorDesignProvenance {
    std::vector<Entity::Lineage::OpInputEdge> input_edges;
    std::vector<std::vector<EntityId>> per_column_observed_entities;
    Entity::Lineage::MappingDescriptor row_mapping{Entity::Lineage::PiecewiseRunMap{}};
    Entity::Lineage::CouplingStencil composed_stencil{Entity::Lineage::PointwiseCoupling{}};
    std::uint16_t mapping_input_slot = 0U; ///< Always slot 0 (never kAllElementInputSlots)
};

class CompiledTensorDesignPlan {
public:
    /// Compile and validate a `TensorDesignSpec` against live `DataManager` keys.
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromSpec(DataManager const & dm, TensorDesignSpec const & spec);

    /// Compile from a recorded `"TensorDesign"` `OpNode` using versioned `OpInputEdge` slots
    /// (immune to post-commit `RenameData` / `RenameTimeFrame` during shadow replay).
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromOpNode(
            Entity::Lineage::OpNode const & op,
            IPayloadProvider const & base_payloads);

    /// Assemble a lazy-column `TensorData` bound to @p payloads (with optional `DataManager`
    /// observer invalidation wiring when @p dm_for_observers != nullptr).
    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            DataManager * dm_for_observers = nullptr) const;

    /// Evaluate all columns immediately into contiguous 2D `ArmadilloTensorStorage` against @p payloads
    /// (allocates zero `EntityRegistry` slots; used by `CompiledShadowDag` & counterfactual replay).
    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateMaterialized(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) const;

    [[nodiscard]] ResolvedTensorDesignProvenance const & provenance() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl const> _impl;
};

/// Adjoint-aware temporal `CouplingStencil` extractor for `TensorDesignSpec`:
/// - `pipeline_json` uses forward data stencils;
/// - `row_pipeline_json` swaps `past_extent <-> future_extent` on query-side shifts;
/// - parallel columns combine via envelope union (`max` extents) rather than serial addition.
[[nodiscard]] Entity::Lineage::CouplingStencil computeTensorDesignStencil(
        TensorDesignSpec const & spec);

} // namespace Neuralyzer::TensorDesign

#endif // NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP


// NEW: tests/shared/stochastic/TensorDesignFuzzFixtures.hpp
// Framework-agnostic TensorDesignSpec decoder, JSON seed collector, and lazy/eager/cross-clock
// invariant verifier shared by Google FuzzTest and ShadowOracle v2 (0 Catch2 / GTest dependency).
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

struct FuzzColumnRecipeSpec {
    std::uint8_t source_slot_selector = 0;
    std::uint8_t mode_selector = 0; ///< Pipeline, RangeReduction, IntervalProperty, Preset, or Binding
    std::uint8_t row_modifier_selector = 0;
    std::int16_t window_pre = 0;
    std::int16_t window_post = 0;
    bool allow_incompatible_recipe = false; ///< Controlled negative fuzzing of row x column rejections
    std::vector<FuzzStepSpec> pipeline_steps;
    std::uint16_t reduction_selector = 0;
    std::vector<double> reduction_knobs;
};

struct FuzzTensorDesignWorkspaceSpec {
    std::uint8_t primary_clock_mode = 0;
    std::uint8_t secondary_clock_mode = 3; ///< Heterogeneous rate/offset TimeFrame for cross-clock fuzzing
    std::vector<FuzzContainerSpec> containers;
};

struct FuzzTensorDesignInput {
    std::uint8_t row_type_selector = 0; ///< Covers Interval, Timestamp, DerivedFromSource, TimeFrame, + negative Ordinal/None
    std::uint8_t row_source_selector = 0;
    bool explicit_output_time_key = false;
    std::vector<FuzzColumnRecipeSpec> columns;
};

void populateFuzzTensorDesignWorkspace(
        DataManager & dm,
        FuzzTensorDesignWorkspaceSpec const & ws_spec);

[[nodiscard]] TensorDesign::TensorDesignSpec decodeFuzzTensorDesignSpec(
        DataManager & dm,
        FuzzTensorDesignInput const & input);

[[nodiscard]] std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>>
collectTensorDesignJsonSeeds();

[[nodiscard]] std::optional<std::string> verifyDesignedTensorInvariants(
        DataManager & dm,
        TensorDesign::TensorDesignSpec const & spec,
        TensorData & lazy_tensor);

} // namespace Neuralyzer::TestStochastic

#endif // NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP


// MODIFY: tests/Entity/oracle_v2/CommandFuzzCatalog.hpp
namespace Neuralyzer::Entity::OracleV2 {
/// Idempotently registers core (including DeclareTimeFrame & Create*TimeFrame), DataSynthesizer,
/// TransformsV2, and TensorDesign commands so CommandRegistry completeness gates cover 32 / 32 commands.
void registerAllEnrolledCommandLibraries();
} // namespace Neuralyzer::Entity::OracleV2


// MODIFY: tests/Entity/oracle_v2/ScratchPipelineSynthesizer.hpp
namespace Neuralyzer::Entity::OracleV2 {
[[nodiscard]] std::string synthesizeBuildTensorDesignCommandJson(
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double negative_fault_probability);
} // namespace Neuralyzer::Entity::OracleV2


// MODIFY: tests/Entity/oracle_v2/MetamorphicLineageVerifier.hpp
namespace Neuralyzer::Entity::OracleV2 {
/// Counterfactual Laws M1 & M2 verifier for hosted multi-input `"TensorDesign"` `OpNode`s:
/// audits slot-0 row-source provenance (`resolveElementToRoots` + `resolveInfluenceWindow`) and
/// every direct `OpInputKind::DataContainer` input (skipping `OpInputKind::TimeFrameClock` edges,
/// including `CreateDerivedTimeFrame` / `CreateMaxValueTimeFrame` derived clocks) via unbound
/// `CompiledTensorDesignPlan::evaluateMaterialized` over `OverlayPayloadProvider` (`0` new slots).
[[nodiscard]] MetamorphicVerificationReport verifyTensorDesignMetamorphicLineage(
        DataManager const & dm,
        EntityId designed_tensor_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_rows = 16U);
} // namespace Neuralyzer::Entity::OracleV2
```

### 4. Alternatives Considered
* **Lazy Interval-Row Mutation Safety (`Bug B1`):**
  * *Selected:* Snapshot row intervals into an unbound detached `DigitalIntervalSeries` at `TensorData` build time (matching `RowDescriptor`, `RowType::Timestamp`, and `RowType::DerivedFromSource`, which all freeze row geometry at tensor construction; `0` Tier-1 edits; `0` exceptions).
  * *Rejected:* Dynamically resizing `LazyColumnTensorStorage::_num_rows` and `TensorData::_rows` when an upstream `DigitalIntervalSeries` mutates in place (breaks `TensorData` shape invariants, desynchronizes cached vs. uncached columns, and requires upward observer hooks inside Tier-1 `TensorData`).
* **Time-Indexed Row Representation & Cross-Clock Sampling (`Bug B2`):**
  * *Selected:* Pair `std::shared_ptr<TimeIndexStorage const>` (the exact storage owned by `RowDescriptor::fromTimeIndices`, e.g., `16 B` `DenseTimeIndexStorage` on `RowType::TimeFrame`) with `std::shared_ptr<TimeFrame const> row_time_frame` inside a single `buildPipelineColumnProvider` / `buildProviderFromRecipe` engine—evaluating same-clock columns directly in bulk index space ($O(N)$ contiguous copy or $O(N + M)$ sorted scan, `0` `ClockTicks` binary searches) and translating to physical `ClockTicks` on the fly only when `row_time_frame != output_tf` (`0` duplicated builder overloads).
  * *Rejected:* Eagerly materializing `std::vector<ClockTicks>` row vectors and introducing a parallel `*AtClockTicks` / `*AtClockOffset` overload family (allocates $O(K \cdot N)$ redundant `ClockTicks` buffers across $K$ column closures on million-row `TimeFrame` tensors, degrades same-clock bulk evaluation to $O(N \log N)$ per-row `ClockTicks` binary searches, and duplicates builder validation/closure logic).
* **`RowType::TimeFrame` Provenance Representation (`Bug B4`):**
  * *Selected:* Always bind `"TensorDesign"` `OpOutputEdge::mapping_input_slot = 0U` with an empty `PiecewiseRunMap{}` when `row_type == RowType::TimeFrame` (where slot `0` is `OpInputKind::TimeFrameClock`, so `resolveElementToRoots` claims zero bogus flat-array indices on column `DataContainer`s while `resolveInfluenceWindow` still dilates `ClockTicksWindow` across all column `DataContainer` inputs).
  * *Rejected:* Adding a new sentinel or special-case `"TensorDesign"` branching inside Tier-1 `EntityRegistry.cpp` (violates Mandatory Stop-Rule #3 when `mapping_input_slot = 0U` + `PiecewiseRunMap{}` already expresses it exactingly).
* **Shadow Replay & Counterfactual Oracle Execution (`Bug B5`):**
  * *Selected:* Extract `CompiledTensorDesignPlan` inside `src/TensorDesign/` over `IPayloadProvider` and reuse it across `TensorDesignBuilder`, `Diagnostics::CompiledShadowDag`, and `MetamorphicLineageVerifier`.
  * *Rejected:* Patching `row_pipeline_json`, `pipeline_value_bindings`, and cross-clock `ClockTicks` logic independently into both `TensorDesignBuilder.cpp` and `CompiledShadowDag.cpp` (perpetuates 270+ lines of divergent duplicate evaluation code right before `RowType::EntityId` and `peri_event_time_grid` land).

---

## 3. Phased Execution Checklist & Verification Gates

### Phase 1: `TensorColumnBuilders` & Row-Extraction Bug Fixes (`Bugs B1, B2, B3, B4-partial`)
- [x] **Immutable Row-Interval Snapshot (`B1`):** Update `buildRowContext` / `TensorColumnBuilders` so `RowType::Interval` constructs an unbound detached `DigitalIntervalSeries` snapshot (preserving `IntervalLayout` and a non-null `TimeFrame` whenever bound, with index-space fallback on unbound `interval_property` and `PipelineError` guards when `TimeFrame` is missing on gather inputs) shared uniformly by `RowDescriptor` and all column providers.
- [x] **Shared `(TimeIndexStorage, TimeFrame)` Bulk Row Sampling & `TensorColumnBuilders` Modularization (`B2`):** Hoist `TransformPipeline::getStepNames()`, `TypeChainResolver::pipelineProducesFloat`, and `GatherPipelineExecutor` gather/reduction type traits into `TransformsV2`; split `DataManager` observer wiring into `TensorColumnInvalidation.{hpp,cpp}` (`buildInvalidationWiringFnForColumnEntities`); and unify `TensorColumnBuilders` + `TensorDesignBuilder` on shared `(std::shared_ptr<TimeIndexStorage const>, row_time_frame)` (`createDenseFromZero` on `RowType::TimeFrame`, deleting `sampleTimesToTimeFrameIndices`, fast index-space bulk copy/scan on matching clocks, and on-the-fly physical `ClockTicks` preceding-sample lookup with pre-/post-recording `NaN` bounds across heterogeneous clocks).
- [x] **Dynamic `EntityId`-Bound `pipeline_value_bindings` & Multi-Source Invalidation (`B3`):** Pre-resolve binding sources to `EntityId`s, re-evaluate `PipelineValueStore`s inside `ColumnProviderFn` via `IPayloadProvider`, wire `buildInvalidationWiringFnForColumnEntities` across `[source_id, binding_ids...]`, and fix empty `store_key` fallback via `bindingStoreKey(args)` in `BuiltInPresets.cpp` (plus `row_source.data_key` fallback for `bind_interval_start` in `expandPresetColumns`).
- [ ] **`DerivedFromSource` & Derived-Clock Completeness (`B4-partial`):** Upgrade `TimeIndexResult` (`TimeIndexExtractor.{hpp,cpp}`) to carry zero-copy `std::shared_ptr<TimeIndexStorage>` ($O(1)$ on `AnalogTimeSeries` and `RowType::TimeFrameIndex` `TensorData`), extend extraction to `RaggedAnalogTimeSeries` and `TensorData` (`RowType::TimeFrameIndex` & `RowType::Interval`), guard `!events->storesRelativeTimes()` (returning `{}` without throwing), deduplicate sorted `interval.start` timestamps on `Overlapping` `DigitalIntervalSeries`, and enforce monotonic non-decreasing `ClockTicks` on `createDerivedTimeFrame(intervals)` (`DerivedTimeFrame.cpp`, e.g., `Overlapping` `edge = END`).
- [ ] **Gate 1:** Add colocated Catch2 regression tests in `tests/TensorDesign/test_tensor_design_builder.cpp` (and `TimeIndexExtractor.test.cpp` / `DerivedTimeFrame` tests) covering live interval mutation (`AddInterval`/`DeleteByEntityIds`) before/after lazy materialization (`0` exceptions), cross-clock `30 Hz -> 30 kHz` `Timestamp`/`DerivedFromSource`/`TimeFrame` columns (plus 0-frame `DeclareTimeFrame` stub rejection), `RenameData` + Mode-2 `InPlaceRevision` invalidation on `pipeline_value_bindings` sources, omitted `store_key` on `trial_relative_event_count`, relative-time `DigitalEventSeries` / `RaggedAnalogTimeSeries` / `TensorData` `DerivedFromSource`, and non-monotonic `Overlapping` `edge = END` `createDerivedTimeFrame` rejection. Run `arch-reviewer`, `clang-format`, `run-clang-tidy`, and `ctest -R "TensorDesign|DataManager"`.

### Phase 2: `CompiledTensorDesignPlan` Unification & Provenance/Stencil Repair (`Bugs B4, B5`)
- [ ] **Extract `CompiledTensorDesignPlan` (`src/TensorDesign/CompiledTensorDesignPlan.{hpp,cpp}`):** Route `TensorDesignBuilder` (`buildTensor`, `registerDesignedTensor`) and `Diagnostics::CompiledShadowDag` through `CompiledTensorDesignPlan` (deleting `CompiledShadowDag.cpp`'s ~270-line duplicate evaluator and unlocking `row_pipeline_json` + `pipeline_value_bindings` in `PropagateUncertainty`), and register a static `"BuildTensorDesign"` sub-payload validator via `commands::registerCommandSubPayloadValidator` in `register_tensordesign_commands.cpp` (`0` `JsonPipeline -> TensorDesign` coupling; hook into `JsonPipelineValidator.cpp` only after IO Phase 3a moves `src/JsonPipeline/` to avoid parallel-branch merge conflicts).
- [ ] **Exact `"TensorDesign"` `OpNode` Slots, Mappings, & Adjoint Stencils (`B4, B5`):**
  - Set `mapping_input_slot = 0U` on all `"TensorDesign"` outputs (`PiecewiseRunMap{}` for `RowType::TimeFrame`, `TimeGroupedMapping` for multi-entry ragged `DerivedFromSource`, `PiecewiseRunMap` for deduplicated `Overlapping` interval starts, `AffineBijection1To1` otherwise).
  - Assign distinct `OpInputEdge::input_slot_idx` values (`1..C` for primary column `source_key`s, `C + 1..C + B` for `pipeline_value_bindings` sources) recorded deterministically for `compileFromOpNode`.
  - Fix `computeTensorDesignStencil` to swap `past_extent <-> future_extent` on query-side `row_pipeline_json` shifts and union parallel column stencils via `max` envelope.
- [ ] **Gate 2:** Add unit tests verifying `resolveElementToRoots` on `RowType::TimeFrame` + sparse `PointData` (`0` out-of-bounds flat indices), ragged multi-point `DerivedFromSource` `TimeGroupedMapping`, adjoint `ShiftDigitalEventSeries(+5)` `row_pipeline_json` `resolveInfluenceWindow`, and `CompiledShadowDag` / `PropagateUncertainty` replay over `whisker_contact_feature_table`. Run `arch-reviewer`, `run-clang-tidy`, and `ctest -R "TensorDesign|Diagnostics|Entity"`.

### Phase 3: Shared `TensorDesignFuzzFixtures` & Coverage-Guided Google `FuzzTest`
- [ ] **Implement `tests/shared/stochastic/TensorDesignFuzzFixtures.{hpp,cpp}`:** Multi-clock workspace builder (`primary_clock_mode`, `secondary_clock_mode`), multi-row-type `TensorDesignSpec` decoder (`Interval`, `Timestamp`, `DerivedFromSource`, `TimeFrame`, plus controlled negative `Ordinal`/`None` and incompatible row×column recipes), full preset/row-type JSON seed collector, and `verifyDesignedTensorInvariants` (forcing `getColumn(c)` + `materializeFlat()`, verifying `RowDescriptor`, checking lazy vs. eager `materialize()` bitwise equality, and verifying post-`RenameData` cache re-evaluation).
- [ ] **Upgrade `tests/fuzz/integration/TensorDesign/fuzz_tensor_design_registry.cpp`:** Keep fast preset smoke coverage while adding `FuzzTypedTensorDesignExecution` and `FuzzArbitraryTensorDesignJson` (`.WithSeeds(collectTensorDesignJsonSeeds)`).
- [ ] **Gate 3:** Build `fuzz_tensor_design_registry`, run `ctest -R fuzz_tensor_design_registry` + `python3 tools/ci/run_nightly_fuzz.py --stage fuzztest --fuzz-filter fuzz_tensor_design_registry --profile smoke` + a `60 s` local coverage-guided mutation burn, and verify `run-clang-tidy` (`0` warnings).

### Phase 4: `ShadowOracle` v2 `BuildTensorDesign` Enrollment & Multi-Input Metamorphic Lineage (`Laws M1 & M2`)
- [ ] **Enroll `BuildTensorDesign` in `CommandFuzzCatalog` & `RegistryCommandFuzzer` (`32 / 32` commands):** Add `registerAllEnrolledCommandLibraries()` (calling `register_tensordesign_commands()` alongside the 4 IO `TimeFrame` commands `DeclareTimeFrame`, `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, and `CreateMaxValueTimeFrame`), register `BuildTensorDesign` in `CommandFuzzCatalog.cpp` (`IdentityContract::DerivedTransformMapping`, `ContractScopeKind::DerivedOutput`, `primary_key_field = "output_key"`, plus JSON-embedded `tensor_key` fallback in `resolveCommandContract`), and implement `synthesizeBuildTensorDesignCommandJson` in `ScratchPipelineSynthesizer.cpp` reusing `TensorDesignFuzzFixtures`.
- [ ] **Multi-Input `verifyTensorDesignMetamorphicLineage` & `TensorDesignFuzzCoverage.test.cpp`:** Implement `verifyTensorDesignMetamorphicLineage` in `MetamorphicLineageVerifier.cpp` checking `Laws M1 & M2` across slot-0 row sources and direct `OpInputKind::DataContainer` column/binding edges (skipping `OpInputKind::TimeFrameClock` edges, including `CreateDerivedTimeFrame` / `CreateMaxValueTimeFrame` derived clocks) via `OverlayPayloadProvider` + `CompiledTensorDesignPlan::evaluateMaterialized` (`0` `EntityRegistry` allocations), add `tests/Entity/oracle_v2/TensorDesignFuzzCoverage.test.cpp` (fault-injection gates + exhaustive row-type × preset sweep + derived/linear/stub-clock coverage + multi-threaded `WT_FUZZ_*`-scaled Swarm fuzzer), and enroll the suite in `tools/ci/run_nightly_fuzz.py` `SHADOW_ORACLE_SUITES`.
- [ ] **Gate 4 & Docs Sync:** Run `test_entity_state_machine` (`1,000`-seed `RegistryCommandFuzzer` + `TensorDesignFuzzCoverage` under ASan), `python3 tools/ci/run_nightly_fuzz.py --profile smoke`, `run-clang-tidy`, and update `docs/developer/TensorDesign/TensorDesignBuilder.qmd`, `docs/developer/fuzz/fuzzing.qmd`, and `docs/developer/Entity/shadow_oracle_v2_roadmap.md` (trimming completed `[STANDALONE-PREREQ]` items on merge).

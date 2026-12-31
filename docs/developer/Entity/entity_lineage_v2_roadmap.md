# Entity & Lineage System v2 — Active Roadmap (`Track B Phase 6`)

> **Status:** **Track A (`Phases 0–3`), `ShadowOracle` v2 `Phases S1–S3` (`27 / 27` commands + `ICommandObserver`), Command Observer `Phases C1–C4`, and Track B `Phases 4–5` (`IndexMappings`, `CouplingStencil`, `ProvenanceDag` `OpNode` arena, batched `TransformsV2`, command/undo `OpNode`s, `CloneData` + `CopyByEntityIds`, Mermaid/DOT/JSON DAG exporters, container-owned mutation receipts `Steps 5.4a–5.4d`, and zero-copy `owning*Span()` retirement/revision spans `Step 5.4e`) are 100% complete**; all completed design rationale and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Next Entry Points:**
> 1. **Track B `Phase 6A` (`DataObject`-First Consolidation Ahead of `Diagnostics` Levels 2–4 — `🟢 Active Next Here`):** `EntityRegistry::findConsumerOps`, `AxisScale` on `TensorData` *(building on **shipped `TensorDesign` v2** — [`CompiledTensorDesignPlan.qmd`](../TensorDesign/CompiledTensorDesignPlan.qmd) / [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md))*, windowed `[N, K]` block reductions (`WindowedBlockRegistry`: `EventHistogramTensor`, `AnalogGridTensor`), and one-module-per-commit Tier-2 `TransformsV2` rate/smoothing/filtering/ACF/interval-trim/subdivision transforms (retiring bespoke non-`DataObject` `RateEstimate` / `PerTrialData` / `RateUncertainty` stubs with **zero** new Tier-2 CMake libraries, commands, or `OpNode` categories), co-executing with [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise-uncertaintystore-retirement--provenance-continuity) and [`ShadowOracle` `Phases S4.3–S5`](shadow_oracle_v2_roadmap.md#phase-s43-cross-module-command-completeness-multi-input-tensordesign-lineage--metamorphic-uncertainty-laws-u1u4). (`Phase 6B`—`TrialEvokedRateContrast` over shipped `GroupRole::ContainerCohort` `RowSourceKind::EntityGroup` + `TransformsV2::ResidualizeTensorByCondition` for `OpInputKind::ConditionFactor`—follows ahead of `Diagnostics` Level 5.)
> 2. **[Inspector & Viewer Widget Command-Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md)** (`Phases C1–C4` and `Phases W1–W3` are merged; `Phase W4` covers remaining commit-on-release canvas gestures and derived inference/transform writes)  
> **`[STANDALONE-PREREQ]` Tag (Preparatory Refactoring / Trim-on-Merge):** Except for `EntityRegistry::findConsumerOps`, all of `Phase 6A` below lives in `TensorData`, `DataManagerIO`, `TensorDesign/detail/`, and `TransformsV2` with **zero unfinished Entity/Lineage blockers** (`grep -rn "\[STANDALONE-PREREQ\]" docs/`). Trim each `[STANDALONE-PREREQ]` block out of this roadmap as soon as it merges.  
> **Canonical Module Docs:** [Entity Library (`index.qmd`)](index.qmd) · [ContainerIdentity (`ContainerIdentity.qmd`)](ContainerIdentity.qmd) · [EntityGroupManager v2 (`EntityGroupManager.qmd`)](EntityGroupManager.qmd) · [IPayloadProvider & Write Modes (`../DataManager/IPayloadProvider.qmd`)](../DataManager/IPayloadProvider.qmd) · [Identity & Ownership Commands (`../Commands/identity_commands.qmd`)](../Commands/identity_commands.qmd) · [Entity Invariant Checker (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [Diagnostics & Uncertainty Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md)

---

## 1. Active Architectural Guardrails & Complexity Targets

| Core Query | Target Complexity | Mechanism |
| :--- | :--- | :--- |
| **1. Identity, Ownership & Liveness**<br>*"Is `EntityId e` alive, which `ContainerEntity` owns it, and what is its physical `ClockTicks`?"* | **$O(1)$** (`0` hash lookups in Tier 1; `0 B` element timestamp duplication) | Direct-indexed 12-byte `EntitySlot` arena (`owner_or_meta_idx` $\to$ `ContainerMeta`) + `IPayloadProvider::resolveEntityClockTicks(EntityId)` joining container `findTimeByEntityId(e)` with `TimeFrame::getTimeAtIndex`. |
| **2. Modification & Revision Count**<br>*"Was `e` or container `C` modified, and is my cached view/edge stale?"* | **$O(1)$** (integer compare) | Unified 1-based `uint32_t edit_version` (`version()`) in `EntitySlot` & `ContainerIdentity`, plus `VersionedEntityId { EntityId, uint32_t }`. |
| **3. Transitive Lineage & Neighbor Coupling**<br>*"Across $M$ manipulations on $N = 200{,}000$ elements, what upstream entities/times affect output $y$?"* | **$O(M)$** (or $O(M \log K)$ for $K$ sparse outliers; **independent of $N$**) | SoA index shortcuts (`AffineBijection1To1`, `BitmaskSurvivor1To1` rank/select, `PiecewiseRunMap`, `TimeGroupedMapping`) + ~32-byte `CouplingStencil` + bipartite Merkle `OpNode` DAG in `EntityRegistry`. |

### Six Active Guardrails for Track B (`Phases 4–6`)

1. **Strict 4-Tier Downward DAG (`Tier 3 -> Tier 2 -> Tier 1 -> Tier 0`):**
   - `Tier 0` (`ParameterSchema`, `TimeFrame`, `DataTypeEnum`) is frozen against upper-tier domain/lineage/diagnostics additions.
   - `Tier 1` (`Entity`, `TensorData`, `RaggedTimeSeries`, `DigitalTimeSeries`, `AnalogTimeSeries`) never includes `DataManager`, `TransformsV2`, `Diagnostics`, Qt, or `<rfl/json.hpp>` in public `.hpp` files, and adds **`0 B`** per element to hot SoA payload arrays.
2. **Zero-Lock Unbound Replay & Single-Slot Detached Previews:**
   - Unbound `DataObject`s (`container_id == EntityId{0}`) emit **zero** `OpNode`s, acquire **zero** `EntityRegistry` locks, and allocate **zero** `EntitySlot`s across $K = 1{,}000$ `CompiledShadowDag` draws.
   - Interactive 60 FPS widget previews reuse **one** `ContainerEntity` (`bindDetachedPreview`), updating its terminal `OpNode` and `edit_version` in place (`0` new slots per slider drag).
3. **`ClockTicks` at Cross-Object Boundaries (`TimeFrameIndex` Strictly Internal — Enforced at Compile Time in Tier 1):**
   - All Tier-1 temporal `DataObject`s (`RaggedTimeSeries`, `DigitalEventSeries`, `DigitalIntervalSeries`, `AnalogTimeSeries`) and Tier-2 `GatherResult` (`ClockTicksViewableDataType`) enforce physical `ClockTicks` / `ClockTicksInterval` on public queries, `createView`, and mutators (naked `TimeFrameIndex` query/view/mutator overloads are privatized; `TimeIndexAndFrame` is retired). Cross-container alignment (`CouplingStencil` cross-clock dilation, `TensorDesign` peri-event presets, `GatherResult`, `GatherPipelineExecutor`, `CompiledTensorDesignPlan`) passes physical `ClockTicks` / `ClockTicksInterval` directly into target container `ClockTicks` queries (`getAtTime`, `getSpanAtTime`, `viewInRange`, `createView`; `NaN` across recording bounds/gaps) rather than converting externally into naked `TimeFrameIndex` values. *(Sub-frame `ClockTicks` linear interpolation on continuous `AnalogTimeSeries` is intentionally deferred until `Diagnostics Level 4` `ClockSyncJitterModel`.)*
4. **Three Explicit Write Modes & `ContainerOrigin::ManualInMemory` Protection:**
   - `NewContainer` (`Mode 1`), `InPlaceRevision` (`Mode 2`: defaults to `Mode 1` when `ContainerOrigin::ManualInMemory` would be clobbered without disk/generator backing), and `WholesaleReplacement` (`Mode 3`: clears `FileOrigin` / `GeneratorRecipe` on the replaced key).
5. **Pure, Exception-Free Transform Math & External Sidecar Policies:**
   - Transform kernels stay 100% pure and non-throwing (`Out = F(In, Params)` / `std::shared_ptr<OutContainer>(InContainer const &, Params const &, ComputeContext const &)`), while `TransformsV2` orchestration reports expected configuration/type mismatches via `std::expected<T, PipelineError>` without blanket `try/catch` blocks that would swallow STL programming exceptions under `ShadowOracle` (see [`PipelineError.qmd`](../transforms_v2/PipelineError.qmd)). Temporal `CouplingStencil` extraction (`TransformCouplingCatalog` in `TransformsV2`) and hyperparameter sensitivity (`TransformSensitivityRegistry` in `Diagnostics`) live in external registries keyed by transform name.
6. **`DataObject`-First Analysis Products (`TensorData` Over Bespoke Wrappers; `GatherResult` Strictly Ephemeral):**
   - Trial-aligned matrices (`[N_trials, T_bins]`), collapsed PSTHs/heatmaps (`[T_bins, 1]` / `[N_units, T_bins]`), autocorrelograms (`[L_lags, 1]`), and fixed-shape summary estimands (`[1, P]`) are represented directly as first-class **`TensorData`** containers (with `ContainerIdentity::version()`, `RowDescriptor`, `AxisScale`, `bindDetachedPreview` single-slot reuse, and `ProvenanceDag` `OpNode`s) rather than bespoke non-`DataObject` structs (`RateEstimate`, `PerTrialData`). `GatherResult<T>` stays strictly ephemeral inside `GatherPipelineExecutor`, `CompiledTensorDesignPlan`, and raw-event raster mappers.

---

## 2. Completed Foundation Summary (`Track A Phases 0–3` & `Track B Phases 4–5` — 100% Complete, Archived)

Full step-by-step receipts and rejected alternatives are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md):

- [x] **Phase 0 (`Steps 0.1–0.2`)** — `validateEntityInvariants(dm)` bijection audit & $O(\log N)$ `DataManagerEntityDataSource` lookups ([EntityInvariantChecker.qmd](../DataManager/Entity/EntityInvariantChecker.qmd)).
- [x] **Phase 1 (`Steps 1.1–1.4`)** — `ContainerEntity` / `TimeFrameEntity` / `VersionedEntityId`, flat `EntitySlot` arena + `ContainerMeta`, `Bugs A–G` fixes across all 5 discrete containers, and 1-lock batch ID minting ([index.qmd](index.qmd)).
- [x] **Phase 2 (`Steps 2.1–2.5`)** — Unified 1-based `version()` & `ContainerIdentity`, `EntityId`-primary `DataManager` & `IPayloadProvider` / `OverlayPayloadProvider`, undoable identity commands (`Rename*`, `SetTimeFrame`, `Delete*`, `MoveByEntityIds`), `EntityGroupManager` (`ConditionFactor` / `ContainerCohort`), `RowType::EntityId`, and `RenameData`-immune `LazyInvalidationRelay` ([ContainerIdentity.qmd](ContainerIdentity.qmd), [IPayloadProvider.qmd](../DataManager/IPayloadProvider.qmd)).
- [x] **Phase 3 (`Steps 3.1a–3.3`)** — Shared 3-tier thread-safe `LazyEntityIdIndex` (`-70%+` ragged append cost), $O(\log N)$ `prefix_max_end` overlapping intervals, `<= 4 KB` CoW zero-copy `RaggedTimeSeries` views (`createView` / `createFullView` / `withTimeFrame`), and deduplication of discrete-element `(time_value, local_index)` out of `EntityRegistry` (`24 B -> 12 B` `EntitySlot`, `0` hash inserts on 200k batch mint, container-authoritative `resolveEntityClockTicks`).
- [x] **Phase 4 (`Steps 4.1–4.2`)** — Compact SoA flat-index mappings (`16 B` `AffineBijection1To1`, `<= 27 KB` 512-bit rank/select `BitmaskSurvivor1To1` at `200k` elements, `PiecewiseRunMap`, `TimeGroupedMapping` RLE) + temporal `CouplingStencil` (`ClockTicksWindow` adjoint backward/forward multi-clock dilation & closed-form kernel moments) + external `TransformCouplingCatalog` sidecar ([IndexMappings.qmd](Lineage/IndexMappings.qmd), [CouplingStencil.qmd](Lineage/CouplingStencil.qmd), [TransformCouplingCatalog.qmd](../transforms_v2/TransformCouplingCatalog.qmd)).
- [x] **Step 5.1 (`ProvenanceDag` Arena, Root Anchors, & v1 `Lineage*` Deletion)** — Bipartite `(VersionedEntityId) <-> (OpNode)` arena in `EntityRegistry` with 64-bit `merkle_hash` chaining, `EntityId`-keyed `FileOriginRecord` / `GeneratorRecipeRecord` (`RenameData`-safe `SavePathResolver` + Mode 3 `WholesaleReplacement` auto-clear), $O(M)$ `resolveElementToRoots` & `resolveInfluenceWindow`, `IPayloadProvider` root-`EntityId` resolvers, full deletion of v1 `Lineage*`, and `Bugs E1–E3` green ([ProvenanceDag.qmd](Lineage/ProvenanceDag.qmd)).
- [x] **Step 5.2 (Batched `TypedParamExecutor`, Bulk Ragged `PipelineOutputBuilder`, & Auto-Recording)** — Pre-bound callables in `TypedParamExecutor` (`0` per-element `ElementRegistry` hash lookups) + L1-chunked (`512`-element) `executeBatch` / `executeBatchErased`, single-pass bulk SoA `PipelineOutputBuilder::finalize()` with lazy `BitmaskSurvivor1To1` / `AffineBijection1To1` capture, and automatic bound-only `OpNode` recording across `DataManagerPipelineExecutor` (fusing unbound temporaries), `RunTransformsV2Pipeline*`, `TransformsV2Properties_Widget`, and `TensorDesign::registerDesignedTensor` / `populateDataManager` / `TensorDesigner` (`0` `EntityRegistry` locks on unbound `executePipeline` & `buildTensor`).
- [x] **Step 5.3 (Command `OpNode` Emission, `CloneData` + `CopyByEntityIds`, & DAG Exporters)** — Added undoable `CloneData` and `CopyByEntityIds` (`23 / 23` core commands enrolled at `Step 5.3`, later expanded to `27 / 27` in `CommandFuzzCatalog`, `10` statically undoable), multi-output-edge per-target provenance resolution across `Copy*` / `Move*` / `SetTimeFrame` / `DeleteByEntityIds` / `ClearLineDataAtTime` / `UpsampleTimeFrame` / `AddInterval` / `SetEventAtTime` / `FlipEventAtTime` / `undo()`, and verified `exportProvenanceMermaid()` / `exportProvenanceDot()` / `exportProvenanceJson()`.
- [x] **Steps 5.4a–5.4e (Container-Owned Mutation Receipts, `Commands` Guarded Write Scopes, & Zero-Copy `owning*Span()` Tracking)** — Landed `@defgroup EntityMutationReceipts` (`SortedSpliceReceipt`, `RemovalReceipt`, `TransferReceipt`, `CopyReceipt`, `composeFlatIndexMappings`), container-owned receipt mutators across `DigitalIntervalSeries`, `DigitalEventSeries`, and `RaggedTimeSeries` (`0` hot-loop heap allocs on discarded splices/no-ops, `0` `materialize()` deep copies on View/Lazy copy sources, encapsulated `Disjoint` `inherited_id` coalescing), `commands::detail::mutateContainerInPlace<T>`, and zero-copy `owning*Span()` container retirement & Mode-2 revision carry-forward in `DataManager.cpp` (`0` edits to `DataManager.hpp`, retiring all post-hoc snapshot/diff helpers).
- [x] **Tier-1 & `GatherResult` `ClockTicks` Interface Completion** — Migrated `RaggedTimeSeries`, `DigitalEventSeries`, `DigitalIntervalSeries`, and `AnalogTimeSeries` public queries, `createView`, and mutators exclusively to physical `ClockTicks` / `ClockTicksInterval` (privatizing naked `TimeFrameIndex` overloads, retiring `TimeIndexAndFrame`, and unifying `GatherResult` on `ClockTicksViewableDataType`).
- [x] **`TensorDesign` v2, `EntityRegistry::resolveBatchEditVersions`, & `EntityRegistry`-Owned `EntityGroupManager` ([`CompiledTensorDesignPlan.qmd`](../TensorDesign/CompiledTensorDesignPlan.qmd), [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md))** — Shipped `RowSourceSpec` (`DataContainer`, `TimeFrame`, `EntityGroup` including `GroupRole::ContainerCohort` with all-$M$-member `OpInputEdge`s), `ColumnSpec`, `CompiledTensorDesignPlan` + `CompiledTensorDesignShadowOp`, 3-level `(EntityId, edit_version)` dirty-row caching, temporal element transforms (`IntervalToTick`, `TickToInterval`, `IntervalMetric`, `EntityTimestamp`, `FilterInInterval`, `SampleAtTick`, `PointCoordinate`), and `ShadowOracle` `32 / 32` command + cell-lineage fuzzing.

---

## 3. Active Implementation Plan (`Track B Phase 6`)

*(Completed `Phase 5` (`Steps 5.1–5.4e`) and `TensorDesign` v2 (`Phases 1–4`) are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) and [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md).)*

### Phase 6: Unified `TensorData` Axis Contract, `TensorDesign` v2 Entity/Multi-Column Pipelines, & `TransformsV2` Consolidation

* **Core Consolidation Principle (`Everything Is DataObject + TensorDesign v2 + TransformsV2`):**
  * Instead of extracting Tier-3 `Plots/Common/EventRateEstimation` (`RateEstimate`, `PerTrialData`, unimplemented `GaussianKernelParams`/`RateUncertainty` stubs) into a separate Tier-2 library with non-`DataObject` checkpoint structs or a third `OpNode` category in `CompiledShadowDag`, **every peri-event and diagnostic pipeline decomposes into standard `TensorData` + [`TensorDesign` v2 (`CompiledTensorDesignPlan.qmd`)](../TensorDesign/CompiledTensorDesignPlan.qmd) + `TransformsV2`**:
    1. **Per-trial matrix (`[N_trials, T_bins]`) = one `TensorDesign` v2 `ColumnSpec` terminating in a `WindowedBlockRegistry` reduction (`EventHistogramTensor` or `AnalogGridTensor`)** over the column's $N$ physical `ClockTicksInterval` row windows (`window_pipeline`, e.g. `TickToInterval(pre, post)`), producing a 2D `TensorData` (`Axis 0` = trial `RowDescriptor`, `Axis 1` = `T_bins` with `UniformAxisScale`). That `TensorData` *is* the per-trial checkpoint—inheriting `ContainerIdentity::version()`, `ProvenanceDag` `"TensorDesign"` `OpNode`, `bindDetachedPreview` single-slot reuse, `TensorInspector`, and `.parquet`/`.npy`/`.csv` `SaveData` for free. *(Two-column `[x, y]` and `[count, exposure]` features need **zero** dedicated block transforms: shipped `"point_xy"` already lowers to 2 scalar `PointCoordinate` `ColumnSpec`s, and `"count_and_exposure"` lowers to 2 scalar `ColumnSpec`s `EventCount` + `IntervalMetric(DurationTicks)` in `ColumnRecipePresetRegistry`.)*
    2. **Trial collapse, kernel smoothing (`Symmetric` / `SplitAtZero` / `CausalExponential`), rate scaling (`FiringRateHz` / `ZScore`), condition-group demeaning (`ResidualizeTensorByCondition`), IIR filtering (`FilterFactory`), interval erosion/subdivision (`AdjustDigitalIntervals`, `SubdivideDigitalIntervals`), and ACF = `TransformsV2` container transforms** (`TensorData -> TensorData`, `AnalogTimeSeries -> AnalogTimeSeries`, `DigitalIntervalSeries -> DigitalIntervalSeries`). `CompiledShadowDag` replays them with **zero new `OpNode` types**, and `TransformFuzzCatalog` fuzzes them with **zero new harness code**.
  * **Syllabus-Aligned Two-Stage Split:**
    * **`Phase 6A` (`Steps 6A.1–6A.2` — Pulled Ahead of [Diagnostics `Levels 2–4`](../architecture/uncertainty_and_diagnostics_roadmap.md#pre-level-2-prerequisite-gate-entity-phase-6a-tensordesign-v2--unified-12-tutorial-dag-recipe-map)):** Ships `EntityRegistry::findConsumerOps` (forward `"PropagateUncertainty"` / derived `OpNode` discovery with automatic `edit_version` staleness filtering), `AxisScale` on ordinal axes (`RowDescriptor::ordinal(count, scale)` + `AxisDescriptor::scale` forwarded across single-block `CompiledDesignCore`, `UncertaintyConsumers`, and 3D `EnsembleTensor` / `IntervalTensor` Axis 1), `WindowedBlockRegistry` (`PipelineDescriptor::block_reduction` + static `BlockOutputLayout` per `Edge F`) with `EventHistogramTensor` and `AnalogGridTensor`, and one-transform-per-commit `TransformsV2` container transforms (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `SubdivideDigitalIntervals`, `Autocorrelation`) + `DerivedPropertyCache` tags. *(See [Resolved Hard Edges (`Edges A–I`)](../TensorDesign/tensor_design_v2_refactor_completed.md#4-resolved-cross-cutting-architectural-hard-edges-edges-ai-reference).)*
    * **`Phase 6B` (`Step 6B.1` — Co-Scheduled With [Diagnostics `Level 5`](../architecture/uncertainty_and_diagnostics_roadmap.md#level-5-hierarchicalpopulation-consumers-lossless-r-handoff-progressive-ambient-gui--statistical-calibration-gate)):** Adds `TrialEvokedRateContrast` (binding external stimulus/trial `DigitalIntervalSeries` via `CompileSlotResolver` + `OpInputEdge` alongside shipped `GroupRole::ContainerCohort` `RowSourceKind::EntityGroup` for 400-unit `RowDescriptor::EntityId` population tables, Gotcha 8) and unary `TransformsV2::ResidualizeTensorByCondition` (`OpInputKind::ConditionFactor` reading `ctx.entity_registry->groupManager()`, Gotcha 4).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Entity` (`Tier 1` — `src/Entity/EntityRegistry.hpp`, `Phase 6A` / `Diagnostics Step 1.6`):** Exposes `findConsumerOps(VersionedEntityId source, std::string_view operation_name = {})` returning live `OpNode`s whose `OpInputEdge` matches exact `(source.id, source.version)` and whose output containers remain at their produced `edit_version` (`UncertaintyStore` retired).
  * **`TensorData` (`Tier 1` — `src/DataObjects/Tensors/DimensionDescriptor.hpp` & `RowDescriptor.hpp`, `Phase 6A`):** Owns optional physical axis coordinate scales (`AxisScale`) strictly on ordinal axes (`RowDescriptor::ordinal(count, scale)` on Axis 0 when `RowType == RowType::Ordinal` so `RowDescriptor::operator==` rejects mismatched grids, and `AxisDescriptor::scale` on Axis 1..D-1; `std::nullopt` default; `0` new dependencies). Single-block `[N, K]` `TensorDesign` plans forward Axis-1 `AxisDescriptor` (`name` + `scale`; reset to `std::nullopt` on multi-column concatenation per `Edge A`), `UncertaintyConsumers::materializeSummaryTensor2D` preserves `nominal->rows()` (`ordinalScale()`), and 3D `[K, P_rows, C]` uncertainty cubes copy `nominal->rows().ordinalScale()` onto `dimensions().axis(1).scale` for `.parquet` / `.csv` `"axis_coord"` export (see [`Step 1.5a`](../architecture/uncertainty_and_diagnostics_roadmap.md#step-15a-specification-standalone-prereq-headless-tutorial-cli--io-quick-wins-python---datamanagerpipelinerunner---parquetcsv)).
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/core/WindowedBlockRegistry.hpp`, `io/PipelineDescriptor.hpp`, `extension/gatherResult/GatherPipelineExecutor.hpp`, & `algorithms/`, `Phase 6A` + `Phase 6B`):**
    1. **`WindowedBlockRegistry` (`Gap 1` + `Edge F`):** Parallel to `RangeReductionRegistry` (which collapses one gathered window to `1` scalar `float`), `WindowedBlockRegistry` registers typed `(Container const &, std::span<ClockTicksInterval const> row_windows, bool half_open, Params const &) -> std::expected<std::shared_ptr<TensorData>, PipelineError>` reductions (`EventHistogramTensor`, `AnalogGridTensor`) together with a pure `describeLayout(Params const &)` callback returning static `BlockOutputLayout { width, column_names, axis_1 }` at `compile()` time (`0` dummy evaluation during `compile()`, `0` invalid unary `RunTransformsV2Pipeline` footsteps). Referenced declaratively via `PipelineDescriptor::block_reduction` (mutually exclusive with `range_reduction`).
    2. **One-Module-Per-Transform Container & Cohort Algorithms:** `CollapseTrialTensor` (promoting Axis 1 `AxisScale` into `RowDescriptor::ordinal(T_bins, scale)` on `[T_bins, 1]`), `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter` (wrapping `FilterFactory.hpp` + `SegmentedExecution.hpp`), `AdjustDigitalIntervals` (`BitmaskSurvivor1To1`), `SubdivideDigitalIntervals` (1-to-many `RowType::Ordinal` draws $N^{(k)}$), `Autocorrelation`, `TrialEvokedRateContrast` (`Phase 6B`, binding external `intervals_key` -> `resolved_intervals_id` via `ComputeContext` just like `SampleAtTick` / `FilterInInterval`), and `ResidualizeTensorByCondition` (`Phase 6B`, reading `ctx.entity_registry->groupManager()` with an `OpInputKind::ConditionFactor` edge that preserves `CompiledShadowDag`'s unary `OpInputKind::DataContainer` invariant).
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/detail/CompiledColumn.{hpp,cpp}` & `CompiledDesignCore.cpp`, `Phase 6A` + `Phase 6B`):** Adds internal `WindowedTensorBlockColumn` to `CompiledColumn::PlanVariant` (reusing `computeGatherWindows` + `WindowMemoMap` and passing `ExtractedRowAxis const & rows` into `evaluateBlock` so dynamic $N^{(k)}$ replay draws work identically to scalar columns; `0` public `TensorDesign/*.hpp` signature changes), forwards single-block Axis-1 `AxisDescriptor` in `CompiledDesignCore`, adds the 2-column `"count_and_exposure"` preset to `ColumnRecipePresetRegistry`, and binds `TrialEvokedRateContrastParams::resolved_intervals_id` (+ `OpInputEdge`) in `Phase 6B`.
  * **`DataManager` (`Tier 2` — `src/DataManager/TimeSeriesPropertyTags.hpp` `DerivedPropertyCache` tags, `Phase 6A`):** Memoizes scalar whole-session robust dispersion (`MAD` / quantiles), high-frequency measurement noise floor (`MAD(Delta^2 x) / sqrt(6)`), and integrated autocorrelation ($\tau_{\mathrm{ACF}}$, $N_{\mathrm{eff}}$) keyed automatically by `(EntityId, edit_version)` alongside `GapSegmentsTag.hpp`.
* **Non-Goals / Forbidden Knowledge:** **Zero new static libraries**, **zero non-`DataObject` rate/checkpoint wrapper structs**, **zero redundant `PointXYTensor` / `CountAndExposureTensor` C++ transform classes**, and **zero new CLI commands or `CompiledShadowDag` `OpNode` categories**. `Entity` and `TensorData` (`Tier 1`) stay completely unaware of rate estimation, filtering, and `Diagnostics`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Entity` | `Tier 1` | **`Phase 6A` MODIFY:** `EntityRegistry.hpp` (`findConsumerOps(VersionedEntityId, std::string_view)`) | `None` | `EntityRegistry` + consumers |
| `TensorData` | `Tier 1` | **`Phase 6A` MODIFY:** `DimensionDescriptor.hpp` (`UniformAxisScale`, `ExplicitAxisCenters`, `AxisScale`, `AxisDescriptor::scale`), `RowDescriptor.hpp` (`ordinal(count, scale)`, `ordinalScale()`), `TensorData.hpp` (`create2D` optional `axis_1_scale`) | `None` | `TensorData` + tensor consumers |
| `TransformsV2` | `Tier 2` | **`Phase 6A` NEW:** `core/WindowedBlockRegistry.hpp`; one dedicated `algorithms/<Name>/<Name>.hpp` per transform (`EventHistogramTensor`, `AnalogGridTensor`, `CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `SubdivideDigitalIntervals`, `Autocorrelation`)<br>**`Phase 6A` MODIFY:** `io/PipelineDescriptor.hpp` (`block_reduction`), `core/TransformPipeline.hpp`, `core/TypeChainResolver.hpp`, `extension/gatherResult/GatherPipelineExecutor.hpp` (`gatherAndExecuteBlockOnClockWindows`)<br>**`Phase 6B` NEW:** `TrialEvokedRateContrast` & `ResidualizeTensorByCondition` | `None` (already links `DataManager` `FilterFactory`, `TensorData`, `DigitalTimeSeries`, `GatherResult`, `ParameterSchema`) | `TransformsV2` + `TensorDesign` `.cpp` consumers |
| `TensorDesign` | `Tier 2` | **`0` public `.hpp` edits** (internal `detail/CompiledColumn.{hpp,cpp}`, `detail/CompiledDesignCore.cpp`, `ColumnRecipePresetRegistry.cpp`) | `None` | `TensorDesign` `.cpp` files only |
| `PSTHWidget` / `HeatmapWidget` | `Tier 3` | Migrate off legacy `Plots/Common/EventRateEstimation` (`RateEstimate`, `PerTrialData`, `RateUncertainty` stubs) onto `bindDetachedPreview` `TensorData` | **`- EventRateEstimation`** (retires stub library once migrated) | Leaf plot widgets only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY (Phase 6A / Diagnostics Step 1.6): src/Entity/EntityRegistry.hpp
// Forward consumer discovery (replaces UncertaintyStore); resolveBatchEditVersions & groupManager() already shipped.
class EntityRegistry : public std::enable_shared_from_this<EntityRegistry> {
public:
    /// Return all OpNodes consuming exact `source` (`version == 0` resolves current `editVersion`)
    /// whose produced target containers remain alive at their recorded `OpOutputEdge::target.version`,
    /// optionally filtered to nodes whose first `StepRecipe::operation_name == operation_name`.
    [[nodiscard]] std::vector<Neuralyzer::Entity::Lineage::OpNode> findConsumerOps(
            VersionedEntityId source,
            std::string_view operation_name = {}) const;
};

// MODIFY (Phase 6A — Gap 2): src/DataObjects/Tensors/DimensionDescriptor.hpp & RowDescriptor.hpp
struct UniformAxisScale {
    double start = 0.0;     ///< Coordinate of index 0 center (e.g., -199.0)
    double step = 1.0;      ///< Spacing per index (e.g., 2.0)
    std::string unit{};     ///< Physical unit label (e.g., "ms", "Hz", "ticks")
    bool operator==(UniformAxisScale const &) const = default;
};

struct ExplicitAxisCenters {
    std::vector<double> centers;
    std::string unit{};
    bool operator==(ExplicitAxisCenters const &) const = default;
};

using AxisScale = std::variant<UniformAxisScale, ExplicitAxisCenters>;

struct AxisDescriptor {
    std::string name;
    std::size_t size = 0;
    std::optional<AxisScale> scale{}; ///< Non-empty only on ordinal axes (Axis 0 iff RowType::Ordinal, or Axis 1..D-1)
    bool operator==(AxisDescriptor const & other) const = default;
};

// In RowDescriptor (src/DataObjects/Tensors/RowDescriptor.hpp):
// static RowDescriptor ordinal(std::size_t count, std::optional<AxisScale> scale = std::nullopt);
// [[nodiscard]] std::optional<AxisScale> const & ordinalScale() const noexcept; // compared by operator==
// Note (Gap 2 forwarding contract):
// 1. Single-block `CompiledDesignCore` (`columns.size() == 1 && col0.isBlock()`) preserves Axis-1 `AxisDescriptor`
//    (`name` + `scale`); multi-ColumnSpec concatenation resets Axis-1 `scale = std::nullopt` (Edge A).
// 2. `UncertaintyConsumers::materializeSummaryTensor2D` forwards `nominal->rows()` (`ordinalScale()`) onto 2D summaries.
// 3. `MonteCarloPropagator` / `DeltaIntervalPropagator` copy `nominal->rows().ordinalScale()` onto `dimensions().axis(1).scale`
//    of 3D `[K_draws, P_rows, C]` cubes so `Tensor_Data_Parquet` reads `rows().ordinalScale()` (2D) or `axis(1).scale` (3D).

// NEW (Phase 6A — Gap 1 & Edge F): src/TransformsV2/core/WindowedBlockRegistry.hpp
// Parallel to RangeReductionRegistry (`window -> float`): maps `(Container, span<ClockTicksInterval>, Params)`
// to a 2D `[N_rows, K_cols]` TensorData block while exposing O(1) static `BlockOutputLayout` at compile() time.
#include "DataManager/DataManagerTypes.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/DimensionDescriptor.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/PipelineError.hpp"

namespace Neuralyzer::Transforms::V2 {

struct BlockOutputLayout {
    std::size_t width = 0;                 ///< K > 0 output columns per row
    std::vector<std::string> column_names; ///< Length K default bin/grid column names
    AxisDescriptor axis_1;                 ///< Carries `size == width` and `UniformAxisScale` / `ExplicitAxisCenters`
};

struct WindowedBlockMetadata {
    std::string name;
    std::string description;
    std::string category;
    std::type_index input_container_type{typeid(void)};
    std::type_index params_type{typeid(void)};
    bool is_deterministic = true;
};

class WindowedBlockRegistry {
public:
    static WindowedBlockRegistry & instance();

    template<typename Container, typename Params>
    void registerBlockReduction(
            std::string const & name,
            std::function<std::expected<BlockOutputLayout, PipelineError>(Params const &)> describe_fn,
            std::function<std::expected<std::shared_ptr<TensorData>, PipelineError>(
                    Container const &,
                    std::span<ClockTicksInterval const>,
                    bool /*half_open*/,
                    Params const &,
                    ComputeContext const &)> exec_fn,
            WindowedBlockMetadata metadata = {});

    [[nodiscard]] bool hasBlockReduction(std::string_view name) const;
    [[nodiscard]] WindowedBlockMetadata const * getMetadata(std::string_view name) const;
    [[nodiscard]] ParameterSchema const * getParameterSchema(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> getBlockReductionsForContainer(std::type_index container_type) const;

    [[nodiscard]] std::expected<std::any, PipelineError> deserializeParameters(
            std::string_view name, std::string_view json_str) const;
    [[nodiscard]] std::optional<std::string> serializeParameters(
            std::string_view name, std::any const & params) const;

    /// O(1) compile-time layout extraction (`Edge F`: zero dummy data evaluation during `compile()`).
    [[nodiscard]] std::expected<BlockOutputLayout, PipelineError> describeLayout(
            std::string_view name, std::any const & params) const;

    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, PipelineError> execute(
            std::string_view name,
            DataTypeVariant const & source,
            std::span<ClockTicksInterval const> row_windows,
            bool half_open,
            std::any const & params,
            ComputeContext const & ctx = {}) const;
};
} // namespace Neuralyzer::Transforms::V2

// MODIFY (Phase 6A — Gap 1): src/TransformsV2/io/PipelineDescriptor.hpp & GatherPipelineExecutor.hpp
// In PipelineDescriptor:
//   std::optional<RangeReductionStepDescriptor> range_reduction; // mutually exclusive with block_reduction
//   std::optional<RangeReductionStepDescriptor> block_reduction; // terminal WindowedBlockRegistry step -> [N, K]
//
// In src/TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp:
namespace Neuralyzer::Gather {
/// Run optional prefix container/element steps in @p pipeline on @p source, then evaluate @p pipeline's
/// terminal `WindowedBlockRegistry` reduction across @p row_windows (`0..N-1`), returning `[N, K]` TensorData.
[[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
gatherAndExecuteBlockOnClockWindows(
        DataTypeVariant const & source,
        std::span<ClockTicksInterval const> row_windows,
        Transforms::V2::TransformPipeline const & pipeline,
        bool half_open = false,
        Transforms::V2::ComputeContext const & ctx = {});
} // namespace Neuralyzer::Gather
// Internal `src/TensorDesign/detail/CompiledColumn.hpp` adds `WindowedTensorBlockColumn` to `PlanVariant`
// (reusing `computeGatherWindows` + `WindowMemoMap`) and passes `ExtractedRowAxis const & rows` into
// `evaluateBlock(...)` so dynamic `N^(k)` shadow draws evaluate without re-extracting or pinning nominal `N`.

// NEW (Phase 6A — Dedicated Windowed Block Modules):
// src/TransformsV2/algorithms/EventHistogramTensor/EventHistogramTensor.hpp
namespace Neuralyzer::Transforms::V2 {
struct EventHistogramTensorParams {
    ClockTicks bin_width_ticks{10};          ///< Bin width (> 0) in physical ClockTicks relative to each window's `start`
    PositiveInt num_bins{50};                ///< Static output column count `K = T_bins` (`Edge F`)
    double axis_start_offset = 0.0;          ///< Physical coordinate of bin 0 start (e.g., -200.0 for `[-200, +300)` ms)
    PositiveDouble ticks_per_axis_unit{1.0}; ///< Converts `bin_width_ticks` to `UniformAxisScale::step` (e.g., 30.0 at 30 kHz -> ms)
    std::string axis_unit{"ticks"};          ///< Physical `UniformAxisScale::unit` (e.g., "ms", "s", "ticks")
};
} // namespace Neuralyzer::Transforms::V2

// src/TransformsV2/algorithms/AnalogGridTensor/AnalogGridTensor.hpp
namespace Neuralyzer::Transforms::V2 {
struct AnalogGridTensorParams {
    ClockTicks step_ticks{10};               ///< Sample spacing (> 0) in physical ClockTicks from each window's `start`
    PositiveInt num_samples{50};             ///< Static output column count `K = T_grid` (`Edge F`)
    double axis_start_offset = 0.0;          ///< Physical coordinate of grid index 0 (e.g., -200.0)
    PositiveDouble ticks_per_axis_unit{1.0};
    std::string axis_unit{"ticks"};
};
} // namespace Neuralyzer::Transforms::V2

// NEW (Phase 6A + Phase 6B — One-Module-Per-Transform Container & Cohort Transforms):
// src/TransformsV2/algorithms/CollapseTrialTensor/CollapseTrialTensor.hpp
namespace Neuralyzer::Transforms::V2 {

enum class TrialCollapseMode : std::uint8_t {
    FiringRateHz = 0,  ///< sum(counts) / (N_trials * bin_width_sec) -> [T_bins, 1] promoting Axis 1 AxisScale to Axis 0
    CountPerTrial = 1, ///< sum(counts) / N_trials -> [T_bins, 1]
    RawCount = 2,      ///< sum(counts) -> [T_bins, 1]
    MeanAnalog = 3     ///< finite mean across N_trials -> [T_bins, 1] (for peri-event photometry/analog)
};

struct CollapseTrialTensorParams {
    TrialCollapseMode mode = TrialCollapseMode::FiringRateHz;
    SampleRateHz ticks_per_second{1000.0}; ///< Excluded from Sobol sweeps via IntrinsicFieldRole::PhysicalConstant
};

// src/TransformsV2/algorithms/SmoothTensorAxis/SmoothTensorAxis.hpp
enum class KernelBoundaryPolicy : std::uint8_t {
    Symmetric = 0,        ///< Standard two-sided Gaussian (WindowStencil::future_extent > 0)
    SplitAtZero = 1,      ///< Convolves AxisScale < 0 and >= 0 separately (eliminates acausal t = 0 bleed)
    CausalExponential = 2 ///< One-sided causal decay exp(-dt / bandwidth) (future_extent == 0)
};

struct SmoothTensorAxisParams {
    KernelBoundaryPolicy policy = KernelBoundaryPolicy::SplitAtZero;
    PositiveDouble bandwidth{12.0}; ///< In AxisScale units (or bins when AxisScale absent); log-perturbed in Sobol
};

// src/TransformsV2/algorithms/NormalizeTensorAxis/NormalizeTensorAxis.hpp
enum class TensorAxisNormMode : std::uint8_t {
    BaselineZScore = 0,       ///< `(x - mean_pre) / sd_pre` over `AxisScale < baseline_end`
    BaselineDelta = 1,        ///< `x - mean_pre`
    WholeSessionRobustMad = 2 ///< Uses `SignalDispersionTag` (`1.4826 * MAD`) via `ComputeContext` when available
};

struct NormalizeTensorAxisParams {
    TensorAxisNormMode mode = TensorAxisNormMode::BaselineZScore;
    double baseline_end = 0.0; ///< Upper physical AxisScale bound of baseline window
};

// src/TransformsV2/algorithms/AnalogFilter/AnalogFilter.hpp
// Wraps DataManager/utils/filter/FilterFactory.hpp + gap-aware SegmentedExecution.hpp
enum class IirFilterPassKind : std::uint8_t { Lowpass = 0, Highpass = 1, Bandpass = 2, Bandstop = 3 };

struct AnalogFilterParams {
    IirFilterPassKind pass_kind = IirFilterPassKind::Bandpass;
    int order = 4;
    PositiveDouble low_cutoff_hz{1.0};
    PositiveDouble high_cutoff_hz{50.0};
    SampleRateHz sampling_rate_hz{1000.0};
    bool zero_phase = true;
    SegmentGapPolicy gap_policy{};
};

// src/TransformsV2/algorithms/AdjustDigitalIntervals/AdjustDigitalIntervals.hpp
// Preserves 1-to-1 survivor EntityIds (`BitmaskSurvivor1To1` -> hosted `RowType::EntityId`).
struct AdjustDigitalIntervalsParams {
    ClockTicks erode_start_ticks{0};   ///< Positive trims inward from interval start (Gotcha 1 boundary stress test)
    ClockTicks erode_end_ticks{0};     ///< Positive trims inward from interval end
    ClockTicks min_duration_ticks{1};  ///< Drops intervals shorter than threshold after adjustment
};

// src/TransformsV2/algorithms/SubdivideDigitalIntervals/SubdivideDigitalIntervals.hpp
// 1-to-many tiling into variable count `N^(k)` (`PiecewiseRunMap` on hosted container; `RowType::Ordinal` in unbound replay).
struct SubdivideDigitalIntervalsParams {
    ClockTicks bin_width_ticks{60};    ///< Tiles each surviving interval into uniform sub-windows (Gotcha 7)
    bool drop_partial_tail = true;
};

// src/TransformsV2/algorithms/Autocorrelation/Autocorrelation.hpp
struct AutocorrelationParams {
    PositiveInt max_lag_samples{100};
    SampleRateHz sampling_rate_hz{1000.0};
    SegmentGapPolicy gap_policy{};
};

// src/TransformsV2/algorithms/TrialEvokedRateContrast/TrialEvokedRateContrast.hpp (Phase 6B — Gap 5 / Gotcha 8)
// Evaluates per-unit evoked minus baseline rate (Hz) across external trial intervals for `ContainerCohort` columns.
// Follows the `SampleAtTick` / `FilterInInterval` external-binding contract: `CompiledColumn` resolves `intervals_key`
// to `resolved_intervals_id` via `CompileSlotResolver` and records an `OpInputKind::DataContainer` `OpInputEdge`
// so `RenameData` and `CompiledShadowDag` track the stimulus/trial `DigitalIntervalSeries` alongside all M unit containers.
struct TrialEvokedRateContrastParams {
    std::string intervals_key;
    std::uint64_t resolved_intervals_id = 0; ///< Populated at compile time; takes priority over `intervals_key`
    ClockTicks baseline_pre_ticks{200};      ///< Baseline window `[onset - baseline_pre_ticks, onset)`
    ClockTicks evoked_post_ticks{200};       ///< Evoked window `[onset, onset + evoked_post_ticks)`
    SampleRateHz ticks_per_second{1000.0};
};

// src/TransformsV2/algorithms/ResidualizeTensorByCondition/ResidualizeTensorByCondition.hpp (Phase 6B — Gap 4 / Gotcha 4)
// Unary `TensorData -> TensorData` demeaning each column within `ConditionFactorId` level groups over `RowType::EntityId`.
// Reads `ctx.entity_registry->groupManager()` directly (`0` new `ComputeContext` fields) and records an
// `OpInputEdge{.kind = OpInputKind::ConditionFactor}` so `CompiledShadowDag`'s `OpInputKind::DataContainer` filter stays 100% unary.
struct ResidualizeTensorByConditionParams {
    ConditionFactorId factor_id{0};
};
} // namespace Neuralyzer::Transforms::V2
```

#### 4. Alternatives Considered & Modular One-Transform-Per-Commit Sub-Steps (`Phase 6A` vs. `Phase 6B`)
* **Alternatives Considered:**
  * *Windowed `[N, K]` block reductions (`Gap 1`):* **Selected** a focused `WindowedBlockRegistry` (`PipelineDescriptor::block_reduction` + `Gather::gatherAndExecuteBlockOnClockWindows`) for `EventHistogramTensor` and `AnalogGridTensor` paired with 2-column `ColumnRecipePresetRegistry` presets (`"point_xy"`, `"count_and_exposure"`). **Rejected** (a) registering `EventHistogramTensor` as an unwindowed unary `ElementRegistry` container transform (cannot execute in `RunTransformsV2Pipeline` without trial windows and cannot satisfy `Edge F` without dummy data evaluation), (b) overloading `RangeReductionRegistry` (`span<Element> -> vector<float>` loses `w_r.start` on 0-spike empty trials), and (c) adding redundant `CountAndExposureTensor` / `PointXYTensor` C++ transform modules when 2 scalar `ColumnSpec`s compose existing transforms cleanly.
  * *Per-trial & rate architecture:* **Selected** representing `[N_trials, T_bins]` checkpoints directly as `TensorData` followed by unary `TransformsV2` container transforms (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `ResidualizeTensorByCondition`), keeping `GatherResult<T>` strictly ephemeral. **Rejected** extracting Tier-3 `EventRateEstimation` into a separate Tier-2 library with custom `RateEstimate` / `PerTrialData` structs or a third `"PeriEventRate"` `OpNode` category in `CompiledShadowDag`.
* **Step 6A.1 (`🟢 Pre-Level-2` — `EntityRegistry::findConsumerOps`, `AxisScale`, & `WindowedBlockRegistry` `[N, K]` Reductions, One Commit Per Sub-Step):**
  1. **`6A.1a` (`✅ Complete`):** `EntityRegistry::findConsumerOps` (shipped with `Diagnostics Step 1.6`).
  2. **`6A.1b` `[STANDALONE-PREREQ]`:** `AxisScale` on `DimensionDescriptor` / `RowDescriptor::ordinal(count, scale)`, single-block Axis-1 forwarding in `CompiledDesignCore`, 3D Axis-1 forwarding in `MonteCarloPropagator` / `DeltaIntervalPropagator`, and `"axis_coord"` export in `Tensor_Data_Parquet` / `Tensor_Data_CSV` (`Gap 2`).
  3. **`6A.1c` `[STANDALONE-PREREQ]`:** `WindowedBlockRegistry` + `PipelineDescriptor::block_reduction` + `Gather::gatherAndExecuteBlockOnClockWindows` + `WindowedTensorBlockColumn` (`Gap 1`) + `"count_and_exposure"` 2-column preset.
  4. **`6A.1d` `[STANDALONE-PREREQ]` (2 commits, 1 transform + `.test.cpp` each):** `EventHistogramTensor` (`algorithms/EventHistogramTensor/`), then `AnalogGridTensor` (`algorithms/AnalogGridTensor/`).
* **Step 6A.2 (`🟢 Pre-Level-2` — `[STANDALONE-PREREQ]` One-Transform-Per-Commit `TransformsV2` Algorithms, Cache Tags, & Plot Migration):**
  1. **`6A.2a`:** `TimeSeriesPropertyTags.hpp` (`SignalDispersionTag`, `AutocorrelationSummaryTag`, `EmpiricalNoiseFloorTag`).
  2. **`6A.2b–h` (7 commits, 1 transform + `.test.cpp` each):** `CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `SubdivideDigitalIntervals`, `Autocorrelation`.
  3. **`6A.2i`:** Migrate `PSTHWidget` / `HeatmapWidget` onto `bindDetachedPreview` `TensorData` (retiring `Plots/Common/EventRateEstimation` stubs).
* **Step 6B.1 (`Pre-Level-5`, 2 commits, 1 transform + `.test.cpp` each):**
  1. **`6B.1a`:** `TrialEvokedRateContrast` + external `intervals_key` `CompileSlotResolver` / `OpInputEdge` binding on `CohortScalarColumn` (`Gap 5`, Gotcha 8).
  2. **`6B.1b`:** `ResidualizeTensorByCondition` + `OpInputKind::ConditionFactor` edge recording (`Gap 4`, Gotcha 4).

---

## 4. Active Wave Sequencing & Risk Matrix (`Track B Phases 4–6`)

| Wave | Step | Target(s) & Tier | Component | Risk | Primary Correctness & Performance Gate |
| :---: | :---: | :--- | :--- | :---: | :--- |
| **Done** | **4.1–5.4e** | `Entity`, `DataObjects/*` (`Tier 1`), `DataManager`, `Commands`, `TransformsV2`, `TensorDesign` (`Tier 2`) | `IndexMappings`, `CouplingStencil`, `ProvenanceDag`, batched `TransformsV2`, mutation receipts, `ClockTicks` Tier-1 migration, & **`TensorDesign` v2 (`Phases 1–4`)** | 🟢 Done | `✅ Complete` — Archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) & [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md); `32 / 32` commands & cell-lineage oracle green. |
| **Pre-Level-2**<br>*(Active Next)* | **6A.1** | `Entity`, `TensorData` (`Tier 1`), `TransformsV2`, `TensorDesign` (`Tier 2`) | `findConsumerOps`, `AxisScale` (`Gap 2`), `WindowedBlockRegistry` (`Gap 1`), `EventHistogramTensor`, `AnalogGridTensor`, & `"count_and_exposure"` preset | 🟢 Low | Physical millisecond `AxisScale` 2D/3D Parquet/CSV round-trip + `[N_trials^(k), T_bins]` `CompiledShadowDag` replay across variable trigger counts + `O(1)` static `describeLayout` (`Edge F`). |
| **Pre-Level-2**<br>*(Active Next)* | **6A.2** | `TransformsV2`, `DataManager` (`Tier 2`), `PSTHWidget`/`HeatmapWidget` (`Tier 3`) | `TimeSeriesPropertyTags` + 7 one-commit-each `TransformsV2` transforms (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `SubdivideDigitalIntervals`, `Autocorrelation`) | 🟢 Low | `0` new `TransformFuzzCatalog` lines (auto-discovered, Laws M1/M2 green); `< 1 ms` 60 FPS `bindDetachedPreview` slider updates (`0` new `EntityRegistry` slots). |
| **Pre-Level-5** | **6B.1** | `TransformsV2`, `TensorDesign` (`Tier 2`) | `TrialEvokedRateContrast` (`Gap 5` external trial-interval `OpInputEdge` on `ContainerCohort`) & `ResidualizeTensorByCondition` (`Gap 4` `OpInputKind::ConditionFactor`) *(w/ Diagnostics Level 5)* | 🟢 Low | 400-unit `RowDescriptor::EntityId` population table + unary condition-factor residualization & invalidation (`< 2 ms`). |

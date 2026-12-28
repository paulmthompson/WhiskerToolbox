# Entity & Lineage System v2 — Active Roadmap (`Track B Phase 6`)

> **Status:** **Track A (`Phases 0–3`), `ShadowOracle` v2 `Phases S1–S3` (`27 / 27` commands + `ICommandObserver`), Command Observer `Phases C1–C4`, and Track B `Phases 4–5` (`IndexMappings`, `CouplingStencil`, `ProvenanceDag` `OpNode` arena, batched `TransformsV2`, command/undo `OpNode`s, `CloneData` + `CopyByEntityIds`, Mermaid/DOT/JSON DAG exporters, container-owned mutation receipts `Steps 5.4a–5.4d`, and zero-copy `owning*Span()` retirement/revision spans `Step 5.4e`) are 100% complete**; all completed design rationale and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Next Entry Points:**
> 1. **Track B `Phase 6A` (`DataObject`-First Consolidation Ahead of `Diagnostics` Levels 2–4 — `🟢 Active Next Here`):** `AxisScale` on `TensorData`, vectorized peri-event multi-bin `TensorDesign` presets (`-> 2D TensorData [N_trials, T_bins]`) + `(spike_count, exposure_sec)` sufficiency bundles, and Tier-2 `TransformsV2` rate/smoothing/filtering/ACF/interval-trim transforms (retiring bespoke non-`DataObject` `RateEstimate` / `PerTrialData` / `RateUncertainty` stubs with **zero** new Tier-2 CMake libraries, commands, or `OpNode` categories), co-executing with [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise--provenance-continuity) and [`ShadowOracle` `Phases S4.3–S5`](shadow_oracle_v2_roadmap.md#phase-s43-cross-module-command-completeness-multi-input-tensordesign-lineage--metamorphic-uncertainty-laws-u1u4). (`Phase 6B`—`RowType::ContainerCohort` & `OpInputKind::ConditionFactor`—follows ahead of `Diagnostics` Level 5.)
> 2. **[Inspector & Viewer Widget Command-Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md)** (`Phases C1–C4` and `Phases W1–W3` are merged; `Phase W4` covers remaining commit-on-release canvas gestures and derived inference/transform writes)  
> **`[STANDALONE-PREREQ]` Tag (Preparatory Refactoring / Trim-on-Merge):** Except for `EntityRegistry::findConsumerOps`, nearly all of `Phase 6A` below lives in `TensorData`, `DataManagerIO`, `TensorDesign`, and `TransformsV2` with **zero unfinished Entity/Lineage blockers** (`grep -rn "\[STANDALONE-PREREQ\]" docs/`). Trim each `[STANDALONE-PREREQ]` block out of this roadmap as soon as it merges.  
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
   - All Tier-1 temporal `DataObject`s (`RaggedTimeSeries`, `DigitalEventSeries`, `DigitalIntervalSeries`, `AnalogTimeSeries`) and Tier-2 `GatherResult` (`ClockTicksViewableDataType`) enforce physical `ClockTicks` / `ClockTicksInterval` on public queries, `createView`, and mutators (naked `TimeFrameIndex` query/view/mutator overloads are privatized; `TimeIndexAndFrame` is retired). Cross-container alignment (`CouplingStencil` cross-clock dilation, `TensorDesign` peri-event presets, `GatherResult`, `TensorColumnBuilders`, `CompiledTensorDesignPlan`) passes physical `ClockTicks` / `ClockTicksInterval` directly into target container `ClockTicks` queries (`getAtTime`, `getSpanAtTime`, `viewInRange`, `createView`; `NaN` across recording bounds/gaps) rather than converting externally into naked `TimeFrameIndex` values. *(Sub-frame `ClockTicks` linear interpolation on continuous `AnalogTimeSeries` is intentionally deferred until `Diagnostics Level 4` `ClockSyncJitterModel`.)*
4. **Three Explicit Write Modes & `ContainerOrigin::ManualInMemory` Protection:**
   - `NewContainer` (`Mode 1`), `InPlaceRevision` (`Mode 2`: defaults to `Mode 1` when `ContainerOrigin::ManualInMemory` would be clobbered without disk/generator backing), and `WholesaleReplacement` (`Mode 3`: clears `FileOrigin` / `GeneratorRecipe` on the replaced key).
5. **Pure, Exception-Free Transform Math & External Sidecar Policies:**
   - Transform kernels stay 100% pure and non-throwing (`Out = F(In, Params)` / `std::shared_ptr<OutContainer>(InContainer const &, Params const &, ComputeContext const &)`), while `TransformsV2` orchestration reports expected configuration/type mismatches via `std::expected<T, PipelineError>` without blanket `try/catch` blocks that would swallow STL programming exceptions under `ShadowOracle` (see [`PipelineError.qmd`](../transforms_v2/PipelineError.qmd)). Temporal `CouplingStencil` extraction (`TransformCouplingCatalog` in `TransformsV2`) and hyperparameter sensitivity (`TransformSensitivityRegistry` in `Diagnostics`) live in external registries keyed by transform name.
6. **`DataObject`-First Analysis Products (`TensorData` Over Bespoke Wrappers; `GatherResult` Strictly Ephemeral):**
   - Trial-aligned matrices (`[N_trials, T_bins]`), collapsed PSTHs/heatmaps (`[T_bins, 1]` / `[N_units, T_bins]`), autocorrelograms (`[L_lags, 1]`), and fixed-shape summary estimands (`[1, P]`) are represented directly as first-class **`TensorData`** containers (with `ContainerIdentity::version()`, `RowDescriptor`, `AxisScale`, `bindDetachedPreview` single-slot reuse, and `ProvenanceDag` `OpNode`s) rather than bespoke non-`DataObject` structs (`RateEstimate`, `PerTrialData`). `GatherResult<T>` stays strictly ephemeral inside `TensorColumnBuilders` and raw-event raster mappers.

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

---

## 3. Active Implementation Plan (`Track B Phase 6`)

*(Completed `Phase 5` (`Steps 5.1–5.4e`) is documented in [ProvenanceDag.qmd](Lineage/ProvenanceDag.qmd) and [IndexMappings.qmd](Lineage/IndexMappings.qmd), and archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).)*

### Phase 6: Unified `TensorData` Axis Contract, Peri-Event `TensorDesign` Presets, & `TransformsV2` Consolidation

* **Core Consolidation Principle (`Everything Is DataObject + TensorDesign + TransformsV2`):**
  * Instead of extracting Tier-3 `Plots/Common/EventRateEstimation` (`RateEstimate`, `PerTrialData`, unimplemented `GaussianKernelParams`/`RateUncertainty` stubs) into a separate Tier-2 library with non-`DataObject` checkpoint structs or a third `OpNode` category in `CompiledShadowDag`, **every peri-event and diagnostic pipeline decomposes into standard `TensorData` + `TensorDesign` + `TransformsV2`**:
    1. **Per-trial matrix (`[N_trials, T_bins]`) = `TensorDesign` multi-column preset (`peri_event_time_grid`)** producing a 2D `TensorData` (`Axis 0` = trial `RowDescriptor`, `Axis 1` = `T_bins` with `UniformAxisScale` in ms/ticks). That `TensorData` *is* the per-trial checkpoint—inheriting `ContainerIdentity::version()`, `ProvenanceDag` `"TensorDesign"` `OpNode`, `bindDetachedPreview` single-slot reuse, `TensorInspector`, and `.parquet`/`.npy`/`.csv` `SaveData` for free.
    2. **Trial collapse, kernel smoothing (`Symmetric` / `SplitAtZero` / `CausalExponential`), rate scaling (`FiringRateHz` / `ZScore`), IIR filtering (`FilterFactory`), interval erosion, and ACF = `TransformsV2` container transforms** (`TensorData -> TensorData`, `AnalogTimeSeries -> AnalogTimeSeries`, `DigitalIntervalSeries -> DigitalIntervalSeries`). `CompiledShadowDag` replays them with **zero new `OpNode` types**, and `TransformFuzzCatalog` fuzzes them with **zero new harness code**.
  * **Syllabus-Aligned Two-Stage Split:**
    * **`Phase 6A` (`Steps 6A.1–6A.2` — Pulled Ahead of [Diagnostics `Levels 2–4`](../architecture/uncertainty_and_diagnostics_roadmap.md#pre-level-2-prerequisite-gate-entity-phase-6a--unified-12-tutorial-dag-recipe-map)):** Ships `EntityRegistry::findConsumerOps` (forward `"PropagateUncertainty"` / derived `OpNode` discovery with automatic `edit_version` staleness filtering), `AxisScale`, unified `IPayloadProvider`-backed `CompiledTensorDesignPlan` (deduplicating live `TensorDesignBuilder` and `CompiledShadowDag` onto one cross-clock `ClockTicks`-safe engine), `SufficiencyBundlePreset::PointProcessCountExposure`, `TensorDesign` `peri_event_time_grid`, and the `TransformsV2` container transforms (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `Autocorrelation`) + `DerivedPropertyCache` tags.
    * **`Phase 6B` (`Step 6B.1` — Co-Scheduled With [Diagnostics `Level 5`](../architecture/uncertainty_and_diagnostics_roadmap.md#level-5-hierarchical--population-consumers--ambient-gui-integration)):** Wires the already-shipped Tier-1 `GroupRole::ContainerCohort` (`EntityGroupManager`) and `OpInputKind::ConditionFactor` (`ProvenanceDag`) into `TensorDesign` (`RowType::ContainerCohort` 400-unit population tables for Gotcha 8; `ConditionFactor` group-mean residualization for Gotcha 4) and `CompiledTensorDesignPlan` / `CompiledShadowDag`.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Entity` (`Tier 1` — `src/Entity/EntityRegistry.hpp`, `Phase 6A` / `Diagnostics Step 1.6`):** Exposes a small forward consumer lookup `findConsumerOps(VersionedEntityId source, std::string_view operation_name = {})` returning live `OpNode`s whose `OpInputEdge` matches exact `(source.id, source.version)` and whose output containers remain at their produced `edit_version`—enabling plot widgets and exporters to discover attached `"PropagateUncertainty"` 2D/3D `TensorData` in `O(deg)` and automatically ignore stale summaries after `source` mutates (`UncertaintyStore` retired).
  * **`TensorData` (`Tier 1` — `src/DataObjects/Tensors/DimensionDescriptor.hpp`, `Phase 6A`):** Owns optional physical axis coordinate scales (`AxisScale`) on `AxisDescriptor` (`std::nullopt` default; `0` new dependencies; exported automatically as `axis_coord` + `neuralyzer_axis_unit` metadata by `Tensor_Data_Parquet` / `Tensor_Data_CSV`—see [Headless Tutorial CLI & IO Quick Wins (`Step 1.5a`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-15a-specification-headless-tutorial-cli--io-quick-wins-python---datamanagerpipelinerunner---parquetcsv)).
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):** `Phase 6A` builds atop [`tensor_design_hardening_and_fuzzing_roadmap.md`](../TensorDesign/tensor_design_hardening_and_fuzzing_roadmap.md) (`[STANDALONE-PREREQ]` owning `CompiledTensorDesignPlan` over `IPayloadProvider` + pre-resolved `EntityId`s, detached row-interval snapshots, exact slot-0 `RowType::TimeFrame`/ragged mappings, adjoint `row_pipeline_json` stencils, and dual-engine fuzzing) to add `SufficiencyBundlePreset::PointProcessCountExposure` and vectorized multi-column `PeriEventTimeGridAggregator` (`DigitalEventSeries` bin counts or `AnalogTimeSeries` offset samples in physical `ClockTicks` $\to$ `[N_trials, T_bins]` `TensorData` with `UniformAxisScale` on axis 1); `Phase 6B` wires Tier-1 `GroupRole::ContainerCohort` and `OpInputKind::ConditionFactor` into `TensorDesignSpec` (`RowType::ContainerCohort` + `ConditionFactorId` edges).
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/algorithms/` & `core/TensorColumnBuilders.cpp`, `Phase 6A`):** Passes row-source `ClockTicks` directly into `AnalogTimeSeries::getAtTime(ClockTicks)` / `RaggedAnalogTimeSeries::getSpanAtTime(ClockTicks)` in `TensorColumnBuilders` (deleting `sampleTimesToTimeFrameIndices`; see [`tensor_design_hardening_and_fuzzing_roadmap.md`](../TensorDesign/tensor_design_hardening_and_fuzzing_roadmap.md); sub-frame interpolation deferred to `Diagnostics Level 4` `ClockSyncJitterModel`), and owns pure container transforms for trial collapse/scaling (`CollapseTrialTensor`), 1D kernel smoothing with $t=0$ boundary policy (`SmoothTensorAxis`), baseline/axis normalization (`NormalizeTensorAxis`), gap-aware IIR/zero-phase filtering (`AnalogFilter` wrapping `DataManager/utils/filter/FilterFactory.hpp`), `ClockTicks` interval trimming (`AdjustDigitalIntervals`, applied as an upstream `TransformsV2` `OpNode` so `min_duration_ticks` can freely drop short eroded bouts rather than colliding with fixed-row per-column `row_pipeline_json`), and lag-curve autocorrelation (`Autocorrelation`), plus `TransformCouplingCatalog` stencils.
  * **`DataManager` (`Tier 2` — `src/DataManager/TimeSeriesPropertyTags.hpp` `DerivedPropertyCache` tags, `Phase 6A`):** Memoizes scalar whole-session robust dispersion (`MAD` / quantiles), high-frequency measurement noise floor (`MAD(Delta^2 x) / sqrt(6)`), and integrated autocorrelation ($\tau_{\mathrm{ACF}}$, $N_{\mathrm{eff}}$) keyed automatically by `(EntityId, edit_version)` alongside `GapSegmentsTag.hpp` (consumable by both `TransformsV2` and `Diagnostics` with zero circular CMake links).
* **Non-Goals / Forbidden Knowledge:** **Zero new static libraries** (`src/EventRateEstimation/` is not created), **zero non-`DataObject` rate/checkpoint wrapper structs**, **zero duplicate `TensorDesign` execution engines inside `Diagnostics`**, and **zero new CLI commands or `CompiledShadowDag` `OpNode` categories**. `Entity` and `TensorData` (`Tier 1`) stay completely unaware of rate estimation, filtering, and `Diagnostics`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Entity` | `Tier 1` | **`Phase 6A` MODIFY:** `EntityRegistry.hpp` (`findConsumerOps(VersionedEntityId, std::string_view)`) | `None` | `EntityRegistry` + consumers |
| `TensorData` | `Tier 1` | **`Phase 6A` MODIFY:** `DimensionDescriptor.hpp` (`UniformAxisScale`, `ExplicitAxisCenters`, `AxisScale`, `AxisDescriptor::scale`) | `None` | `TensorData` + tensor consumers |
| `TensorDesign` | `Tier 2` | **`Phase 6A` NEW:** `CompiledTensorDesignPlan.hpp` (`IPayloadProvider` + `ClockTicks` cross-clock execution shared w/ `CompiledShadowDag`)<br>**`Phase 6A` MODIFY:** `TensorDesignSpec.hpp` (`SufficiencyBundlePreset`), `Presets/BuiltInPresets.hpp` (`PeriEventTimeGridAggregator`)<br>**`Phase 6B` MODIFY:** `TensorDesignSpec.hpp` (`RowType::ContainerCohort`, `GroupId row_cohort_group_id`, `ConditionFactorId condition_factor_id`) | `None` (already links `Entity` & `TransformsV2`) | `TensorDesign`, `Diagnostics`, + `TableDesignerWidget` |
| `TransformsV2` | `Tier 2` | **`Phase 6A` MODIFY:** `core/TensorColumnBuilders.cpp` (`ClockTicks` cross-clock timestamp/offset conversion)<br>**`Phase 6A` NEW:** `algorithms/TensorTrialSummary/{CollapseTrialTensor,SmoothTensorAxis,NormalizeTensorAxis}.hpp`, `algorithms/AnalogFilter/AnalogFilter.hpp`, `algorithms/AdjustDigitalIntervals/AdjustDigitalIntervals.hpp`, `algorithms/Autocorrelation/Autocorrelation.hpp` | `None` (already links `DataManager` `FilterFactory`, `TensorData`, `DigitalTimeSeries`) | `TransformsV2` only (`0` downstream header churn) |
| `PSTHWidget` / `HeatmapWidget` | `Tier 3` | Migrate off legacy `Plots/Common/EventRateEstimation` (`RateEstimate`, `PerTrialData`, `RateUncertainty` stubs) onto `bindDetachedPreview` `TensorData` | **`- EventRateEstimation`** (retires stub library once migrated) | Leaf plot widgets only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY (Phase 6A / Diagnostics Step 1.6): src/Entity/EntityRegistry.hpp
// Forward consumer discovery with automatic edit_version staleness filtering (replaces UncertaintyStore).
class EntityRegistry : public std::enable_shared_from_this<EntityRegistry> {
public:
    /// Return all OpNodes consuming exact `source` (`version == 0` resolves current `editVersion`)
    /// whose produced target containers remain alive at their recorded `OpOutputEdge::target.version`,
    /// optionally filtered to nodes whose first `StepRecipe::operation_name == operation_name`.
    [[nodiscard]] std::vector<Neuralyzer::Entity::Lineage::OpNode> findConsumerOps(
            VersionedEntityId source,
            std::string_view operation_name = {}) const;
};

// NEW (Phase 6A): src/TensorDesign/CompiledTensorDesignPlan.hpp
// Single IPayloadProvider-backed TensorDesign compiler/evaluator shared by TensorDesignBuilder and
// Diagnostics::CompiledShadowDag (eliminating CompiledShadowDag.cpp's duplicate evaluator and
// enforcing physical ClockTicks conversion whenever row_source and column TimeFrames differ).
namespace Neuralyzer::TensorDesign {
class CompiledTensorDesignPlan {
public:
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromOpNode(Entity::Lineage::OpNode const & op,
                      VersionedEntityId output_vid,
                      EntityRegistry const & registry);

    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateMaterialized(IPayloadProvider const & payloads) const;
};
} // namespace Neuralyzer::TensorDesign

// MODIFY (Phase 6A): src/DataObjects/Tensors/DimensionDescriptor.hpp
struct UniformAxisScale {
    double start = 0.0;     ///< Coordinate of index 0 (e.g., -199.0)
    double step = 1.0;      ///< Spacing per index (e.g., 2.0)
    std::string unit{};     ///< Physical unit label (e.g., "ms", "Hz", "um")
};

struct ExplicitAxisCenters {
    std::vector<double> centers;
    std::string unit{};
};

using AxisScale = std::variant<UniformAxisScale, ExplicitAxisCenters>;

struct AxisDescriptor {
    std::string name;
    std::size_t size = 0;
    std::optional<AxisScale> scale{}; ///< Optional physical coordinates; nullopt preserves legacy equality
    bool operator==(AxisDescriptor const & other) const = default;
};

// MODIFY (Phase 6A + Phase 6B): src/TensorDesign/TensorDesignSpec.hpp
namespace Neuralyzer::TensorDesign {

enum class RowType : std::uint8_t {
    None,
    Interval,
    Timestamp,
    Ordinal,
    DerivedFromSource,
    TimeFrame,
    ContainerCohort ///< (Phase 6B) Iterates GroupRole::ContainerCohort GroupId -> RowType::EntityId population table
};

enum class SufficiencyBundlePreset : std::uint8_t {
    None = 0,
    PointProcessCountExposure = 1 ///< (Phase 6A) Emits paired ["rate_hz", "spike_count", "exposure_sec", "trial_visits"]
};

struct TensorDesignSpec {
    std::string tensor_key;
    std::string output_time_key = "default";
    std::string row_source_key;
    std::string row_time_key;
    GroupId row_cohort_group_id{0}; ///< (Phase 6B) Active when row_type == RowType::ContainerCohort
    RowType row_type = RowType::None;
    std::vector<TensorBuilders::ColumnRecipe> columns;
    std::optional<AxisScale> column_axis_scale{}; ///< (Phase 6A) Populated by peri_event_time_grid presets
    SufficiencyBundlePreset sufficiency_preset = SufficiencyBundlePreset::None;
};
} // namespace Neuralyzer::TensorDesign

// NEW (Phase 6A — TransformsV2 Container Transforms Replacing EventRateEstimation & Legacy v1 Filters):
// src/TransformsV2/algorithms/TensorTrialSummary/CollapseTrialTensor.hpp
namespace Neuralyzer::Transforms::V2 {

enum class TrialCollapseMode : std::uint8_t {
    FiringRateHz = 0,  ///< sum(counts) / (N_trials * bin_width_sec) -> [T_bins, 1] preserving AxisScale
    CountPerTrial = 1, ///< sum(counts) / N_trials -> [T_bins, 1]
    RawCount = 2,      ///< sum(counts) -> [T_bins, 1]
    MeanAnalog = 3     ///< finite mean across N_trials -> [T_bins, 1] (for peri-event photometry/analog)
};

struct CollapseTrialTensorParams {
    TrialCollapseMode mode = TrialCollapseMode::FiringRateHz;
    SampleRateHz ticks_per_second{1000.0}; ///< Excluded from Sobol sweeps via IntrinsicFieldRole::PhysicalConstant
};

// src/TransformsV2/algorithms/TensorTrialSummary/SmoothTensorAxis.hpp
enum class KernelBoundaryPolicy : std::uint8_t {
    Symmetric = 0,        ///< Standard two-sided Gaussian (WindowStencil::future_extent > 0)
    SplitAtZero = 1,      ///< Convolves AxisScale < 0 and >= 0 separately (eliminates acausal t = 0 bleed)
    CausalExponential = 2 ///< One-sided causal decay exp(-dt / bandwidth) (future_extent == 0)
};

struct SmoothTensorAxisParams {
    KernelBoundaryPolicy policy = KernelBoundaryPolicy::SplitAtZero;
    PositiveDouble bandwidth{12.0}; ///< In AxisScale units (or bins when AxisScale absent); log-perturbed in Sobol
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
// Applied as an upstream TransformsV2 OpNode on DigitalIntervalSeries (allowing min_duration_ticks
// to drop short eroded bouts cleanly so intermediate N^(k) varies before BuildTensorDesign).
struct AdjustDigitalIntervalsParams {
    ClockTicks erode_start_ticks{0};   ///< Positive trims inward from interval start (Gotcha 1 boundary stress test)
    ClockTicks erode_end_ticks{0};     ///< Positive trims inward from interval end
    ClockTicks min_duration_ticks{1};  ///< Drops intervals shorter than threshold after adjustment
};
} // namespace Neuralyzer::Transforms::V2
```

#### 4. Alternatives Considered & Sub-Steps (`Phase 6A` vs. `Phase 6B`)
* **Alternatives Considered:**
  * *Selected:* Represent per-trial matrices (`[N_trials, T_bins]`) and collapsed curves (`[T_bins, 1]`) directly as `TensorData` produced by one shared `IPayloadProvider`-backed `CompiledTensorDesignPlan` (`peri_event_time_grid`) + `TransformsV2` (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`), keeping `GatherResult<T>` strictly ephemeral inside `TensorColumnBuilders`.
  * *Rejected:* (a) Extracting Tier-3 `EventRateEstimation` into a separate Tier-2 CMake library with custom `PerTrialRateCheckpoint` / `RateEstimate` structs, a dedicated `BuildPeriEventRate` command, and a third `"PeriEventRate"` `OpNode` type in `CompiledShadowDag` (duplicates `TensorData` storage, version tracking, CSV/Parquet export, and shadow replay); (b) maintaining a second hand-rolled `TensorDesign` evaluator inside `Diagnostics/ShadowDag/CompiledShadowDag.cpp` (forces double implementation of `peri_event_time_grid`, `AxisScale`, `row_pipeline_json`, `pipeline_value_bindings`, and cross-clock `ClockTicks` sampling); (c) leaving IIR filtering solely in legacy v1 `DataManager/transforms/AnalogFilter` (invisible to `TransformsV2`, `ParameterSchema` `FieldTypes`, `TransformCouplingCatalog`, `ShadowOracle`, and `CompiledShadowDag`).
* **Step 6A.1 (`🟢 Pre-Level-2` — `EntityRegistry::findConsumerOps` + `[STANDALONE-PREREQ]` `TensorData` / `TensorDesign` Consolidation):** Add `EntityRegistry::findConsumerOps`, and land the three unblocked `[STANDALONE-PREREQ]` pieces: (a) `AxisScale` on `AxisDescriptor` (+ CSV/Parquet `"axis_coord"` export), (b) unified `CompiledTensorDesignPlan` + `TensorColumnBuilders` cross-clock `ClockTicks` conversion shared by `TensorDesignBuilder` and `CompiledShadowDag`, and (c) `SufficiencyBundlePreset::PointProcessCountExposure` + vectorized `PeriEventTimeGridAggregator` (`[N_trials, T_bins]` `TensorData`).
* **Step 6A.2 (`🟢 Pre-Level-2` — `[STANDALONE-PREREQ]` `TransformsV2` Rate/Filter/Interval Algorithms + Plot Migration):** Add the six self-contained `[STANDALONE-PREREQ]` `TransformsV2` container transforms (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `Autocorrelation`) with `TransformCouplingCatalog` stencils + `DerivedPropertyCache` tags (`SignalDispersionTag`, `EmpiricalNoiseFloorTag`, `AutocorrelationSummaryTag`), then migrate `PSTHWidget`/`HeatmapWidget` onto `bindDetachedPreview` `TensorData` (retiring the `RateUncertainty` / `GaussianKernelParams` stubs).
* **Step 6B.1 (`Pre-Level-5`):** Wire existing Tier-1 `GroupRole::ContainerCohort` and `OpInputKind::ConditionFactor` into `TensorDesign` (`RowType::ContainerCohort` 400-unit `RowType::EntityId` tables + `ConditionFactor` group-mean residualization) and `CompiledTensorDesignPlan`.

---

## 4. Active Wave Sequencing & Risk Matrix (`Track B Phases 4–6`)

| Wave | Step | Target(s) & Tier | Component | Risk | Primary Correctness & Performance Gate |
| :---: | :---: | :--- | :--- | :---: | :--- |
| **Done** | **4.1** | `Entity` (`Tier 1`) | `AffineBijection1To1`, `BitmaskSurvivor1To1`, `PiecewiseRunMap`, `TimeGroupedMapping` | 🟢 Done | `✅ Complete` — 64/512-bit rank/select boundary tests; `< 100 ns` lookup & `<= 27 KB` at $N = 200{,}000$. |
| **Done** | **4.2** | `Entity` (`Tier 1`), `TransformsV2` (`Tier 2`) | `CouplingStencil`, `ClockTicksWindow` dilation, & external `TransformCouplingCatalog` | 🟢 Done | `✅ Complete` — $O(M)$ backward support & forward taint dilation across multi-rate `TimeFrame` clocks. |
| **Done** | **5.1** | `Entity` (`Tier 1`), `DataManager` & `Commands` (`Tier 2`) | Bipartite `OpNode` arena, `EntityId`-keyed `FileOriginRecord` / `GeneratorRecipeRecord`, delete v1 `Lineage*` | 🟢 Done | `✅ Complete` — Acyclic versioned DAG, `ManualInMemory` guard, `RenameData`-safe `SavePathResolver`, `Bugs E1–E3` green. |
| **Done** | **5.2** | `TransformsV2`, `TensorDesign` (`Tier 2`) | Cached `TypedParamExecutor::executeBatch`, bulk SoA ragged `finalize()`, & bound-only `OpNode` commit | 🟢 Done | `✅ Complete` — `0` per-element hash lookups, `0` `EntityRegistry` locks on unbound worker replays, exact survivor bitsets. |
| **Done** | **5.3** | `Commands` (`Tier 2`), `Entity` (`Tier 1`) | `CloneData`, `CopyByEntityIds`, `Copy*`/`Move*`/`SetTimeFrame` `OpNode`s, & `exportProvenanceMermaid()`/`Dot()` | 🟢 Done | `✅ Complete` — 1,000-seed `ShadowOracle` command fuzzer + multi-hop DAG exporters. |
| **Done** | **5.4a–5.4e** | `Entity`, `DigitalTimeSeries`, `RaggedTimeSeries` (`Tier 1`), `DataManager`, `Commands` (`Tier 2`) | Zero-alloc `SortedSpliceReceipt`, single-pass `Removal`/`Transfer`/`CopyReceipt`, `commands::detail::mutateContainerInPlace`, & zero-copy `owning*Span()` retirement/revisions | 🟢 Done | `✅ Complete` — `0` hot-loop heap allocs on discarded splices; `0` tracking-only `materialize()`/vector copies in `Commands` & `DataManager.cpp`; `27 / 27` command fuzzer parity. |
| **Pre-Level-2**<br>*(Active Next)* | **6A.1** | `TensorData` (`Tier 1`), `TensorDesign` (`Tier 2`) | `AxisScale`, `(spike_count, exposure_sec)` sufficiency preset, & vectorized `peri_event_time_grid` (`-> [N_trials, T_bins]` `TensorData`) | 🟢 Low | Physical millisecond `AxisScale` Parquet/CSV round-trip + `[N_trials, T_bins]` `CompiledShadowDag` replay across variable trigger counts. |
| **Pre-Level-2**<br>*(Active Next)* | **6A.2** | `TransformsV2`, `DataManager` (`Tier 2`), `PSTHWidget`/`HeatmapWidget` (`Tier 3`) | `CollapseTrialTensor`, `SmoothTensorAxis` (`SplitAtZero`), `NormalizeTensorAxis`, `AnalogFilter`, `AdjustDigitalIntervals`, `Autocorrelation` + `DerivedPropertyCache` tags | 🟢 Low | `0` new `TransformFuzzCatalog` lines (auto-discovered, Laws M1/M2 green); `< 1 ms` 60 FPS `bindDetachedPreview` slider updates (`0` new `EntityRegistry` slots). |
| **Pre-Level-5** | **6B.1** | `TensorDesign` (`Tier 2`) | `RowType::ContainerCohort` (400-unit tables) & `OpInputKind::ConditionFactor` edges *(w/ Diagnostics Level 5)* | 🟢 Low | 400-unit `RowType::EntityId` population table + condition-factor invalidation (`< 2 ms`). |

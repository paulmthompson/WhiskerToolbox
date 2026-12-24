# Entity & Lineage System v2 — Active Roadmap (`Track B Phase 6`)

> **Status:** **Track A (`Phases 0–3`), `ShadowOracle` v2 `Phases S1–S3` (`27 / 27` commands + `ICommandObserver`), Command Observer `Phases C1–C4`, and Track B `Phases 4–5` (`IndexMappings`, `CouplingStencil`, `ProvenanceDag` `OpNode` arena, batched `TransformsV2`, command/undo `OpNode`s, `CloneData` + `CopyByEntityIds`, Mermaid/DOT/JSON DAG exporters, container-owned mutation receipts `Steps 5.4a–5.4d`, and zero-copy `owning*Span()` retirement/revision spans `Step 5.4e`) are 100% complete**; all completed design rationale and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Next Entry Points:**
> 1. **Track B `Phase 6` (`Steps 6.1–6.2` — `🟢 Active Next Here`):** `AxisScale`, `RowType::ContainerCohort`, sufficiency bundles, & Tier-2 `ClockTicks`-aligned `EventRateEstimation` per-trial `TensorData` checkpoints (co-executing with [Propagated Uncertainty & Diagnostics (`Levels 2–5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#2-5-level-cumulative-syllabus--case-study-map) and [`ShadowOracle` `Phase S5`](shadow_oracle_v2_roadmap.md#phase-s5-coverage-guided-google-fuzztest-integration-trace-shrinking--n--200000-big-o-gate-wave-3) in parallel!)
> 2. **[Inspector & Viewer Widget Command-Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md)** (`Phases C1–C4` and `Phases W1–W3` are merged; `Phase W4` covers remaining commit-on-release canvas gestures and derived inference/transform writes)  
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
3. **`ClockTicks` at Cross-Object Boundaries (`TimeFrameIndex` Strictly Internal):**
   - Cross-container alignment (`CouplingStencil` cross-clock dilation, `EventRateEstimation`, `GatherResult`, `TensorColumnBuilders`) passes `ClockTicks` / `ClockTicksInterval` (or pairs offsets explicitly with `TimeFrame const &`); naked `TimeFrameIndex` values never cross clock boundaries.
4. **Three Explicit Write Modes & `ContainerOrigin::ManualInMemory` Protection:**
   - `NewContainer` (`Mode 1`), `InPlaceRevision` (`Mode 2`: defaults to `Mode 1` when `ContainerOrigin::ManualInMemory` would be clobbered without disk/generator backing), and `WholesaleReplacement` (`Mode 3`: clears `FileOrigin` / `GeneratorRecipe` on the replaced key).
5. **Pure Transform Math & External Sidecar Policies:**
   - Transform kernels stay 100% pure (`Out = F(In, Params)`). Temporal `CouplingStencil` extraction (`TransformCouplingCatalog` in `TransformsV2`) and hyperparameter sensitivity (`TransformSensitivityRegistry` in `Diagnostics`) live in external registries keyed by transform name.
6. **Uncollapsed Per-Trial Consumer Checkpoints & Two Ensemble Regimes:**
   - Summary builders return a `std::shared_ptr` lease on the **uncollapsed per-trial `TensorData`** (`[n_trials, T_bins]`) alongside the collapsed preview `TensorData`, supporting both `< 0.2 ms` 60 FPS slider updates and single-trial QC audits, while ensemble aggregation distinguishes fixed-grid ($N^{(k)} \equiv N$) from variable-cardinality `row_source` estimand functionals ($T(\text{TensorData}^{(k)}) \in \mathbb{R}^p$ + `n_degenerate_draws`).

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

---

## 3. Active Implementation Plan (`Track B Phase 6`)

*(Completed `Phase 5` (`Steps 5.1–5.4e`) is documented in [ProvenanceDag.qmd](Lineage/ProvenanceDag.qmd) and [IndexMappings.qmd](Lineage/IndexMappings.qmd), and archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).)*

### Phase 6: Unified `TensorData` Summary Contract & Per-Trial Checkpoint Leases

* **Parallel Split:** `Steps 6.1a & 6.2a` depend **only on completed Track A** (`0` `OpNode` dependency) and co-execute in parallel with [Propagated Uncertainty & Diagnostics (`Levels 1.5–2`)](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15); remaining `ConditionFactor` / `TensorRateSummary` `OpNode` and variable-cardinality estimand wiring (`Steps 6.1b & 6.2b`) powers `Levels 2–5`.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`TensorData` (`Tier 1` — `src/DataObjects/Tensors/DimensionDescriptor.hpp`):** Owns optional numeric axis coordinate scales (`AxisScale`) on `AxisDescriptor` (`std::nullopt` default; `0` new dependencies).
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):** Owns `RowType::ContainerCohort` (`GroupId` $\to$ `RowType::EntityId` population tables) and multi-column sufficiency bundle expansion (`["rate_hz", "spike_count", "exposure_sec", "trial_visits"]`).
  * **`EventRateEstimation` (`Tier 2` — extracted from Tier-3 `src/WhiskerToolbox/Plots/Common/EventRateEstimation/` $\to$ `src/EventRateEstimation/`):** Owns Qt-free, `ClockTicks`-aligned per-trial gathering into uncollapsed `[n_trials, T_bins]` `TensorData` checkpoints (`std::shared_ptr` consumer leases) and `< 0.2 ms` terminal trial-collapse/smoothing onto single-slot `bindDetachedPreview` `TensorData` outputs.
* **Non-Goals / Forbidden Knowledge:** `EventRateEstimation` drops its upward Tier-3 `PlotAlignmentWidget` link dependency so `Diagnostics` (`Tier 2`) and headless tests can consume it with zero Qt dependencies; `TensorData` (`Tier 1`) stays completely unaware of rate estimation, `Diagnostics`, or `PropagatedUncertainty`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TensorData` | `Tier 1` | **MODIFY:** `DimensionDescriptor.hpp` (`UniformAxisScale`, `ExplicitAxisCenters`, `AxisScale`, `AxisDescriptor::scale`) | `None` | `TensorData` + tensor consumers |
| `TensorDesign` | `Tier 2` | **MODIFY:** `TensorDesignSpec.hpp` (`RowType::ContainerCohort`, `GroupId row_cohort_group_id`, `SufficiencyBundleKind`) | `None` (already links `Entity` via `TransformsV2`) | `TensorDesign` + `TableDesignerWidget` |
| `EventRateEstimation` | `Tier 3 -> Tier 2` (`src/EventRateEstimation/`) | **NEW:** `TensorRateSummary.hpp` (`ClockTicksAlignmentWindow`, `PerTrialRateCheckpoint`, `collapseRateCheckpoint`) | **`- PlotAlignmentWidget`** (breaks Tier-3 Qt link!), **`+ WhiskerToolbox::TensorData`** | `PSTHWidget`, `HeatmapWidget`, `Diagnostics` |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/DataObjects/Tensors/DimensionDescriptor.hpp
struct UniformAxisScale {
    double start = 0.0;     ///< Coordinate of index 0 (e.g., -100.0)
    double step = 1.0;      ///< Spacing per index (e.g., 5.0)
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

// MODIFY: src/TensorDesign/TensorDesignSpec.hpp
namespace Neuralyzer::TensorDesign {

enum class RowType : std::uint8_t {
    None,
    Interval,
    Timestamp,
    Ordinal,
    DerivedFromSource,
    TimeFrame,
    ContainerCohort ///< Iterates GroupRole::ContainerCohort GroupId -> RowType::EntityId population table
};

enum class SufficiencyBundlePreset : std::uint8_t {
    None = 0,
    PointProcessCountExposure = 1 ///< Emits paired ["rate_hz", "spike_count", "exposure_sec", "trial_visits"]
};

struct TensorDesignSpec {
    std::string tensor_key;
    std::string output_time_key = "default";
    std::string row_source_key;
    std::string row_time_key;
    GroupId row_cohort_group_id{0}; ///< Active when row_type == RowType::ContainerCohort
    RowType row_type = RowType::None;
    std::vector<TensorBuilders::ColumnRecipe> columns;
    SufficiencyBundlePreset sufficiency_preset = SufficiencyBundlePreset::None;
};

} // namespace Neuralyzer::TensorDesign

// NEW (Tier-2 Extraction): src/EventRateEstimation/TensorRateSummary.hpp
namespace Neuralyzer::RateEstimation {

/// Cross-clock alignment window expressed strictly in physical ClockTicks relative to each trigger.
struct ClockTicksAlignmentWindow {
    ClockTicks pre_trigger{0};   ///< e.g., -200 ms in master ClockTicks
    ClockTicks post_trigger{0};  ///< e.g., +500 ms in master ClockTicks
    ClockTicks bin_width{1};
};

/// Uncollapsed per-trial checkpoint leased via std::shared_ptr by widgets & single-trial QC audits.
struct PerTrialRateCheckpoint {
    std::shared_ptr<TensorData> trial_spike_counts; ///< Shape: [n_trials, T_bins], RowType::Interval or EntityId
    std::shared_ptr<TensorData> trial_exposure_sec; ///< Shape: [n_trials, T_bins]
    std::uint64_t upstream_merkle_hash = 0;         ///< Invalidated when trigger/event/factor version changes
};

/// Gather triggers and events across arbitrary clocks via IPayloadProvider in physical ClockTicks.
[[nodiscard]] std::shared_ptr<PerTrialRateCheckpoint> gatherPerTrialRateCheckpoint(
        IPayloadProvider const & payloads,
        EntityId event_series_id,
        EntityId alignment_trigger_id,
        ClockTicksAlignmentWindow window);

/// < 0.2 ms terminal collapse + kernel smooth + normalization updating a single reused preview slot in place.
void collapseAndSmoothRateCheckpoint(
        PerTrialRateCheckpoint const & checkpoint,
        Plots::ScalingMode scaling,
        double gaussian_sigma_bins,
        TensorData & in_out_preview_tensor);

} // namespace Neuralyzer::RateEstimation
```

#### 4. Alternatives Considered & Sub-Steps (`Steps 6.1a/b, 6.2a/b`)
* **Alternatives Considered:**
  * *Selected:* Optional `AxisScale` on `AxisDescriptor` + Tier-2 `PerTrialRateCheckpoint` leased via `std::shared_ptr` + external `PropagatedUncertainty` sidecar (`UncertaintyStore` in `Diagnostics`, `(VersionedEntityId, source_label)`-keyed).
  * *Rejected:* (a) Leaving `EventRateEstimation` inside Tier-3 `src/WhiskerToolbox/Plots/Common/` linked to Qt `PlotAlignmentWidget` (blocks Tier-2 `Diagnostics` and headless tests); (b) embedding uncertainty/SE columns inside every `TensorData` matrix (pollutes `MLCore` PCA/clustering feature matrices with metadata columns).
* **Step 6.1a (`🟢 Wave 1`, Co-Impl w/ `Diagnostics Levels 4–5`):** Implement `AxisScale`, `RowType::ContainerCohort`, `SufficiencyBundlePreset::PointProcessCountExposure`, and deduplicate `TensorDesignBuilder`'s local `RowType` string helpers.
* **Step 6.2a (`🟢 Wave 1`, Co-Impl w/ `Diagnostics Levels 2–3`):** Extract `EventRateEstimation` to Tier-2 `src/EventRateEstimation/` (`- PlotAlignmentWidget`), implement `ClockTicks`-aligned `gatherPerTrialRateCheckpoint` + single-slot `bindDetachedPreview` `collapseAndSmoothRateCheckpoint`.
* **Steps 6.1b & 6.2b (`Wave 2/3` Glue — Building on Shipped `TensorDesign` Slot Edges):** `TensorDesignBuilder::registerDesignedTensor()` already emits `OpInputKind::DataContainer` (`mapping_input_slot = 0` for row sources and `slots 1..k` for feature columns) and `OpInputKind::TimeFrameClock` (consumed today by `CompiledShadowDag`). Remaining work adds `OpInputKind::ConditionFactor` + `RowType::ContainerCohort` edges on `TensorDesign`, emits `OpNode`s on `TensorRateSummary` (`EventRateEstimation`), wires `upstream_merkle_hash` + `ConditionFactorId` `edit_version` checkpoint invalidation, and connects fixed-grid vs. variable-cardinality estimand aggregation in `CompiledShadowDag`.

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
| **Wave 1/2**<br>*(Parallel)* | **6.1a** | `TensorData` (`Tier 1`), `TensorDesign` (`Tier 2`) | `AxisScale`, `RowType::ContainerCohort`, & `(spike_count, exposure_sec)` sufficiency presets *(w/ Diagnostics Levels 4–5)* | 🟢 Low | 400-unit `RowType::EntityId` population table & sufficiency bundle round-trip + CSV/R export. |
| **Wave 1/2**<br>*(Parallel)* | **6.2a** | `EventRateEstimation` (`Tier 2`) | Tier-2 Qt-free extraction (`- PlotAlignmentWidget`), `ClockTicks` `PerTrialRateCheckpoint`, 1-slot preview *(w/ Diagnostics Levels 2–3)* | 🟡 Medium | `< 1 ms` 60 FPS slider updates with `0` new `EntityRegistry` slots per drag; `PSTHWidget`/`HeatmapWidget` parity. |
| **Wave 2/3** | **6.1b / 6.2b** | `TensorDesign`, `EventRateEstimation`, `Diagnostics` (`Tier 2`) | `ConditionFactor` & `TensorRateSummary` `OpNode` edges (`TensorDesign` `DataContainer` `0..k` & `TimeFrameClock` already live), `merkle_hash` invalidation, & variable-cardinality estimands *(w/ Diagnostics Levels 2–5)* | 🟢 Low | Upstream slot & `DM_DataType` tracing for Gotchas 1, 3, 4 (`< 2 ms`) + variable-cardinality estimand aggregation. |

# Entity & Lineage System v2 — Active Roadmap (`Phase 3` & `Track B Phases 4–6`)

> **Status:** Track A Phases 0, 1, 2, & 3 (`Steps 0.1–0.2, 1.1–1.4, 2.1–2.5, 3.1–3.3`) and `ShadowOracle` v2 Phases `S1–S2` + Phase `S3` (`Steps S3a–S3c`: `18 / 21` commands) are **complete** (Phases 0–2 archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md)).  
> **Active Parallel Entry Points (`🟢 Wave 1 Ready Today` — Zero `OpNode` Dependency):**
> 1. **[`ShadowOracle` v2 `Phase S3`](shadow_oracle_v2_roadmap.md#3-active-implementation-plan-phases-s3s5)** (`Steps S3a–S3d`: open `FieldAnnotations` + intrinsic `FieldTypes`, test-side `CommandFuzzCatalog` sidecar + 4-cohort `ICommand` auto-fuzzing)
> 2. **Track B `Phase 4`** (`Steps 4.1–4.2`: `BitmaskSurvivor1To1` & `CouplingStencil`)
> 3. **Track B `Steps 6.1a & 6.2a` $\leftrightarrow$ [Diagnostics `Phase D1` (`Steps D1.1–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1)** (4 Trap Scenarios, headless `ClockTicks`-aligned `TensorData` summaries, `ContainerCohort` & sufficiency presets, Gotchas 5/6A/7-denom/8, & early CSV + `.R` export)  
> **Canonical Module Docs:** [Entity Library (`index.qmd`)](index.qmd) · [ContainerIdentity (`ContainerIdentity.qmd`)](ContainerIdentity.qmd) · [EntityGroupManager v2 (`EntityGroupManager.qmd`)](EntityGroupManager.qmd) · [IPayloadProvider & Write Modes (`../DataManager/IPayloadProvider.qmd`)](../DataManager/IPayloadProvider.qmd) · [Identity & Ownership Commands (`../Commands/identity_commands.qmd`)](../Commands/identity_commands.qmd) · [Entity Invariant Checker (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [Diagnostics & Uncertainty Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md)

---

## 1. Active Architectural Guardrails & Complexity Targets (Keep Active Through Phases 3–6)

| Core Query | Target Complexity | Mechanism |
| :--- | :--- | :--- |
| **1. Identity, Ownership & Liveness**<br>*"Is `EntityId e` alive, which `ContainerEntity` owns it, and what is its physical `ClockTicks`?"* | **$O(1)$** (array reads, `0` hash lookups in Tier 1) | Direct-indexed 12-byte `EntitySlot` arena (`owner_or_meta_idx` $\to$ `ContainerMeta`) + `IPayloadProvider::resolveEntityClockTicks(EntityId)` joining container Tier 1/2 `findTimeByEntityId(e)` with `TimeFrame::getTimeAtIndex`. |
| **2. Modification & Revision Count**<br>*"Was `e` or container `C` modified, and is my cached view/edge stale?"* | **$O(1)$** (integer compare) | Unified 1-based `uint32_t edit_version` (`version()`) in `EntitySlot` & `ContainerIdentity`, plus `VersionedEntityId { EntityId, uint32_t }`. |
| **3. Transitive Lineage & Neighbor Coupling**<br>*"Across $M$ manipulations on $N = 200{,}000$ elements, what upstream entities/times affect output $y$?"* | **$O(M)$** (or $O(M \log K)$ for $K$ sparse outliers; **independent of $N$**) | SoA index shortcuts (`AffineBijection1To1`, `BitmaskSurvivor1To1` rank/select, `PiecewiseRunMap`) + ~32-byte `CouplingStencil` + bipartite multi-in/out Merkle `OpNode` DAG in `EntityRegistry`. |

### Eight Non-Negotiable Architectural Rules

1. **Relational Container-ECS Split (`EntityRegistry` vs. Owning `DataObject` vs. `IPayloadProvider`):**
   - `EntityRegistry` is the single zero-payload authority for entity liveness, `EntityKind`, `edit_version`, containment (`owner_container_id` $\to$ `ContainerMeta`), `ContainerEntity` / `TimeFrameEntity` naming (`renameContainer`), chronological key history, sparse lazy `(clock_entity_id, TimeFrameIndex) <-> TimeEntity` interning, `catalogObservers()`, root anchor metadata (`FileOrigin` / `GeneratorRecipe`), and the `OpNode` provenance arena (retiring the v1 string-keyed `Lineage*` stack). It does **not** duplicate discrete-element `TimeFrameIndex` or intra-frame `local_index` (eliminated in `Step 3.3`).
   - Owning `DataObject` containers are the **sole** source of truth for discrete-element `TimeFrameIndex`, intra-frame storage order (`local_index`), and geometric/value payloads; `TimeFrame` is the **sole** source of truth for `TimeFrameIndex -> ClockTicks`.
   - `DataManager` indexes materialized payloads strictly by `EntityId` (`_data_by_id`, `_times_by_id`) and implements `IPayloadProvider` alongside thread-local replay overlays (`OverlayPayloadProvider`), joining `EntityRegistry` ownership $\to$ owning container `findTimeByEntityId` $\to$ `TimeFrame` inside `resolveEntityClockTicks(EntityId)`.
2. **Zero-Lock Unbound Construction & Single-Slot Detached Previews:**
   - Default-constructed, copied, CoW-view (`createView` / `createFullView`), and `ShadowReplay` `DataObject`s stay **unbound (`container_id = EntityId{0}`, `registry` expired)**—`0` mutex locks and `0` arena growth across $K = 1{,}000$ Monte Carlo draws.
   - Interactive 60 FPS widget previews allocate **one** unbound preview `ContainerEntity` (`bindDetachedPreview`) updated in place during slider drags (`0` new slots per drag), promoting in $O(1)$ via `renameContainer(id, key)` on save or tombstoning in `~DataObject()`.
3. **`ClockTicks` at Cross-Object Boundaries (`TimeFrameIndex` Strictly Internal):**
   - `TimeFrameIndex` is an internal storage offset valid *only* inside its owning `TimeFrame` (`TimeFrameEntity`); passing naked `TimeFrameIndex` or `TimeFrameInterval` values across external callers or between `DataObject`s is forbidden in new APIs.
   - Cross-object boundaries (`GatherResult`, `TensorColumnBuilders`, plots, `IPayloadProvider::resolveEntityClockTicks(EntityId)`) speak **`ClockTicks` / `ClockTicksInterval`**, and Shadow-DAG clock perturbation rebinds zero-copy CoW view handles (`withTimeFrame(perturbed_tf)`, `<= 4 KB`, `0` payload copies) per worker.
4. **Misuse-Resistant Live vs. Historical Lookups:**
   - Never expose ambiguous tombstone-returning `get(EntityId)` or fake `time_value = 0` on `ContainerEntity` / `TimeFrameEntity`. Use `IPayloadProvider::resolveEntityClockTicks(EntityId)` externally (container-authoritative across live edits and `OverlayPayloadProvider` jitter draws), `getSlotIfAlive(EntityId)` / `findLiveOwnership(EntityId)` / `ownerContainer(EntityId)` for live liveness and ownership checks, and explicitly named `getHistorical(EntityId)` (with `bool is_alive`) for provenance/undo/audit callers.
5. **Three Explicit Container Write Modes & `ContainerOrigin::ManualInMemory` Protection:**
   - **Mode 1 (`NewContainer`):** Out-of-place `A -> B` minting fresh contiguous `[base_id, base_id + N_B)` IDs.
   - **Mode 2 (`InPlaceRevision`):** Identity-preserving `A(v) -> A(v+1)` carrying surviving `_entity_ids` via `Affine1To1` / `BitmaskSurvivor1To1` and tombstoning only `0`-bit drops; defaults to Mode 1 when `A` has `ContainerOrigin::ManualInMemory` unless `allow_destructive_manual_overwrite` is explicitly requested.
   - **Mode 3 (`WholesaleReplacement`):** Bulk-tombstones prior owned elements before binding an unrelated replacement object.
6. **Pure Deterministic Transforms vs. External Container-Level Uncertainty + Batched Dispatch:**
   - Transform math functions never contain uncertainty branches, variants, or per-entity pointers. Source and output uncertainty models (`SourceUncertaintyVariant`, `OutputUncertaintyVariant`) attach at the **`ContainerEntity` / `TimeFrameEntity` level** in external sidecars (seeded perturbation draws, never `x ± CI` shifts that cancel under derivatives/angles).
   - `TypedParamExecutor` binds its typed callable once at construction (`0` per-element `ElementRegistry` string-hash lookups) and exposes `executeBatch(std::span<In const>, std::span<Out>)` so element-outer / $K$-draws-inner L1 micro-batches (`4–8 KB`) amortize virtual dispatch by $1{,}000\times$ and auto-vectorize (SIMD).
7. **Uncollapsed Per-Trial Consumer Checkpoints & Two Ensemble Regimes:**
   - Interactive summaries retain a `std::shared_ptr` lease on the **uncollapsed per-trial `TensorData`** (`GatherPerTrial`) rather than a collapsed 1D curve, powering both `< 0.2 ms` 60 FPS slider updates and single-trial QC audits (Gotchas 3, 4, 6).
   - Ensemble aggregation explicitly distinguishes **Fixed-Grid / Anchor-Row Targets** ($N^{(k)} \equiv N$) from **Cardinality-Changing `row_source` Targets** ($N^{(k)}$ varies under interval erosion or threshold fuzzing), evaluating fixed-dimension estimand functionals $T(\text{TensorData}^{(k)}) \in \mathbb{R}^p$ + `n_degenerate_draws`.
8. **Session-Preserving Logical Serialization & Honest R Handoff:**
   - Workspace save/load serializes groups, uncertainty specs, and `OpNode` DAGs by logical key/tuple/Merkle recipes rather than ephemeral session `EntityId`s, and exports paired sufficient statistics (`spike_count`, `exposure_sec`, `trial_visits`, `<col>_meas_sd`) for `brms` / `glmmTMB` / `mgcv` / `ashr`.

---

## 2. Completed Foundation Summary (`Track A Phases 0–2` — Archived)

All baseline audit details, rejected alternatives, and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md):

- [x] **Step 0.1 (`ShadowOracle` & `EntityInvariantChecker`)** — Production `validateEntityInvariants(dm)` bijection audit ([EntityInvariantChecker.qmd](../DataManager/Entity/EntityInvariantChecker.qmd)).
- [x] **Step 0.2 (`DataManagerEntityDataSource` $O(\log N)$ Lookups)** — Binary search + `prefix_max_end` overlapping-interval queries ([DataManagerEntityDataSource.qmd](../DataManager/Lineage/DataManagerEntityDataSource.qmd)).
- [x] **Step 1.1 (`EntityTypes.hpp` Core Types)** — `ContainerEntity`, `TimeFrameEntity`, `VersionedEntityId`, and exhaustive `constexpr` kind helpers ([index.qmd](index.qmd)).
- [x] **Step 1.2 (`EntityRegistry` Flat 24-Byte `EntitySlot` Arena & `ContainerMeta`)** — `~8.0 MB` at 200k entities + true 0-based `IntervalEntity` `local_index` ([index.qmd](index.qmd)).
- [x] **Step 1.3 (Owning-Storage Liveness, Ownership, & `local_index` Compaction)** — Fixed `Bugs A–G` across all 5 discrete containers while preserving CoW view safety.
- [x] **Step 1.4 (Batch `ensureIds()` & Contiguous `[base_id, base_id + N)` Fast Path)** — 200k-mask `DataManager::setData` acquires `m_mutex` **1** time.
- [x] **Step 2.1 (Unified 1-Based `version()` & Embedded `ContainerIdentity`)** — Embedded across all `DataObject`s + `TimeFrame`; deleted cached `_identity_data_key` strings; 1-slot detached preview reuse ([ContainerIdentity.qmd](ContainerIdentity.qmd)).
- [x] **Step 2.2 (`EntityRegistry` Naming Authority, `EntityId`-Primary `DataManager`, `IPayloadProvider`, & 3 Write Modes)** — `_data_by_id`/`_times_by_id`, `OverlayPayloadProvider`, and `ContainerOrigin::ManualInMemory` protection ([IPayloadProvider.qmd](../DataManager/IPayloadProvider.qmd)).
- [x] **Step 2.3 (Undoable Identity & Ownership Commands)** — `RenameData`, `RenameTimeFrame`, `SetTimeFrame`, `DeleteData`, `MoveByEntityIds`, `DeleteByEntityIds` + LIFO `undo()` fuzzer ([identity_commands.qmd](../Commands/identity_commands.qmd)).
- [x] **Step 2.4 (`EntityGroupManager` v2, `RowType::EntityId`, & Scatter Glyph `point_indices`)** — `ConditionFactor` + `ContainerCohort`, zero-copy `RowDescriptor::filterRows` across PCA/t-SNE/MLCore, and `TensorEntityId` scatter joins ([EntityGroupManager.qmd](EntityGroupManager.qmd)).
- [x] **Step 2.5 (Post-Phase 2 Seam Hardening: Lazy `TensorColumnBuilders` `RenameData` TDD Fix, `EntityDescriptor` Retirement, & Zero-Allocation `ClockTicks` / `EntityRegistry` Lookups)** — Bound lazy column closures by `ContainerEntity` `EntityId` + `IPayloadProvider`, fixed move/destruction-safe `LazyInvalidationRelay`, deleted `EntityDescriptor`/`EntityTupleKey`/`get()`/`getLive()`, and migrated callers to `trivially_copyable` `HistoricalEntityRecord`, `getSlotIfAlive`, and `resolveEntityClockTicks` (further simplified to 12-byte container-authoritative `findLiveOwnership` in `Step 3.3`; [TensorColumnBuilders.qmd](../transforms_v2/TensorColumnBuilders.qmd)).

---

## 3. Design Specifications for Remaining Phases (`Phase 3` & `Track B Phases 4–6`)

### 3.1 Container Storage Lookup Acceleration, $O(\log N)$ Overlapping Intervals, & Deduplicating Discrete-Element Coordinates From `EntityRegistry` (Phase 3)

In `OwningRaggedStorage`, `OwningDigitalEventStorage`, and `OwningDigitalIntervalStorage`, replace eager `std::unordered_map<EntityId, size_t>` maintenance (~77% of monotonic append cost) and linear overlapping-interval scans, then retire the v1 duplicate `(time_value, local_index)` tracking inside `EntityRegistry`:

1. **Tier 0 — Unbound / Sentinel `EntityId{0}` Fast Path (`0 bytes`, `0` work):**
   - Unbound temporary and `ShadowReplay` containers hold all `EntityId{0}` entries. Skipping `_entity_to_index` maintenance completely when `entity_id == EntityId{0}` eliminates wasted hash inserts and $O(N)$ tail-shift rewrites in `OwningDigitalEventStorage` and `OwningDigitalIntervalStorage`.
2. **Tier 1 — Contiguous Base-Offset Fast Path (`0 bytes`, `O(1)`):**
   - Track `std::optional<EntityId> _contiguous_base_id`. While `_entity_ids[i] == _contiguous_base_id->id + i` (~95% of fresh loads and transform outputs), `findByEntityId(id)` / `findTimeByEntityId(id)` resolves in one subtraction and bounds check (`id.id - _contiguous_base_id->id < _entity_ids.size()`). Out-of-order insertion, middle erasure, or `moveByEntityIds` clears `_contiguous_base_id` and marks `_entity_index_dirty = true`.
3. **Tier 2 — On-Demand Flat Hash Index (Lazy Materialization):**
   - Materialize `_entity_to_index` (flat open-addressed / reserved table, skipping `EntityId{0}`) **only** when `findByEntityId()` / `findTimeByEntityId()` or `removeByEntityId()` is called while `_contiguous_base_id == std::nullopt && _entity_index_dirty` (thread-safe for concurrent `const` readers in `RaggedStorage`). Transient pipeline intermediates pay **zero** hash build or teardown cost.
4. **$O(\log N)$ `prefix_max_end` Overlapping-Interval Queries Inside `OwningDigitalIntervalStorage`:**
   - Upgrade `OwningDigitalIntervalStorage::getOverlappingRangeImpl()` and `hasIntervalAtTimeImpl()` (`OwningDigitalIntervalStorage.cpp:194–227`) from their current $O(N)$ linear-scan fallback when `_assume_disjoint_intervals == false` to lazy/cached `prefix_max_end` binary search ($O(\log N + \text{matches})$), avoiding $O(N \cdot T \cdot K)$ blow-ups across overlapping peri-event windows.
5. **CoW Zero-Copy Ragged Views (`createView` / `createFullView` / `withTimeFrame`):**
   - `std::shared_ptr`-backed Copy-on-Write `RaggedStorageWrapper` and contiguous `(start_offset, count)` `ViewRaggedStorage` (`<= 4 KB`, unbound `ContainerIdentity`, `0` `Mask2D` / `Line2D` payload copies). *(Speculative per-`TimeFrameIndex` `versionAtTime(t)` stamps were intentionally omitted as YAGNI: `OpNode` DAG edges use container `version()`, single-element edits use `EntityRegistry::editVersion(EntityId)`, and cross-clock UI caches must speak `ClockTicks` rather than internal `TimeFrameIndex`.)*
6. **Owning Containers as Sole Temporal/Ordinal Source of Truth (`Step 3.3` — Deduplicating `EntityRegistry`):**
   - Once `Steps 3.1–3.2` make `findTimeByEntityId(EntityId)` $O(1)$ across all 5 discrete containers, remove discrete-element `time_value` (`8 B`), `local_index` (`4 B`), `ClockScopedStorageLocation`, `rebindKey`, `rebindOwnerAndIndex` (narrowed strictly to `rebindOwner(EntityId, EntityId new_owner_container_id)`), and discrete-element `m_tuple_buckets` entries from `EntityRegistry`:
     - **Memory & Minting Win:** `EntitySlot` shrinks from **`24 bytes` $\to$ `12 bytes`** (or `16 bytes` aligned; ~50% slot-arena reduction), and batch minting 200k discrete element IDs becomes a pure $O(1)$ counter bump + `m_slots.resize()` with **zero** hash-table inserts or probes.
     - **Sparse `TimeEntity` Interning Only:** Keep a small dedicated `(clock_entity_id, TimeFrameIndex) <-> EntityId` table in `EntityRegistry` **exclusively** for lazily tagged `EntityKind::TimeEntity` frames (since `TimeFrame` intentionally stores no per-tick `_entity_ids` array and `"frame #k of clock C"` is immutable).
     - **Overlay- & Realignment-Coherent `IPayloadProvider::resolveEntityClockTicks(EntityId)`:** Route `resolveEntityClockTicks`, `BuildScatterPoints`, and `LabelAssembler` through `EntityRegistry` (`owner_container_id`, `clock_entity_id`) $\to$ `IPayloadProvider::getLatestPayload(owner_container_id)` (`findTimeByEntityId`) $\to$ `IPayloadProvider::getClock(clock_entity_id)` (`getTimeAtIndex`). In-place timestamp edits (e.g., spike-waveform phase realignment) and worker-local `OverlayPayloadProvider` trigger-jitter draws stay 100% coherent without touching `EntityRegistry` (and batch scatter/label loops avoid per-row `EntityRegistry` mutex locks).
     - **Cold-Path Logical Group JSON Export/Import:** Pass `IPayloadProvider const &` to `EntityGroupManager::exportGroupsToJson` / `importGroupsFromJson` so cross-session `(owner_key, kind, time_value, local_index)` tuples are read from and resolved against the live owning containers at save/load time.
     - **Deleted Synchronization Surface:** Delete same-frame sibling `local_index` compaction and `rebindKey` hooks across `RaggedTimeSeries`, `DigitalEventSeries`, and `DigitalIntervalSeries`.

---

### 3.2 Compact SoA Lineage Index Shortcuts (Track B Phase 4.1)

Unify positional and `EntityId`-based lineage resolution around **SoA flat-index mappings** (`DstId -> DstIdx -> SrcIdx -> source._entity_ids[SrcIdx]`):

| Mapping Descriptor | Memory ($N = 200{,}000$) | Lookup Cost | When Used |
| :--- | :--- | :--- | :--- |
| **`AffineBijection1To1`** (`src_idx = dst_idx`) | **24 bytes** | **$O(1)$** | Total 1:1 element transforms (`MaskArea`, `LineLength`, `LineResample`, zero-drop `MaskToLine`). |
| **`BitmaskSurvivor1To1`** (1-bit/source + 512-bit prefix `popcount` checkpoints) | **~26.5 KB** (`0.13 B/elem`) | **$O(1)$** (`rank1` / `select1`) | 1:0 / 1:1 transforms with drops/failures (`MaskToLine` with 10% failures, `NaNPolicy::Drop`, threshold subsets). Replaces ~15+ MB / 360k-alloc `EntityMappedLineage`. |
| **`PiecewiseRunMap` + `SparseOutliers`** (`{dst_start, src_start, count}` + outlier pairs) | **$24 \times R$ B** + outliers | **$O(\log R)$** | Mostly-contiguous mappings (`CopyByTimeRange`, `MoveByTimeRange`, skeletonization where 1% of masks branch into 2–3 lines). |
| **`TimeGroupedMapping`** (`AllToOneByTime` / `OneToAllByTime` / `IntervalWindowGather`) | **32 bytes** (+ interval ref) | **$O(\log T)$** | Time-point reductions (`SumReduction`), event-to-interval windows, trial gathers (`GatherResult`). |

* **Chaining Across Unloaded DAG Intermediates:** Multi-hop resolution chains purely in flat-index space without keeping intermediate payloads or `_entity_ids` in RAM. When an intermediate `RaggedTimeSeries` adjacent to a `TimeGroupedMapping` is unloaded from `DataManager` (`IPayloadProvider::getPayload() == std::nullopt`), the `OpNode` retains a compact RLE `(TimeFrameIndex, count)` boundary summary so `flat_idx <-> TimeFrameIndex` translation remains exact.

---

### 3.3 Temporal Neighbor Coupling (`CouplingStencil`, Track B Phase 4.2)

Represent cross-time neighborhood dependencies in ~32 bytes per `OpNode` output edge (registered externally in a sidecar `TransformCouplingCatalog` keyed by `(transform_name, params_json)` so algorithm headers remain untouched):

```cpp
struct WindowStencil {
    std::int64_t past_extent{0};      ///< Lookback radius (TimeFrameIndex or ClockTicks)
    std::int64_t future_extent{0};    ///< Lookahead radius (0 if strictly causal; >0 flags Gotcha 6 t=0 bleed)
    bool in_clock_ticks{false};
    double noise_variance_gain{1.0};  ///< sum(w_i^2) for analytic SE scaling & N_eff (Gotchas 2 & 3)
    double second_moment_h2{0.0};     ///< sum(i^2 * w_i) for O(h^2 f'') smoothing-bias audit (Gotcha 6)
};

struct GlobalMomentCoupling {
    bool couples_all_times{true};     ///< ZScore mean/SD, Whitening/PCA covariance
    std::uint16_t estimated_dofs{1};
};

using CouplingStencil = std::variant<
    PointwiseCoupling,       // dt = 0 (elementwise scale, MaskArea)
    WindowStencil,           // [t - past, t + future] (FIR, GaussianSmooth, CentralDiff)
    IntervalWindowCoupling,  // row k <- [interval_k.start, interval_k.end]
    GlobalMomentCoupling     // whole-container moments (+ optional local WindowStencil)
>;
```

* **Additive $O(M)$ Window Dilation:** Backward support `resolveInfluenceWindow(id, [t0, t1])` and forward glitch-taint queries dilate `[t0, t1]` by $\big[\sum_m W_m^-, \sum_m W_m^+\big]$ in $O(M)$ arithmetic (converting across clocks via `ClockTicks` when `TimeFrameEntity` changes).

---

### 3.4 Bipartite Multi-In/Out `OpNode` Provenance Arena & Root Anchor Provenance (Track B Phase 5)

`EntityRegistry` houses the bipartite `(VersionedEntityId) <-> (OpNode)` arena and root `ContainerEntity` anchor recipes (`FileOrigin` / `GeneratorRecipe`), allowing retirement of the v1 string-keyed `Lineage*` stack:

1. **Bind-at-Dispatch `OpInputEdge`s, Fused `StepRecipe` Chains, & Semantic Roles:**
   ```cpp
   enum class OpInputRole : std::uint8_t {
       PrimarySignal = 0,        ///< Primary input (e.g., trace to uncropped AnalogTimeSeries for Gotcha 7)
       SecondarySignal = 1,      ///< Covariate / reference signal (full-TimeFrame Curvature including C_hat=0 for Gotcha 1)
       RowGateSource = 2,        ///< Row-defining interval/event gate (Contact C_hat=1 intervals for Gotcha 1 erosion)
       AlignmentTriggers = 3,    ///< Peri-event t=0 triggers (Gotcha 6 acausal bleed & trigger jitter)
       TimeFrameClock = 4,       ///< Source or target TimeFrameEntity clock
       ConditionFactorGroup = 5  ///< EntityGroupManager condition factor (records GroupDescriptor::edit_version for Gotcha 4)
   };

   struct OpInputEdge {
       VersionedEntityId source;
       OpInputRole role{};
       std::uint16_t input_slot_idx{0}; ///< Positional envelope input slot (`0` = primary `input_key`, `1..k` = `additional_input_keys` / `ColumnRecipe` bindings)
   };
   ```
   - Each `OpNode` records `small_vec<OpInputEdge> inputs`, `small_vec<OutputEdge> outputs` (`{VersionedEntityId target, MappingDescriptor, CouplingStencil}`), `small_vec<StepRecipe> steps` (supporting both single operations and `DataManagerPipelineExecutor` fused elementwise segments with a single composite `BitmaskSurvivor1To1` and summed `CouplingStencil`), and 64-bit `XXH3` `merkle_hash`.
   - **Zero-Overhead Unbound Worker Replay:** Standalone `pipeline.execute(unbound_input)` calls (including all $K$-draw `ShadowDagEvaluator` worker evaluations) check `input.identity().isBound()` and skip `OpNode` emission entirely (`0` locks, `0` arena growth); `OpNode`s commit strictly when bound `ContainerIdentity` endpoints are written or updated in `DataManager` / `bindDetachedPreview`.
   - **Dense Compiled-Subgraph Overlays:** `ShadowDagEvaluator` compiles an $M$-node ancestor subgraph and indexes worker `IPayloadProvider` overlays via dense `std::vector<DataTypeVariant>` slots (`0..M-1`) with reusable thread-local scratch buffers (`0` per-draw hash-map allocations, `0` `DataManager` clones).
2. **Root Anchor Provenance (`FileOrigin` / `GeneratorRecipe`), Payload Residency, & Consumer Checkpoints:**
   - `EntityRegistry` tracks `ContainerOrigin` (`ManualInMemory`, `LoadedFromFile`, `Synthesized`, `Derived`) plus `ContainerEntity`-keyed `FileOrigin` (`LoadData` / `JsonConfigLoading` $\to$ `SavePathResolver`, surviving `RenameData` and clearing automatically on Mode 3 `WholesaleReplacement`) and `GeneratorRecipe` (`{generator_name, params_json}` for `SynthesizeData`), enabling clean deletion of the ~1,200-line v1 string-keyed `LineageTypes` / `LineageRegistry` / `LineageResolver` / `EntityResolver` / `LineageRecorder` stack; `DataManager` (`IPayloadProvider`) tracks payload residency (`0 B` payload in RAM when an intermediate is unloaded while its `OpNode` recipe and compact index mapping remain in the DAG); consumer widgets hold `std::shared_ptr` leases on checkpoints without mutating `ContainerOrigin`.
3. **Zero-Qt Introspection Exporters:**
   - `toMermaid()`, `toDot()`, and `toJson()` render container nodes (`key`, `DM_DataType`, `v`, count, `ContainerOrigin`, residency) and `OpNode` boxes (`op_name`, `ParameterSchema` values, survivor ratio `198,412 / 200,000`, short `merkle_hash`).

---

### 3.5 Unified `TensorData` Summary Contract, Per-Trial Prefix Caching, & Ensemble Regimes (Track B Phase 6)

Converging summary builders (`EventRateEstimation`, spatial tuning grids, ACF, spectrograms) onto Qt-free builders returning **`TensorData`** provides one integration point for lineage, uncertainty, Gotchas 1–9 QC, `MLCore`, and R export:

1. **Optional Numeric Coordinate Scales on `AxisDescriptor` (`DimensionDescriptor.hpp`):**
   - Uniform `{double start, double step, std::string unit}` or explicit bin centers `std::vector<double>` (e.g., `"relative_time"` `{-100.0, 5.0, "ms"}` or `"frequency"` in `"Hz"`), paired with `RowDescriptor::fromIntervals(trials)`, `RowType::Ordinal`, or `RowDescriptor::fromEntityIds(unit_container_ids)`.
2. **`ContainerCohort` Row Sources & Multi-Column Sufficient-Statistic Bundles (`TensorDesignSpec`):**
   - **`ContainerCohort` (`GroupId`) Row Mode (Gotcha 8):** Iterates a cohort of `ContainerEntity` IDs (e.g., 400 `DigitalEventSeries` spike units) to materialize a `400 × M` `RowType::EntityId` population summary `TensorData` + per-unit `s_i` sidecar.
   - **Multi-Column Sufficiency Presets (Gotchas 3 & 5 + R Handoff):** Emit paired column bundles (`["rate_hz", "spike_count", "exposure_sec"]` + optional `"trial_visits"`) tagged with per-column derivation & exposure metadata `(ContainerId, col_idx)`.
   - Use intrinsic domain `FieldTypes.hpp` (`SampleRateHz`, `ChannelIndex`, `RandomSeed`, `PositiveDouble`) + `Diagnostics::TransformSensitivityRegistry` (`src/Diagnostics/Sampling/ParameterPerturbation.hpp`) so Sobol parameter fuzzing (Gotcha 9) skips hardware/selector facts and preserves coupled multi-parameter constraints without adding flags to `ParameterFieldDescriptor`.
3. **Leasing the Uncollapsed Per-Trial `TensorData` (`GatherPerTrial` $\to$ `CollapseTrials` $\to$ `Smooth` $\to$ `Scale`):**
   - Active widgets (`PSTHWidget`, `HeatmapWidget`) hold a `std::shared_ptr` consumer checkpoint lease on the **uncollapsed per-trial `TensorData`** (keyed by `merkle_hash`).
   - Slider drags (`Smooth(sigma)`, `Hz` vs. `Z-Score`) re-run only the terminal `< 0.2 ms` reduction/convolution across cached draws at 60 FPS (`0` new `EntityRegistry` slots via single-slot `bindDetachedPreview`), while single-trial audits (**Gotcha 3** raw-trial CV & `FEV`, **Gotcha 4** within-condition trial-swap & `SubtractConditionMean`, **Gotcha 6** leave-one-trial-out $h_{\mathrm{CV}}^*$) inspect the pinned per-trial checkpoint directly without re-gathering.
4. **Two Ensemble Aggregation Regimes & Variable-Cardinality Edge Cases (Gotchas 1, 2, 5, 9):**
   - **Regime 1 — Fixed-Grid / Anchor-Row Targets ($N^{(k)} \equiv N$):** Direct cell-by-cell moments/quantiles when target row coordinates are invariant across draws (PSTH relative-time bins, fixed `TimeFrame` rows, `ContainerCohort` unit rows).
   - **Regime 2 — Cardinality-Changing `row_source` Targets ($N^{(k)}$ Varies Across Draws):** When `row_source` lies downstream of interval erosion/jitter (short intervals $\le 2k$ vanish in Gotcha 1) or threshold fuzzing (`N^{(1)} \neq N^{(2)}` in Gotcha 9):
     1. *Row-level inspection:* Join surviving rows to unperturbed anchor `EntityId` / `ClockTicks` keys and report per-row survival probability alongside conditional `[q025, q975]`.
     2. *Summary / model estimands:* Evaluate a fixed-dimension **Target Estimand Functional** $T(\text{TensorData}^{(k)}) \in \mathbb{R}^p$ (slope $\hat{\beta}^{(k)}$, correlation $r^{(k)}$, condition contrast, or fixed-bin curve) *inside* each draw $k$ before taking ensemble quantiles.
     3. *Degenerate / zero-survivor draws:* Explicitly count `n_degenerate_draws` when extreme cliff draws yield $N^{(k)} < p_{\min}$ or zero covariate variance rather than silently propagating `NaN` or hiding cliff failures.
5. **Sidecar `OutputUncertaintyVariant` for Visualization & Lossless R Export:**
   - Stored in a companion sidecar keyed by `ContainerEntity` ID (outside `TensorData`'s numeric feature matrix): Parametric SEs (`<col>_meas_sd`), Quantile/Bias Bounds (`[ci_lower, ci_upper]`, `smoothing_bias`), or $K$-Draw Realization Ensembles (`brms::brm_multiple()` / specification-curve CSVs).

---

## 4. Active Step-by-Step Implementation Plan

### Track A — Container Lookup Acceleration & `EntityRegistry` Coordinate Deduplication

#### Phase 3: Container Lookup Acceleration & Container-Authoritative Temporal Positions

##### Step 3.1 — Shared `LazyEntityIdIndex`, `DigitalTimeSeries` Lookup & Batch-Erase Acceleration, & $O(\log N)$ `prefix_max_end` Overlapping Intervals (`Steps 3.1a–3.1d`) (`✅ Done`)

* **Step 3.1a — Shared Value-Semantic `LazyEntityIdIndex` in `src/Entity/` (`LazyEntityIdIndex.hpp`) (`✅ Done`):**
  * **Risk:** 🟢 **Low** (standalone header + dedicated multi-threaded unit test before touching containers; shared across `DigitalTimeSeries` and `Step 3.2` `OwningRaggedStorage`).
  * **Work:** Implement the 3-tier lookup & $O(1)$ mutation state machine (`onAppendBack`, `onInsertMiddle`, `onEraseAt`, `rebuildMetadataFromSpan`, `resetEmpty`):
    - **Tier 0 (`!id.isValid() || !_has_nonzero_ids`):** Immediate `std::nullopt` (`0` bytes, `0` atomics, `0` locks).
    - **Tier 1 (`_contiguous_base_id`):** `id.id - base` bounds check (`0` bytes, `0` atomics, `0` locks, `1` subtraction; `rebuildMetadataFromSpan` detects `[base, base + N)` in one zero-allocation pass).
    - **Tier 2 (Lazy thread-safe open-addressed flat table):** Power-of-2 `std::vector<Bucket>` (`key_id == 0` empty sentinel, load factor $\le 0.5$, zero node `malloc`s), guarded for concurrent `const` readers (CoW views & `ShadowDagEvaluator` workers) via `mutable std::atomic<bool> _flat_ready{false}` (acquire on read, double-checked `std::mutex` build on first Tier-2 miss, relaxed `false` store on exclusive non-`const` mutation) with custom copy/move special members preserving value semantics on CoW detach.
  * **Exit Gate:** `test_lazy_entity_id_index` passes Tier 0/1/2 transitions, copy/move CoW semantics, and an 8-thread concurrent `const`-reader stress test under ASan.

* **Step 3.1b — `DigitalEventSeries` Storage Upgrade (`Owning` & `RelativeOwning`) + $O(N)$ Batch `removeByEntityIds` (`✅ Done`):**
  * **Risk:** 🟡 **Medium** — Must keep `_events`, `_entity_ids`, CoW detaches, and `DigitalEventStorageCache` raw pointers coherent across all mutators.
  * **Work:** Replace `std::unordered_map<EntityId, size_t>` with `LazyEntityIdIndex` in `OwningDigitalEventStorage` and `RelativeOwningDigitalEventStorage` (eliminating 500 eager hash-map builds on 500-trial `GatherResult` slices and deleting the $O(N)$ per-edit tail-rewrite loops), add single-pass $O(N)$ `OwningDigitalEventStorage::removeByEntityIds(std::unordered_set<EntityId> const &)` for `moveByEntityIds` / `moveByEntityIdsAtTimes` (replacing $K \times O(N)$ erasures), and add `findTimeByEntityId(EntityId) const` for `Step 3.3`.
  * **Exit Gate:** Zero hash allocations on unbound / `RelativeOwning` / Tier-1 `setEntityIds` construction; `DigitalEventSeries` unit, CoW, `GatherResult`, and `ShadowOracle` v2 tests pass.

* **Step 3.1c — `DigitalIntervalSeries` `LazyEntityIdIndex`, Direct Bulk Construction, $O(\log N)$ Containment Pre-Check, & $O(N)$ Batch Erase (`✅ Done`):**
  * **Risk:** 🟡 **Medium** — Interacts with `IntervalLayout::Disjoint` coalescing/splitting vs. `IntervalLayout::Overlapping`.
  * **Work:** Replace `std::unordered_map<EntityId, size_t>` with `LazyEntityIdIndex` in `OwningDigitalIntervalStorage`; construct `OwningDigitalIntervalStorage(std::move(intervals))` directly in `DigitalIntervalSeries` vector constructors and `createOverlapping()` instead of looping `addInterval(..., EntityId{0})` $N$ times; add single-pass $O(N)$ `OwningDigitalIntervalStorage::removeByEntityIds(...)` for `deleteByEntityIds` / `moveByEntityIds`; replace the $O(N)$ `Disjoint` containment scan in `DigitalIntervalSeries::addEvent` with an $O(\log N)$ `upper_bound` predecessor check; and add `findStartTimeByEntityId(EntityId) const` for `Step 3.3`.
  * **Exit Gate:** Zero hash allocations on bulk construction and Tier-1 `setEntityIds`; `DigitalIntervalSeries` unit, CoW, and `ShadowOracle` v2 tests pass.

* **Step 3.1d — $O(\log N)$ `prefix_max_end` Overlapping-Interval Queries (`Owning`, `View`, & `DataManagerEntityDataSource`) (`✅ Done`):**
  * **Risk:** 🟡 **Medium** — Overlapping intervals sorted by `(start, end)` can contain non-overlapping interior index holes inside `[lo, hi)`, and every interval mutator must invalidate `_prefix_max_end_ready`.
  * **Work:**
    1. Fix `OwningDigitalIntervalStorage::hasIntervalAtTimeImpl(t)`: in `Disjoint` mode check only `_intervals[hi - 1].end >= t` ($O(\log N)$, `0` extra bytes, fixing the current $O(N)$ `begin()..it` scan); in `Overlapping` mode lazily build thread-safe `_prefix_max_end` (`acquire` flag + double-checked mutex, invalidated in $O(1)$ on mutation), compute `hi = upper_bound(starts, t)` and `lo = lower_bound(prefix_max_end[0..hi), t)`, and return `lo < hi` in pure $O(\log N)$.
    2. Upgrade `OwningDigitalIntervalStorage::getOverlappingRangeImpl(start, end)` when `!_assume_disjoint_intervals`: compute `hi = upper_bound(starts, end)` and `lo = lower_bound(prefix_max_end[0..hi), start)` (`lo` is guaranteed to be the exact first overlapping index whenever `lo < hi`), then scan backward from `hi - 1` down to `lo` for the last interval with `end >= start`, returning `{lo, last + 1}` without touching `[0, lo)` or `[hi, N)`.
    3. Narrow `ViewDigitalIntervalStorage::filterByOverlappingRange` and `DigitalIntervalSeries::createView` to scan only `[src_start, src_end)` (preserving zero-allocation `setContiguousRange(src_start, src_end)` whenever `[src_start, src_end)` has zero interior holes), and delegate `DataManagerEntityDataSource::getOverlappingCandidateBounds` to the container's built-in `prefix_max_end` query instead of maintaining a second string-keyed `_overlapping_cache`.
  * **Exit Gate:** Nested/hole overlapping-interval edge cases, CoW views-of-views, `<= 4 KB` zero-copy view benchmark contract, $N = 100{,}000$ stab/window latency gate, and `ShadowOracle` v2 pass.

##### Step 3.2 — `RaggedStorage` `LazyEntityIdIndex` & CoW Zero-Copy Views (`Steps 3.2a–3.2b`) (`✅ Done`)
* **Behavioral Risk:** 🔴 **High** — `OwningRaggedStorage`, `ViewRaggedStorage`, and `LazyRaggedStorage` underpin `PointData`, `LineData`, and `MaskData` and interact with `RaggedStorageCache` raw pointers.

* **Step 3.2a — `LazyEntityIdIndex` in `OwningRaggedStorage`, Incremental Removals, & `findTimeByEntityId` (`✅ Done`):**
  * **Risk:** 🟡 **Medium** — Must preserve `_time_ranges` block invariants when out-of-order timestamps place blocks out of chronological offset order in `_times`.
  * **Work:**
    1. Replace `std::unordered_map<EntityId, size_t> _entity_to_index` in `OwningRaggedStorage` with `LazyEntityIdIndex` (`onAppendBack` on tail appends; `onInsertAt` on middle inserts, deleting the $O(N)$ hash-bucket shift loop; `rebuildMetadataFromSpan` on `rebuildEntityIdsBatch` / `tryRebuildEntityIdsBatch` / `setEntityIdsInPlace` / `rebuildEntityIdsInPlace` for `0`-allocation Tier-1 registration; `resetEmpty` on `clear` / `clearEntityIdsInPlace`).
    2. Upgrade `removeByEntityId` (`onEraseAt` + incremental `_time_ranges` adjustment for blocks with `range.first > idx`), `removeAtTime` (incremental `_time_ranges` shift `-count` for blocks with `range.first >= end` + `onEraseRange`), and `removeByEntityIds` (`_rebuildTimeRangesOnly()` + `rebuildMetadataFromSpan`, `0` hash allocations).
    3. Expose `RaggedTimeSeries::findTimeByEntityId(EntityId) const` forwarding to `getTimeByEntityId(EntityId)` so all discrete containers share uniform lookup naming for `Step 3.3`.
  * **Exit Gate:** `BM_RaggedStorage_AppendMonotonic` drops ~70%+ (eliminating the 77% `_entity_to_index` bottleneck); `PointData` / `LineData` / `MaskData` unit tests and `ShadowOracle` v2 pass under ASan.

* **Step 3.2b — Copy-on-Write `RaggedStorageWrapper` & Contiguous Zero-Copy `ViewRaggedStorage` (`createView` / `createFullView` / `withTimeFrame`) (`✅ Done`):**
  * **Risk:** 🔴 **High** — Must refresh `RaggedTimeSeries::_cached_storage` raw pointers across every CoW detach and avoid detaching on no-op mutations.
  * **Work:**
    1. Upgrade `RaggedStorageWrapper::_impl` from `std::unique_ptr<StorageConcept>` to `std::shared_ptr<StorageConcept>` with `_detachOwningIfShared()`, guarding no-op mutations (`clear()` / `clearAll()` on empty, `removeByEntityId` / `removeByEntityIds` / `removeAtTime` / `getMutableData` with `0` matches) against unnecessary detaches, making `_cached_storage` non-`mutable` and eagerly refreshed across all constructors/mutators (`_assertCacheCoherent()`), and rejecting view/lazy mutations with `std::runtime_error`.
    2. Add contiguous `(start_offset, count)` slice mode, flat sorted `_local_time_ranges`, and `LazyEntityIdIndex` to `ViewRaggedStorage` (flattening view-of-a-view to depth 1 and delegating full-view `getTimeRange` directly to `_source` in $O(\log T)$), and expose `isView()`, `isStorageShared()`, `clearAll()`, `createView(start, end)`, `createView(entity_ids)`, `createFullView()`, and `withTimeFrame(std::shared_ptr<TimeFrame>)` (`<= 4 KB`, unbound `ContainerIdentity`) on `PointData`, `LineData`, and `MaskData`.
    3. Add CoW + 8-thread concurrent reader tests to `cow_view_safety.test.cpp`, `@perf_role RaggedTimeSeries::zero_copy_view` (`<= 4 KB`) and `CowViewContracts` Phase 6 tests, and enroll `PointData`, `LineData`, and `MaskData` views in `ShadowOracle` v2's `FrozenCowViewPool` (`Law A3`).
  * **Exit Gate:** `<= 4 KB` zero-copy view allocation contract, 8-thread concurrent reader + CoW detach stress tests, and `ShadowOracle` v2 (`52,000+` ops with `Law A3` ragged view pinning) pass under ASan/UBSan.

##### Step 3.3 — Deduplicate Discrete-Element `(time_value, local_index)` From `EntityRegistry` & Make `IPayloadProvider` Container-Authoritative (`✅ Done`)
* **Behavioral Risk:** 🟡 **Medium** — Touches `EntitySlot` layout, `EntityInvariantChecker`, `IPayloadProvider::resolveEntityClockTicks`, `BuildScatterPoints`, `LabelAssembler`, `EntityGroupManager` JSON export/import, and owning-storage delete/move hooks, all guarded directly by `ShadowOracle` v2 (`52,000+` ops) and 61+ `ctest` suites.
* **Work:**
  1. Stripped discrete-element `time_value`, `local_index`, `ClockScopedStorageLocation`, `rebindKey`, and discrete-element `m_tuple_buckets` hashing out of `EntityRegistry`, shrinking `EntitySlot` (`24 B -> 12 B`, `static_assert(sizeof(EntitySlot) == 12)`), replacing `rebindOwnerAndIndex` with pure ownership transfer `rebindOwner` / `rebindOwners`, adding coordinate-free `mintElementId` / `mintElementIds` / `ensureContainerElementIds` (`0` hash inserts, `1` mutex lock, `~3 MB` for 200k masks), and retaining a dedicated sparse `(clock_entity_id, TimeFrameIndex) <-> EntityId` table (`0` capacity until used) strictly for `EntityKind::TimeEntity`.
  2. Deleted sibling `local_index` compaction (`_compactSameFrameOrdinals`, `compactIntervalOrdinalsAtStart`) and `rebindKey` synchronization loops from `RaggedTimeSeries`, `DigitalEventSeries`, and `DigitalIntervalSeries`.
  3. Introduced `IElementCoordinateResolver` (`IPayloadProvider : public IElementCoordinateResolver`), updated `IPayloadProvider::resolveEntityClockTicks(EntityId)`, single-lock batch `resolveEntityStorageFrameIndices`, zero-lock `resolveContainerElementFrameIndices`, `BuildScatterPoints`, and `LabelAssembler` to resolve discrete-element `TimeFrameIndex` directly from the owning container (making timestamp realignment and `OverlayPayloadProvider` `putClock` / `putPayload` jitter draws automatically coherent while leaving `EntityRegistry` untouched), updated `EntityGroupManager::exportGroupsToJson` / `importGroupsFromJson` to accept `IElementCoordinateResolver const &` (`IPayloadProvider const &`), and updated `EntityInvariantChecker` + developer docs (`index.qmd`, `EntityGroupManager.qmd`, `IPayloadProvider.qmd`, `EntityInvariantChecker.qmd`).
* **Exit Gate (`✅ Verified`):** `sizeof(EntitySlot) == 12 <= 16` (`static_assert`), `timeEntityTableBucketCount() == 0` (`0` hash-table inserts) + `1` lock + `<= 4 MB` arena when batch-minting 200k discrete elements, overlay-jittered `OverlayPayloadProvider::resolveEntityClockTicks` returns perturbed `ClockTicks` across both `putClock` and `putPayload` overlays while leaving `EntityRegistry` untouched, `0` new `clang-tidy` warnings, and all `ctest` + `ShadowOracle` v2 (`52,000+` ops) + benchmark suites pass.

---

### Track B — Lineage v2, Bipartite Provenance DAG, & Unified `TensorData` Summaries (Phases 4–6)

#### Phase 4: Compact SoA Lineage Shortcuts & Temporal `CouplingStencil` Primitives (`🟢 Wave 1 — Ready Immediately in Parallel`)
* **Parallel Co-Execution:** Unblocked today by completed Track A. Can execute **in parallel** with [`ShadowOracle` `Phase S3` (`Steps S3a–S3d`)](shadow_oracle_v2_roadmap.md#3-active-implementation-plan-phases-s3s5) and [`Steps 6.1a / 6.2a` + Diagnostics `Phase D1`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1).

##### Step 4.1 — Implement `AffineBijection1To1`, `BitmaskSurvivor1To1` (Rank/Select), `PiecewiseRunMap`, & `TimeGroupedMapping`
* **Behavioral Risk:** 🟡 **Medium** — 64-bit word and 512-bit checkpoint boundary math in `rank1` / `select1` requires exhaustive edge-case testing.
* **Work:** Implement the four compact container-to-container index mappings (including sparse merge/split outlier pairs and RLE `(TimeFrameIndex, count)` boundary retention for unloaded `TimeGroupedMapping` intermediates) and property-test across sizes $0, 1, 63, 64, 65, 511, 512, 513, 200{,}000$ and drop rates $0\%\text{–}100\%$.
* **Exit Gate:** Forward and backward resolution (`resolveToSource` and `resolveByEntityId`) on 200k-element 10%-drop mappings execute in `< 100 ns` using `26.5 KB` total memory.

##### Step 4.2 — Implement `CouplingStencil` (`Pointwise`, `WindowStencil`, `IntervalWindow`, `GlobalMoment`) & Window Dilation
* **Behavioral Risk:** 🟢 **Low** — Pure additive temporal neighborhood arithmetic registered externally in `TransformCouplingCatalog`.
* **Diagnostics Co-Design:** `WindowStencil { past_extent, future_extent, noise_variance_gain, second_moment_h2 }` directly feeds effective-DOF $N_{\text{eff}}$ scaling and acausal `t = 0` bleed / terminal-shuffle checks in [Diagnostics `Steps D1.2, D2.2, & D3.4`](../architecture/uncertainty_and_diagnostics_roadmap.md#2-unifying-themes--shared-scenario-families).
* **Work:** Implement forward taint interval dilation and backward support window resolution across multi-step chains, converting across `TimeFrameEntity` clocks via `ClockTicks`.
* **Exit Gate:** Chained filter + derivative + threshold window queries resolve exact upstream root entities in $O(M)$ time and match `ShadowOracle` metamorphic checks.

---

#### Phase 5: Multi-Input / Multi-Output Provenance DAG Arena, Batched `TransformsV2` Wiring, & Exporters (`⏳ Wave 2 — Synchronizes After Step S3.1 & Phase 4`)
* **Parallel Co-Execution:** Requires `Step S3a` (`SchemaFieldSemantic`) and `Steps 4.1–4.2`. As soon as `Steps 5.1–5.2` land, **three downstream streams fan out in parallel**: `Step 5.3` (command edges & exporters), [`ShadowOracle` `Phase S4`](shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2) (`Laws M1/M2`), and [Diagnostics `Phase D2` (`Steps D2.1–D2.4`) + `Wave 3` `ShadowDagEvaluator` (`Step D3.1`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo).

##### Step 5.1 — Multi-Input / Multi-Output `OpNode` Arena (`OpInputEdge` + `OpInputRole`), Root `FileOrigin` / `GeneratorRecipe` Anchors, & v1 `Lineage*` Retirement
* **Behavioral Risk:** 🟡 **Medium** — Must guarantee acyclicity across Mode 2 in-place revisions `(C, v) -> (C, v+1)`, enforce `ContainerOrigin::ManualInMemory` protection, support unloaded DAG intermediates (`0 B` payload in `DataManager` while preserving `OpNode` recipe), and bind scalar/vector secondary inputs via `{ VersionedEntityId source, OpInputRole role, uint16_t param_field_idx, uint16_t vector_elem_idx }`.
* **Work:** Activate the `OpNode` arena (populated from `ParameterSchema` `SchemaFieldSemantic` and consumed via `IPayloadProvider` / dense subgraph vector overlays) + 64-bit `XXH3` `merkle_hash` propagation on `EntityRegistry` & `ContainerIdentity`, attach `FileOrigin` (`LoadData` / `JsonConfigLoading` / `SavePathResolver` by `ContainerEntity` `EntityId`) and `GeneratorRecipe` (`SynthesizeData`), add session-preserving logical JSON serialization, and retire the unused v1 string-keyed `LineageTypes` / `LineageRegistry` / `LineageResolver` / `EntityResolver` / `LineageRecorder` stack.
* **Exit Gate:** Multi-hop `resolveToRoot()`, `SavePathResolver` across `RenameData` / Mode 3 overwrites, and `IPayloadProvider`-backed replay traverse live, renamed, in-place revised, and unloaded intermediate DAG nodes without cycles, broken string keys, or memory leaks.

##### Step 5.2 — Automatic Fused/Step Recording, Bulk Ragged `PipelineOutputBuilder`, & Batched `TypedParamExecutor` Fast Path in `TransformsV2` & `TensorDesignBuilder`
* **Behavioral Risk:** 🟡 **Medium** — Must accurately emit survivor bits across all `TransformsV2` execution paths (flat element zip, fused `DataManagerPipelineExecutor` segments, time-grouped batch, range reductions, container transforms, `NaNPolicy` filtering, and Mode 2 in-place revisions) while keeping unbound worker `pipeline.execute` calls at zero `EntityRegistry` overhead.
* **Work:**
  1. Cache the bound typed callable inside `TypedParamExecutor` at construction time (`0` per-element `ElementRegistry` string-hash lookups or `std::any_cast`s, `std::move` output), add chunked span execution `executeBatch(std::span<In const>, std::span<Out>)` for tiled ($K = 1$) and L1-micro-batched ($K$-draw Monte Carlo) evaluation, and upgrade `PipelineOutputBuilder` (`RaggedTimeSeries`) from per-element `addAtTime` to bulk SoA vector assembly in `finalize()`.
  2. Emit single-step or fused-segment `OpNode`s (`small_vec<StepRecipe>`) and `BitmaskSurvivor1To1` bitsets at bound `DataManager` / `DataManagerPipelineExecutor` / `TensorDesignBuilder` / `bindDetachedPreview` commit points (keeping transform math functions 100% pure and skipping `OpNode` recording when `input.identity().isBound() == false`).
* **Exit Gate:** `DataManagerPipelineExecutor`, `RunTransformsV2Pipeline`, and `TensorDesignBuilder` automatically populate `OpNode`s, survivor bitmasks, and `merkle_hash`es matching `ShadowOracle` set-for-set, unbound replays allocate `0` `EntityRegistry` slots, and Callgrind verifies zero per-element registry hash lookups or `addAtTime` cache rebuilds.

##### Step 5.3 — Provenance `OpNode` Edges in Commands (`CloneData`, `Copy`, `Move`, `SetTimeFrame`, Coalesce, `Undo`) & `toMermaid()` / `toJson()` Exporters
* **Behavioral Risk:** 🟢 **Low** — Connects Track A commands to emit `OpNode` edges plus read-only graph serialization.
* **Work:** Add `CloneData` (`Affine1To1` container branching command) and `CopyByEntityIds`, wire `OpNode` emission into `CopyByTimeRange`, `MoveByTimeRange`, `MoveByEntityIds`, `SetTimeFrame`, interval coalescing, and `undo()`, and add `toMermaid()`, `toDot()`, and `toJson()` bipartite DAG exporters.
* **Exit Gate:** Full command + pipeline `ShadowOracle` fuzz suite passes 10,000 random operations + $N = 200{,}000$ $O(M)$ scaling gate; golden `toMermaid()` snapshot renders container nodes, transform boxes, parameters, survivor counts, and anchor states.

---

#### Phase 6: Unified `TensorData` Summary Contract, Per-Trial Prefix Caching, & Ensemble Rules (`Split Across 🟢 Wave 1 Parallel Start & Wave 2/3 Glue`)
* **Parallel Split Rationale:** The `TensorData` coordinate/sufficiency/cohort builders (`6.1a`) and Qt-free headless per-trial summary extractors (`6.2a`) depend **only on completed Track A** (`ContainerIdentity`, `bindDetachedPreview`, `RowType::EntityId`, `ContainerCohort`, `ClockTicks`, CoW views) — **not** on `OpNode`s. Pulling `6.1a` and `6.2a` into **Wave 1** (co-implemented with [Diagnostics `Phase D1` (`Steps D1.2–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1)) lets Gotchas 5, 6A, 7-denominators, 8, and early CSV/R export land immediately in parallel with `Phase S3` and `Phase 4`, leaving only thin `OpNode` / ensemble glue (`6.1b`, `6.2b`) for Waves 2–3.

##### Step 6.1 — `AxisDescriptor` Numeric Coordinates, `ContainerCohort` & Multi-Column Sufficiency Presets in `TensorDesign`, & Wave 2 `OpNode` Metadata
* **Behavioral Risk:** 🟢 **Low** — Optional coordinate metadata (`std::nullopt` default) on `AxisDescriptor`, additive `ContainerCohort` / multi-column bundle support in `TensorDesign`, and per-column / `OpInputRole` metadata on `OpNode` (`is_physical_constant` lands in [`ShadowOracle` `Step S3a`](shadow_oracle_v2_roadmap.md#3-active-implementation-plan-phases-s3s5)).
* **Work:**
  - **`Step 6.1a` (`🟢 Wave 1 — Ready Now`, Co-Implemented With [Diagnostics `Steps D1.2–D1.4`](../architecture/uncertainty_and_diagnostics_roadmap.md#step-d13--multi-column-sufficiency-presets-shot-noise--lloq-pre-flight-check--excess-variance-de-attenuation-gotcha-5)):** Add uniform `{start, step, unit}` / explicit center coordinates to `AxisDescriptor` (`DimensionDescriptor.hpp`), extend `TensorDesignSpec` with `ContainerCohort` (`GroupId`) row sources (emitting `RowType::EntityId` population tables for Gotcha 8) and multi-column sufficient-statistic bundle recipes (`["rate_hz", "spike_count", "exposure_sec", "trial_visits"]` for Gotchas 3, 5 & early `Step D1.5` R count-GLM export), and deduplicate `TensorDesignBuilder`'s local `RowType` string helpers.
  - **`Step 6.1b` (`Wave 2` Glue After `Step 5.1`, Unlocks [Diagnostics `Phase D2`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo)):** Emit `OpInputRole` (`RowGateSource`, `PrimarySignal`, `SecondarySignal`, `AlignmentTriggers`, `ConditionFactorGroup`) + per-column derivation recipes onto `TensorData` `OpNode`s.
* **Exit Gate:** `ContainerCohort` `RowType::EntityId` population tensors, `(spike_count, exposure_sec)` bundles, and physical axis coordinates round-trip in Wave 1; `OpNode` distinguishes `RowGateSource` (`Contact`) from covariate/primary signals and condition factors in Wave 2.

##### Step 6.2 — Headless `TensorData` Summary Builders, Single-Slot Detached Previews, Uncollapsed Per-Trial Checkpoint Cache, & Variable-Cardinality Ensemble Rules
* **Behavioral Risk:** 🟡 **Medium** — Must reuse one unbound preview `ContainerEntity` across 60 FPS slider drags (`0` arena bloat), retain the **uncollapsed per-trial `TensorData`** checkpoint cleanly via `std::shared_ptr` consumer leases, align cross-container triggers and signals strictly in `ClockTicks` / `ClockTicksInterval` via `IPayloadProvider::getClock(clock_id)` (never passing naked `TimeFrameIndex` spans across `DataObject` boundaries), immediately refresh when any upstream `merkle_hash` or Condition Factor `edit_version` changes, and distinguish fixed-grid cell aggregation from cardinality-changing `row_source` estimand functionals (`n_degenerate_draws` tracking).
* **Work:**
  - **`Step 6.2a` (`🟢 Wave 1 — Ready Now`, Co-Implemented With [Diagnostics `Step D1.2`](../architecture/uncertainty_and_diagnostics_roadmap.md#step-d12--headless-tensordata-ratesummary-builders-safe-zscore-denominators--double-smoothing-bias--t--0-bleed-audit-gotcha-6a--gotcha-7-denominators)):** Extract Qt-free headless rate/PSTH/heatmap summary builders (communicating across clocks strictly in `ClockTicks` / `ClockTicksInterval`, reusing 1 preview slot via `bindDetachedPreview`), cache the uncollapsed per-trial `TensorData` via `std::shared_ptr` consumer lease at the pre-slider `GatherPerTrial` node (`GatherPerTrial` $\to$ `CollapseTrials` $\to$ `Smooth` $\to$ `Scale`), and attach `OutputUncertaintyVariant` sidecar for trial SEs, smoothing bias, and early `Step D1.5` CSV/R export.
  - **`Step 6.2b` (`Wave 2/3` Glue With `Step 5.2` & [Diagnostics `Step D3.1`](../architecture/uncertainty_and_diagnostics_roadmap.md#step-d31--side-effect-free-shadowdagevaluator-over-ipayloadprovider--variable-cardinality-estimand-rules)):** Wire automatic `merkle_hash` / `ConditionFactorId` `edit_version` checkpoint invalidation, `OpNode` emission on summary outputs, and fixed-grid vs. variable-cardinality (`EntityId`-joined + in-draw estimand functional) `ShadowDagEvaluator` ensemble aggregation.
* **Exit Gate:** Interactive `Smooth(sigma)` / `Scale` updates re-evaluate in `< 1 ms` from the leased per-trial checkpoint with `0` new `EntityRegistry` slot allocations per drag; single-trial audits read directly from the checkpoint; upstream or group edits automatically refresh the checkpoint; closing the widget drops cached prefix memory to `0`.

---

## 5. Active Wave Sequencing & Risk Matrix (`Step 3.1a` – `Step 6.2b`)

*(See the full cross-roadmap dependency graph in [Diagnostics & Uncertainty Roadmap §1](../architecture/uncertainty_and_diagnostics_roadmap.md#cross-roadmap-co-execution-matrix-waves-14).)*

| Wave | Track | Step | Component | Risk | Primary Correctness & Performance Verification Gate |
| :---: | :---: | :--- | :--- | :---: | :--- |
| **Done** | **A** | **3.1a** | Shared Thread-Safe `LazyEntityIdIndex` (`src/Entity/`) (`✅ Done`) | 🟢 Low | Tier 0/1/2 unit tests, CoW copy/move semantics, & 8-thread `const`-reader stress under ASan. |
| **Done** | **A** | **3.1b** | `LazyEntityIdIndex` + $O(N)$ Batch Erase (`DigitalEventSeries`) (`✅ Done`) | 🟡 Medium | Zero unbound/`RelativeOwning`/Tier-1 hash allocs + CoW, `GatherResult`, & `ShadowOracle` v2. |
| **Done** | **A** | **3.1c** | `LazyEntityIdIndex` + Direct Bulk Init + $O(N)$ Batch Erase (`DigitalIntervalSeries`) (`✅ Done`) | 🟡 Medium | Zero bulk/Tier-1 hash allocs, $O(\log N)$ disjoint containment check, & `ShadowOracle` v2. |
| **Done** | **A** | **3.1d** | $O(\log N)$ `prefix_max_end` Overlapping Intervals (`Owning`, `View`, `EntityDataSource`) (`✅ Done`) | 🟡 Medium | Interior-hole correctness, `<= 4 KB` zero-copy views, $N = 100\text{k}$ latency gate, & `ShadowOracle` v2. |
| **Done** | **A** | **3.2** | `LazyEntityIdIndex` Reuse + CoW Zero-Copy Views (`RaggedStorage`) (`✅ Done`) | 🔴 High | Concurrent `const` reader safety, `<= 4 KB` views, + `RaggedStorageCache` coherence under ASan (`-70%+` append time). |
| **Done** | **A** | **3.3** | Deduplicate `(time_value, local_index)` From `EntityRegistry` & Container-Authoritative `ClockTicks` (`✅ Done`) | 🟡 Medium | `12 B` `EntitySlot`, `0` hash inserts on 200k mint, overlay-jitter `resolveEntityClockTicks` coherence, & `ShadowOracle` v2. |
| **Wave 1**<br>*(Now)* | **B** | **4.1** | `Affine1To1`, `BitmaskSurvivor1To1`, `RunMap`, `TimeGrouped` *(parallel w/ `S3` & `D1`)* | 🟡 Medium | 64/512-bit rank/select boundary property tests + `< 100 ns` / `26.5 KB` at 200k elements. |
| **Wave 1**<br>*(Now)* | **B** | **4.2** | `CouplingStencil` & Cross-Clock Window Dilation *(co-designed w/ `D1.2` / `D3.4`)* | 🟢 Low | External `TransformCouplingCatalog`; $O(M)$ forward taint & backward support dilation via `ClockTicks`. |
| **Wave 1**<br>*(Now)* | **B / D1** | **6.1a** | `AxisDescriptor` Coords, `ContainerCohort` & Sufficiency Presets *(co-impl w/ `D1.3–D1.4`)* | 🟢 Low | `ContainerCohort` `RowType::EntityId` tables, `(spike_count, exposure_sec)` bundles, & early CSV/R export (`D1.5`). |
| **Wave 1**<br>*(Now)* | **B / D1** | **6.2a** | Headless `ClockTicks` `TensorData` Summaries & Per-Trial Checkpoint Lease *(co-impl w/ `D1.2`)* | 🟡 Medium | Zero-Qt `EventRateEstimation`, 1-slot `bindDetachedPreview`, `< 1 ms` sliders, & Gotchas 6A/7-denom. |
| **Wave 2** | **B** | **5.1** | Multi-In/Out `OpNode` Arena, Root `FileOrigin`/`GeneratorRecipe`, & v1 `Lineage*` Retirement | 🟡 Medium | Acyclic versioned endpoints, `ManualInMemory` guard, unloaded DAG intermediates, & `RenameData`-safe `FileOrigin`. |
| **Wave 2** | **B** | **5.2** | Fused/Step Auto-Recording, Bulk Ragged `PipelineOutputBuilder`, & Batched `TypedParamExecutor` | 🟡 Medium | Direct/span `executeBatch` + bulk ragged `finalize()` (`0` per-element hash lookups) + survivor bitsets. |
| **Wave 2** | **B / D2** | **6.1b / 6.2b** | `OpInputRole` Emission, `merkle_hash` Prefix Invalidation, & Variable-Cardinality Rules *(w/ `D2` & `D3.1`)* | 🟢 Low | `OpNode` role tracing for Gotchas 1A, 3, 4A, 7 (`Phase D2`) + `ShadowDagEvaluator` ensemble aggregation (`D3.1`). |
| **Wave 2** | **B** | **5.3** | Command `OpNode`s (`Clone`, `Copy`, `Move`) & `toMermaid()` *(parallel w/ `S4` & `D2`)* | 🟢 Low | 10k-op fuzzer + $N = 200{,}000$ $O(M)$ scaling gate + human-readable bipartite DAG dumps. |

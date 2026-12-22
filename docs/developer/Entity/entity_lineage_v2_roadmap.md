# Entity & Lineage System v2 — Active Roadmap (`Track B Phases 5–6`)

> **Status:** **Track A (`Phases 0–3`), `ShadowOracle` v2 `Phases S1–S3` (`23 / 23` commands + `ICommandObserver`), and Track B `Phase 4` + `Steps 5.1–5.3` (`ProvenanceDag` `OpNode` arena, batched `TransformsV2`, command/undo `OpNode`s, `CloneData` + `CopyByEntityIds`, & Mermaid/DOT/JSON DAG exporters) are 100% complete**; all completed design rationale and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Next Entry Points:**
> 1. **Track B `Phase 5` (`Steps 5.4a–5.4e` — `🟢 Active Next Here`):** Container-owned mutation receipts (`SortedSpliceReceipt`, `RemovalReceipt`, `TransferReceipt`, `CopyReceipt`), `commands::detail::mutateContainerInPlace<T>`, and zero-copy `std::span` retirement/Mode-2 revision spans in `DataManager.cpp` — eliminating all tracking-only `materialize()`, `EntityId`, and interval copies in five small commits (`0` `DataManager.hpp` sprawl)
> 2. **Track B `Phase 6` (`Steps 6.1–6.2`):** `AxisScale`, `RowType::ContainerCohort`, sufficiency bundles, & Tier-2 `ClockTicks`-aligned `EventRateEstimation` per-trial `TensorData` checkpoints (**Note:** [`ShadowOracle` `Phase S4`](shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2) and [Diagnostics `Phase D2` + `Step D3.1`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo) are already unlocked in parallel!)
> 3. **[Inspector & Viewer Widget Command-Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md)** (partner follow-on after merging [Command Observer `Phases C1–C4`](../Commands/command_observer_roadmap.md): routes direct `dm->getData<T>()` widget mutations through `CommandDispatcher`)  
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
   - Unbound `DataObject`s (`container_id == EntityId{0}`) emit **zero** `OpNode`s, acquire **zero** `EntityRegistry` locks, and allocate **zero** `EntitySlot`s across $K = 1{,}000$ `ShadowDagEvaluator` draws.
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

## 2. Completed Foundation Summary (`Track A Phases 0–3` — 100% Complete, Archived)

Full step-by-step receipts and rejected alternatives are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md):

- [x] **Phase 0 (`Steps 0.1–0.2`)** — `validateEntityInvariants(dm)` bijection audit & $O(\log N)$ `DataManagerEntityDataSource` lookups ([EntityInvariantChecker.qmd](../DataManager/Entity/EntityInvariantChecker.qmd)).
- [x] **Phase 1 (`Steps 1.1–1.4`)** — `ContainerEntity` / `TimeFrameEntity` / `VersionedEntityId`, flat `EntitySlot` arena + `ContainerMeta`, `Bugs A–G` fixes across all 5 discrete containers, and 1-lock batch ID minting ([index.qmd](index.qmd)).
- [x] **Phase 2 (`Steps 2.1–2.5`)** — Unified 1-based `version()` & `ContainerIdentity`, `EntityId`-primary `DataManager` & `IPayloadProvider` / `OverlayPayloadProvider`, undoable identity commands (`Rename*`, `SetTimeFrame`, `Delete*`, `MoveByEntityIds`), `EntityGroupManager` (`ConditionFactor` / `ContainerCohort`), `RowType::EntityId`, and `RenameData`-immune `LazyInvalidationRelay` ([ContainerIdentity.qmd](ContainerIdentity.qmd), [IPayloadProvider.qmd](../DataManager/IPayloadProvider.qmd)).
- [x] **Phase 3 (`Steps 3.1a–3.3`)** — Shared 3-tier thread-safe `LazyEntityIdIndex` (`-70%+` ragged append cost), $O(\log N)$ `prefix_max_end` overlapping intervals, `<= 4 KB` CoW zero-copy `RaggedTimeSeries` views (`createView` / `createFullView` / `withTimeFrame`), and deduplication of discrete-element `(time_value, local_index)` out of `EntityRegistry` (`24 B -> 12 B` `EntitySlot`, `0` hash inserts on 200k batch mint, container-authoritative `resolveEntityClockTicks`).
- [x] **Phase 4 (`Steps 4.1–4.2`)** — Compact SoA flat-index mappings (`16 B` `AffineBijection1To1`, `<= 27 KB` 512-bit rank/select `BitmaskSurvivor1To1` at `200k` elements, `PiecewiseRunMap`, `TimeGroupedMapping` RLE) + temporal `CouplingStencil` (`ClockTicksWindow` adjoint backward/forward multi-clock dilation & closed-form kernel moments) + external `TransformCouplingCatalog` sidecar ([IndexMappings.qmd](Lineage/IndexMappings.qmd), [CouplingStencil.qmd](Lineage/CouplingStencil.qmd), [TransformCouplingCatalog.qmd](../transforms_v2/TransformCouplingCatalog.qmd)).
- [x] **Step 5.1 (`ProvenanceDag` Arena, Root Anchors, & v1 `Lineage*` Deletion)** — Bipartite `(VersionedEntityId) <-> (OpNode)` arena in `EntityRegistry` with 64-bit `merkle_hash` chaining, `EntityId`-keyed `FileOriginRecord` / `GeneratorRecipeRecord` (`RenameData`-safe `SavePathResolver` + Mode 3 `WholesaleReplacement` auto-clear), $O(M)$ `resolveElementToRoots` & `resolveInfluenceWindow`, `IPayloadProvider` root-`EntityId` resolvers, full deletion of v1 `Lineage*`, and `Bugs E1–E3` green ([ProvenanceDag.qmd](Lineage/ProvenanceDag.qmd)).
- [x] **Step 5.2 (Batched `TypedParamExecutor`, Bulk Ragged `PipelineOutputBuilder`, & Auto-Recording)** — Pre-bound callables in `TypedParamExecutor` (`0` per-element `ElementRegistry` hash lookups) + L1-chunked (`512`-element) `executeBatch` / `executeBatchErased`, single-pass bulk SoA `PipelineOutputBuilder::finalize()` with lazy `BitmaskSurvivor1To1` / `AffineBijection1To1` capture, and automatic bound-only `OpNode` recording across `DataManagerPipelineExecutor` (fusing unbound temporaries), `RunTransformsV2Pipeline*`, `TransformsV2Properties_Widget`, and `TensorDesign::registerDesignedTensor` / `populateDataManager` / `TensorDesigner` (`0` `EntityRegistry` locks on unbound `executePipeline` & `buildTensor`).
- [x] **Step 5.3 (Command `OpNode` Emission, `CloneData` + `CopyByEntityIds`, & DAG Exporters)** — Added undoable `CloneData` and `CopyByEntityIds` (`23 / 23` commands enrolled in `CommandFuzzCatalog`, `10` statically undoable), multi-output-edge per-target provenance resolution across `Copy*` / `Move*` / `SetTimeFrame` / `DeleteByEntityIds` / `ClearLineDataAtTime` / `UpsampleTimeFrame` / `AddInterval` / `SetEventAtTime` / `FlipEventAtTime` / `undo()`, and verified `exportProvenanceMermaid()` / `exportProvenanceDot()` / `exportProvenanceJson()`.

---

## 3. Active Implementation Plan (`Track B Phases 5–6`)

### Phase 5 (`Steps 5.4a–5.4e` — `🟢 Active Next`): Container-Owned Mutation Receipts, `Commands` Guarded Write Scopes, & Zero-Copy Span Tracking

*(Completed `Steps 5.1–5.3` — `ProvenanceDag` arena, batched `TransformsV2`, `CloneData`/`CopyByEntityIds`, initial command `OpNode` emission, and Mermaid/DOT/JSON exporters — are documented in [ProvenanceDag.qmd](Lineage/ProvenanceDag.qmd) and archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).)*

* **Bipartite Lineage Ownership (`Input -> Operation -> Output`):**
  * **Transform Pipelines (`A@v1 -> B@v1`):** `TransformsV2` / `TensorDesign` owns both halves of `Operation` (structural `MappingDescriptor` + `CouplingStencil`, and semantic `StepRecipe`), while `OutContainer` (`B@v1`) is purely `Output` (owning payload & minted `EntityId`s).
  * **In-Place & Container-Method Edits (`C@v1 -> C@v2`, `moveByEntityIds`, `copyByEntityIds`):** The **Tier-1 `DataObject` method itself executes the structural operation** (sorted splices, SoA compaction, `Disjoint` interval coalescing/splitting, and `inherited_id` propagation), while **Tier-2 `Commands` supplies only the semantic `StepRecipe` and transaction boundary**. Returning discardable receipts directly from `DataObject` mutators eliminates post-hoc $O(N)$ before/after snapshotting and internal domain-rule leakage in `Commands`.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Entity` (`Tier 1` — `src/Entity/Lineage/IndexMappings.hpp`):** Owns zero-`EntityId` index receipt value types: stack-allocated `SortedSpliceReceipt` (`0` heap allocations when discarded, `.toMappingDescriptor()` on demand), `RemovalReceipt` (`BitmaskSurvivor1To1` allocated only when `removed_count > 0`), `TransferReceipt`, and `CopyReceipt`.
  * **`DigitalTimeSeries` & `RaggedTimeSeries` (`Tier 1`):** Hide internal SoA splice, compaction, and interval-coalescing rules (including `DigitalIntervalSeries` `inherited_id` expansion vs. tombstoning) behind mutators that directly return discardable receipts (`0 B` added to SoA buffers; `0` heap allocations on discarded single-item splices and no-op batch calls).
  * **`Commands` (`Tier 2` — `src/Commands/Identity/CommandProvenanceHelpers.hpp`):** Owns `commands::detail::mutateContainerInPlace<T>(DataManager &, ...)` — enforcing `CommandGuard`, rejecting `nullptr` / `isView()` / `isLazy()`, snapshotting `before_vid -> after_vid`, and committing one `OpNode` from the container's returned receipt + `StepRecipe` (**retiring all post-hoc $O(N)$ `before_ids` / `before_intervals` snapshots and hash-map diffing**).
* **Non-Goals / Forbidden Knowledge:**
  * **`DataManager.hpp` (`Tier 2`) is completely untouched** (`0` new public methods, `0` new `#include`s, `0` 400-TU rebuild blast radius; prevents Tier-3 widgets from bypassing `ICommand` with ad-hoc `StepRecipe`s).
  * **`Tier 0` is untouched**; `Tier 1` `DataObjects` remain unaware of `StepRecipe`, `OpNode`, `DataManager`, and `Commands`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Entity` | `Tier 1` | **MODIFY:** `Entity/Lineage/IndexMappings.hpp` (`SortedSpliceReceipt` in `5.4a`; `RemovalReceipt` in `5.4b`; `TransferReceipt` in `5.4c`; `CopyReceipt` in `5.4d`) | `None` | `Entity` index-mapping consumers |
| `DigitalTimeSeries` | `Tier 1` | **MODIFY:** `Digital_Interval_Series.hpp` (`5.4a–5.4e`), `Digital_Event_Series.hpp` (`5.4b–5.4e`) (`#include "Entity/Lineage/IndexMappings.hpp"`; direct receipt return values + read-only `owning*Span()` getters) | `None` (already links `WhiskerToolbox::Entity` `PUBLIC`) | `DigitalTimeSeries` callers |
| `RaggedTimeSeries` | `Tier 1` | **MODIFY:** `RaggedTimeSeries.hpp` (`5.4b–5.4d`) (`#include "Entity/Lineage/IndexMappings.hpp"`; single-pass receipt return values on `clear*` / `moveByEntityIds` / `copyByEntityIds`) | `None` (already links `WhiskerToolbox::Entity` `PUBLIC`) | `PointData` / `LineData` / `MaskData` callers |
| `DataManager` | `Tier 2` | `None` (`0` `.hpp` additions; `5.4e` updates internal `_retireContainerInRegistry` & `_reviseHostedContainerInPlace` in `DataManager.cpp` to pass `owning*Span()` directly) | `None` | `DataManager.cpp` only |
| `Commands` | `Tier 2` | **MODIFY:** `Identity/CommandProvenanceHelpers.hpp` (`mutateContainerInPlace<T>`; delete post-hoc snapshot/diff helpers across `5.4a–5.4d`) and command `.cpp` files | `None` | `Commands` `.cpp` files only |
| `PythonBridge` | `Tier 2` | **MODIFY:** `bind_digital_interval.cpp` (`5.4a`), `bind_digital_event.cpp` (`5.4b`) (1-line lambda wrappers where `void`/`bool`/`size_t` member-pointer casts change) | `None` | `PythonBridge` `.cpp` only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/Entity/Lineage/IndexMappings.hpp
namespace Neuralyzer::Entity::Lineage {

/// @defgroup EntityMutationReceipts Container Mutation Receipts
/// Shared contract: (1) produced inside the container's own storage pass alongside EntityId + edit_version updates,
/// (2) explicit operator bool() == true iff storage & edit_version advanced (0 heap allocs on no-op),
/// (3) zero-cost discardability by local callers + on-demand MappingDescriptor materialization for provenance edges.
/// @{

/// Stack-allocated O(1) receipt for any single sorted-container splice (0 heap allocations when discarded).
/// Models contiguous replacement [splice_pos, splice_pos + removed_in) -> [splice_pos, splice_pos + inserted_out)
/// across pure insert (0->1), in-place resize (1->1), K:1 coalesce (K->1), 1:2 split (1->2), and delete (1->0).
struct SortedSpliceReceipt {
    std::size_t n_before = 0;    ///< Element count prior to the splice
    std::size_t splice_pos = 0;  ///< First affected flat storage index
    std::size_t removed_in = 0;  ///< Number of contiguous pre-edit elements replaced
    std::size_t inserted_out = 0;///< Number of contiguous post-edit elements written at splice_pos
    bool changed = false;        ///< False on no-op (duplicate event or contained interval)

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return changed; }

    /// Materializes AffineBijection1To1 (1->1) or PiecewiseRunMap (prefix/suffix runs + merge/split outliers).
    [[nodiscard]] MappingDescriptor toMappingDescriptor() const;
};

/// Single-pass batch deletion receipt (0 heap allocations when removed_count == 0).
struct RemovalReceipt {
    std::size_t removed_count = 0;
    BitmaskSurvivor1To1 survivors{}; ///< Populated only when removed_count > 0

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return removed_count > 0U; }
    [[nodiscard]] MappingDescriptor toMappingDescriptor() const;
};

/// Same-type two-container partition transfer receipt (src@v1 + dst@v1 -> src@v2 + dst@v2).
struct TransferReceipt {
    std::size_t moved_count = 0;
    BitmaskSurvivor1To1 src_survivors{}; ///< Populated when moved_count > 0
    PiecewiseRunMap dst_from_src{};      ///< Slot 0: dst_after_idx -> src_before_idx
    PiecewiseRunMap dst_retained{};      ///< Slot 1: dst_after_idx -> dst_before_idx

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return moved_count > 0U; }
};

/// Same-type two-container subset copy receipt (src@v1 + dst@v1 -> dst@v2).
struct CopyReceipt {
    std::size_t copied_count = 0;
    PiecewiseRunMap dst_from_src{};            ///< Slot 0: copied/coalesced source mapping
    PiecewiseRunMap dst_retained_or_absorbed{};///< Slot 1: retained runs + absorbed disjoint outliers

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return copied_count > 0U; }
};

/// @}

} // namespace Neuralyzer::Entity::Lineage
```

```cpp
// MODIFY: src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.hpp (Steps 5.4a–5.4d)
#include "Entity/Lineage/IndexMappings.hpp"

class DigitalIntervalSeries : public ObserverData {
public:
    /// Step 5.4a: Return zero-alloc SortedSpliceReceipt directly (discardable by unbound/loop callers).
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(TimeFrameInterval new_interval);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(TimeFrameIndex start, TimeFrameIndex end);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt setEventAtTime(TimeFrameIndex time, bool event);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt removeInterval(TimeFrameInterval const & interval);

    /// Step 5.4b: Single-pass compaction returning removed_count + BitmaskSurvivor1To1.
    Neuralyzer::Entity::Lineage::RemovalReceipt deleteByEntityIdsWithReceipt(
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes);

    /// Step 5.4d: Container-owned copy receipt encapsulating Disjoint inherited_id coalescing
    /// (optional out-vectors supply minted/expanded EntityIds and absorbed intervals for exact undo();
    /// note moveByEntityIds is intentionally not supported on DigitalIntervalSeries).
    Neuralyzer::Entity::Lineage::CopyReceipt copyByEntityIdsWithReceipt(
            DigitalIntervalSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            std::vector<EntityId> * out_undo_delete_dst_ids = nullptr,
            std::vector<TimeFrameInterval> * out_absorbed_dst_intervals = nullptr) const;

    /// Step 5.4e: Zero-copy spans over contiguous owning storage (empty span on View/Lazy backends).
    [[nodiscard]] std::span<TimeFrameInterval const> owningIntervalsSpan() const noexcept;
    [[nodiscard]] std::span<EntityId const> owningEntityIdsSpan() const noexcept;
};

// MODIFY: src/DataObjects/DigitalTimeSeries/Digital_Event_Series.hpp (Step 5.4e addition)
class DigitalEventSeries : public ObserverData {
public:
    /// Step 5.4e: Zero-copy spans over contiguous owning storage (empty span on View/Lazy/Relative backends).
    [[nodiscard]] std::span<TimeFrameIndex const> owningEventsSpan() const noexcept;
    [[nodiscard]] std::span<EntityId const> owningEntityIdsSpan() const noexcept;
};
```

```cpp
// MODIFY: src/Commands/Identity/CommandProvenanceHelpers.hpp (Step 5.4a)
// Internal Commands transaction seam — keeps StepRecipe & OpNode out of DataManager.hpp.
namespace commands::detail {

/// Guarded single-container in-place mutation helper:
/// 1. Resolves @p data_key in @p dm and rejects missing / wrong-type / isView() / isLazy() containers.
/// 2. Snapshots before_vid = snapshotContainerVersion(dm, cid).
/// 3. Executes mutator(T &) -> std::expected<std::optional<MappingDescriptor>, std::string> under CommandGuard.
/// 4. If after_vid.version > before_vid.version and a MappingDescriptor was returned, commits one OpNode.
template<typename T, typename MutatorFn>
CommandResult mutateContainerInPlace(
        DataManager & dm,
        std::string const & data_key,
        Neuralyzer::Entity::Lineage::StepRecipe recipe,
        MutatorFn && mutator);

} // namespace commands::detail
```

#### 4. Alternatives Considered & Small Per-Family Sub-Steps (`Steps 5.4a–5.4e`)
* **Alternatives Considered:**
  * *Selected:* Zero-heap-alloc stack `SortedSpliceReceipt` on single-item splices + single-pass batch receipts (`RemovalReceipt`, `TransferReceipt`, `CopyReceipt`) and read-only `owning*Span()` getters on Tier-1 `DataObjects`, paired with `commands::detail::mutateContainerInPlace<T>` inside `Commands` (`0` changes to `DataManager.hpp`). Unbound loader/ML/plot loops (`!isIdentityBound()`) discard `SortedSpliceReceipt` at `0` heap-allocation cost, `DigitalIntervalSeries` keeps its `inherited_id` coalescing rule completely encapsulated, and both `Commands` and `DataManager.cpp` shed all tracking-only `materialize()`, `EntityId`, and interval copies.
  * *Rejected:* (a) Keeping post-hoc $O(N)$ `before_ids` / `before_intervals` snapshots, `src_ptr->materialize()`, and hash-map diffs in `Commands` (`Step 5.3` stopgap — allocates $O(N)$ scratch vectors on single-frame clicks, materializes full View/Lazy sources to copy 1 element, and leaks container coalescing invariants into `Commands`); (b) adding `mutateInPlace<T>(key, StepRecipe, fn)` onto `DataManager.hpp` (bloats `DataManager.hpp` across ~400 TUs with `ProvenanceDag.hpp` and invites Tier-3 widgets to bypass `ICommand`); (c) returning heap-allocated `PiecewiseRunMap` on every single-element `addEvent` call (allocates vectors in tight 50k-element unbound loader/writer loops even when discarded); (d) having Tier-1 `DataObjects` commit `OpNode`s directly (spams micro-`OpNode`s in loops with no `StepRecipe`).
* **Step 5.4a (`✅ Complete` — `SortedSpliceReceipt` & `DigitalIntervalSeries` In-Place Commands):**
  * Added stack-allocated `SortedSpliceReceipt` + `.toMappingDescriptor()` and `composeFlatIndexMappings` under `@defgroup EntityMutationReceipts` in `IndexMappings.hpp/.cpp` (`<= 40 B`, `0` heap allocations when discarded).
  * Returned `SortedSpliceReceipt` directly from `DigitalIntervalSeries::addEvent`, `setEventAtTime`, and `removeInterval` (with `OwningDigitalIntervalStorage::addInterval` reporting insertion index in $O(0)$, updated `Digital_Interval_Series.hpp` `Entity Identity & Mutation Receipts` header contract, and updated `bind_digital_interval.cpp` lambdas).
  * Added `commands::detail::mutateContainerInPlace<T>` and `commitSingleContainerInPlaceOpNode`, migrated `AddInterval`, `SetEventAtTime`, `FlipEventAtTime`, `DeleteByEntityIds::undo`, and `CopyByEntityIds::undo`, **deleted `commitIntervalMutationOpNode`**, and documented the cross-tier receipt contract in `docs/developer/Entity/index.qmd` and `IndexMappings.qmd`.
* **Step 5.4b (`✅ Complete` — `RemovalReceipt` & Element-Deletion Commands):**
  * Added `RemovalReceipt` (`BitmaskSurvivor1To1` + rvalue `toMappingDescriptor()`) and word-level `BitmaskSurvivor1To1::fromErasedIndices` / `fromErasedContiguousRange` under `@defgroup EntityMutationReceipts` in `IndexMappings.hpp/.cpp`, plus `OwningRaggedStorage::removeBySortedIndices`.
  * Implemented single-pass CoW-safe `RaggedTimeSeries::clearAtTimeWithReceipt` / `clearByEntityIdsWithReceipt`, `DigitalEventSeries::deleteByEntityIdsWithReceipt`, and `DigitalIntervalSeries::deleteByEntityIdsWithReceipt` (with existing `bool`/`size_t` methods delegating in 1 line, and upgraded `Digital_Event_Series.hpp` and `RaggedTimeSeries.hpp` `@file` contracts to `## Entity Identity & Mutation Receipts`).
  * Migrated `ClearLineDataAtTime`, `DeleteByEntityIds` (`execute()`), and `CopyByEntityIds` (`undo()`), and **deleted `commitSurvivorDeletionOpNode`**.
* **Step 5.4c (`✅ Complete` — `TransferReceipt` & Partition-Transfer `Move*` Commands):**
  * Added `PiecewiseRunMap::fromIndexPairs` and `TransferReceipt` (`TransferReceipt::fromSortedInsertCuts` in $O(N_{\text{src}}/64 + K \log K)$) under `@defgroup EntityMutationReceipts` in `IndexMappings.hpp/.cpp`.
  * Implemented zero-snapshot `moveByEntityIdsWithReceipt` and `moveByEntityIdsAtTimesWithReceipt` on `RaggedTimeSeries` (`PointData`, `LineData`, `MaskData`) and `DigitalEventSeries` (reporting actually-moved `EntityId`s directly and skipping occupied event timestamps; `DigitalIntervalSeries` intentionally forbids `moveByEntityIds`).
  * Added `commitTransferReceiptOpNode`, migrated `MoveByEntityIds` (`execute` + `undo`, including cross-clock conversion) and `MoveByTimeRange` (`execute` + `undo`), and **deleted `commitPartitionTransferOpNode` and `buildPiecewiseRunMapFromPairs`**.
* **Step 5.4d (`✅ Complete` — `CopyReceipt`, Zero-Materialize View/Lazy Reads, & Subset-Copy `Copy*` Commands):**
  * Added `CopyReceipt` (`fromSortedInsertCuts`, `retainedRunsFromSortedInsertCuts`, and `toSelfCopyRunMap()`) under `@defgroup EntityMutationReceipts` in `IndexMappings.hpp/.cpp`.
  * Implemented zero-materialize `copyByEntityIdsWithReceipt` across `RaggedTimeSeries`, `DigitalEventSeries`, and `DigitalIntervalSeries` (reading View/Lazy sources directly via `_storage.get*` with `0` `src_ptr->materialize()` deep copies, batch-minting destination `EntityId`s under 1 lock, and encapsulating `Disjoint` `inherited_id` expansion + absorbed-interval undo capture inside `DigitalIntervalSeries`), plus `addEntriesWithReceipt` / `addEventsWithReceipt` for `DeleteByEntityIds::undo()`.
  * Added `commitCopyReceiptOpNode`, migrated `CopyByEntityIds`, `CopyByTimeRange`, and `DeleteByEntityIds::undo()`, and **deleted `snapshotOrderedDiscreteIds`, `snapshotStoredIntervals`, `commitCopyElementsOpNode`, and `commitElementRestorationOpNode` from `CommandProvenanceHelpers`**.
* **Step 5.4e (`🟢 Next` — Zero-Copy `owning*Span()` Retirement & Mode-2 Revision Spans in `DataManager.cpp`):**
  * Expose read-only `owningEventsSpan()` / `owningEntityIdsSpan()` on `DigitalEventSeries` and `owningIntervalsSpan()` / `owningEntityIdsSpan()` on `DigitalIntervalSeries` (matching `RaggedTimeSeries::owningGroupedTimesSpan()` / `owningEntityIdsSpan()`).
  * Update `DataManager::_retireContainerInRegistry` to pass `owningEntityIdsSpan()` directly to `EntityRegistry::markDeletedBatch` + `markDeleted(cid)` (`0` temporary vector allocations on `deleteData` and Mode 3 overwrites, saving `1.6 MB` at `200k` elements), and update `DataManager::_reviseHostedContainerInPlace` to use zero-copy spans instead of copying `old_times` / `old_ids` / `new_times` vectors.

---

### Phase 6: Unified `TensorData` Summary Contract & Per-Trial Checkpoint Leases (`🟢 Wave 1 Parallel Start + Wave 2/3 Glue`)

* **Parallel Split:** `Steps 6.1a & 6.2a` depend **only on completed Track A** (`0` `OpNode` dependency) and co-execute **today in Wave 1** with [Diagnostics `Phase D1` (`Steps D1.2–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1); thin `OpNode` / ensemble wiring (`Steps 6.1b & 6.2b`) follows in Waves 2–3.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`TensorData` (`Tier 1` — `src/DataObjects/Tensors/DimensionDescriptor.hpp`):** Owns optional numeric axis coordinate scales (`AxisScale`) on `AxisDescriptor` (`std::nullopt` default; `0` new dependencies).
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):** Owns `RowType::ContainerCohort` (`GroupId` $\to$ `RowType::EntityId` population tables) and multi-column sufficiency bundle expansion (`["rate_hz", "spike_count", "exposure_sec", "trial_visits"]`).
  * **`EventRateEstimation` (`Tier 2` — extracted from Tier-3 `src/WhiskerToolbox/Plots/Common/EventRateEstimation/` $\to$ `src/EventRateEstimation/`):** Owns Qt-free, `ClockTicks`-aligned per-trial gathering into uncollapsed `[n_trials, T_bins]` `TensorData` checkpoints (`std::shared_ptr` consumer leases) and `< 0.2 ms` terminal trial-collapse/smoothing onto single-slot `bindDetachedPreview` `TensorData` outputs.
* **Non-Goals / Forbidden Knowledge:** `EventRateEstimation` drops its upward Tier-3 `PlotAlignmentWidget` link dependency so `Diagnostics` (`Tier 2`) and headless tests can consume it with zero Qt dependencies; `TensorData` (`Tier 1`) stays completely unaware of rate estimation, `Diagnostics`, or `OutputUncertaintyVariant`.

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
  * *Selected:* Optional `AxisScale` on `AxisDescriptor` + Tier-2 `PerTrialRateCheckpoint` leased via `std::shared_ptr` + external `OutputUncertaintyVariant` sidecar in `Diagnostics` (`EntityId`-keyed).
  * *Rejected:* (a) Leaving `EventRateEstimation` inside Tier-3 `src/WhiskerToolbox/Plots/Common/` linked to Qt `PlotAlignmentWidget` (blocks Tier-2 `Diagnostics` and headless tests); (b) embedding uncertainty/SE columns inside every `TensorData` matrix (pollutes `MLCore` PCA/clustering feature matrices with metadata columns).
* **Step 6.1a (`🟢 Wave 1`, Co-Impl w/ `Diagnostics D1.3–D1.4`):** Implement `AxisScale`, `RowType::ContainerCohort`, `SufficiencyBundlePreset::PointProcessCountExposure`, and deduplicate `TensorDesignBuilder`'s local `RowType` string helpers.
* **Step 6.2a (`🟢 Wave 1`, Co-Impl w/ `Diagnostics D1.2`):** Extract `EventRateEstimation` to Tier-2 `src/EventRateEstimation/` (`- PlotAlignmentWidget`), implement `ClockTicks`-aligned `gatherPerTrialRateCheckpoint` + single-slot `bindDetachedPreview` `collapseAndSmoothRateCheckpoint`.
* **Steps 6.1b & 6.2b (`Wave 2/3` Glue After `Steps 5.1–5.2`):** Emit `OpInputKind` + positional `input_slot_idx` edges (`DataContainer` with `mapping_input_slot = 0` for row/trigger sources and `slots 1..k` for feature signals, plus `TimeFrameClock` and `ConditionFactor`) on `TensorDesign` / `TensorRateSummary` `OpNode`s, wire `upstream_merkle_hash` + `ConditionFactorId` `edit_version` checkpoint invalidation, and connect fixed-grid vs. variable-cardinality `ShadowDagEvaluator` aggregation (`Diagnostics Step D3.1`).

---

## 4. Active Wave Sequencing & Risk Matrix (`Track B Phases 4–6`)

| Wave | Step | Target(s) & Tier | Component | Risk | Primary Correctness & Performance Gate |
| :---: | :---: | :--- | :--- | :---: | :--- |
| **Wave 1**<br>*(Now)* | **4.1** | `Entity` (`Tier 1`) | `AffineBijection1To1`, `BitmaskSurvivor1To1`, `PiecewiseRunMap`, `TimeGroupedMapping` | 🟡 Medium | 64/512-bit rank/select boundary property tests; `< 100 ns` lookup & `<= 27 KB` at $N = 200{,}000$. |
| **Wave 1**<br>*(Now)* | **4.2** | `Entity` (`Tier 1`), `TransformsV2` (`Tier 2`) | `CouplingStencil`, `ClockTicksWindow` dilation, & external `TransformCouplingCatalog` | 🟢 Low | $O(M)$ backward support & forward taint dilation across multi-rate `TimeFrame` clocks. |
| **Wave 1**<br>*(Now)* | **6.1a** | `TensorData` (`Tier 1`), `TensorDesign` (`Tier 2`) | `AxisScale`, `RowType::ContainerCohort`, & `(spike_count, exposure_sec)` sufficiency presets *(w/ `D1.3–D1.4`)* | 🟢 Low | 400-unit `RowType::EntityId` population table & sufficiency bundle round-trip + early CSV/R export (`D1.5`). |
| **Wave 1**<br>*(Now)* | **6.2a** | `EventRateEstimation` (`Tier 2`) | Tier-2 Qt-free extraction (`- PlotAlignmentWidget`), `ClockTicks` `PerTrialRateCheckpoint`, 1-slot preview *(w/ `D1.2`)* | 🟡 Medium | `< 1 ms` 60 FPS slider updates with `0` new `EntityRegistry` slots per drag; `PSTHWidget`/`HeatmapWidget` parity. |
| **Wave 2** | **5.1** | `Entity` (`Tier 1`), `DataManager` & `Commands` (`Tier 2`) | Bipartite `OpNode` arena, `EntityId`-keyed `FileOriginRecord` / `GeneratorRecipeRecord`, delete v1 `Lineage*` | 🟡 Medium | Acyclic versioned DAG, `ManualInMemory` guard, `RenameData`-safe `SavePathResolver`, `Bugs E1–E3` green. |
| **Wave 2** | **5.2** | `TransformsV2`, `TensorDesign` (`Tier 2`) | Cached `TypedParamExecutor::executeBatch`, bulk SoA ragged `finalize()`, & bound-only `OpNode` commit | 🟡 Medium | `0` per-element hash lookups (Callgrind), `0` `EntityRegistry` locks on unbound worker replays, exact survivor bitsets. |
| **Wave 2** | **5.3** | `Commands` (`Tier 2`), `Entity` (`Tier 1`) | `CloneData`, `CopyByEntityIds`, `Copy*`/`Move*`/`SetTimeFrame` `OpNode`s, & `exportProvenanceMermaid()`/`Dot()` | 🟢 Low | `✅ Complete` — 1,000-seed `ShadowOracle` 23-command fuzzer + multi-hop DAG exporters. |
| **Wave 2**<br>*(Now)* | **5.4a–5.4e** | `Entity`, `DigitalTimeSeries`, `RaggedTimeSeries` (`Tier 1`), `DataManager`, `Commands` (`Tier 2`) | Zero-alloc `SortedSpliceReceipt`, single-pass `Removal`/`Transfer`/`CopyReceipt`, `commands::detail::mutateContainerInPlace`, & zero-copy `owning*Span()` retirement/revisions | 🟢 Low | `0` hot-loop heap allocs on discarded splices; `0` tracking-only `materialize()`/vector copies in `Commands` & `DataManager.cpp`; 23-command fuzzer parity. |
| **Wave 2/3** | **6.1b / 6.2b** | `TensorDesign`, `EventRateEstimation`, `Diagnostics` (`Tier 2`) | `OpInputKind` / `mapping_input_slot` emission, `merkle_hash` / `ConditionFactor` checkpoint invalidation, & ensemble regimes *(w/ `D2` & `D3.1`)* | 🟢 Low | Upstream slot & `DM_DataType` tracing for Gotchas 1A, 3, 4A, 7 (`< 2 ms`) + variable-cardinality estimand aggregation. |

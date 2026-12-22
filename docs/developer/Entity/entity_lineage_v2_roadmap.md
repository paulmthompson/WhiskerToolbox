# Entity & Lineage System v2 — Active Roadmap (`Track B Phases 5–6`)

> **Status:** **Track A (`Phases 0–3`), `ShadowOracle` v2 `Phases S1–S3` (`23 / 23` commands + `ICommandObserver`), and Track B `Phases 4–5` (`Steps 4.1–4.2` & `Steps 5.1–5.3`: `ProvenanceDag` `OpNode` arena, batched `TransformsV2`, command/undo `OpNode`s, `CloneData` + `CopyByEntityIds`, & Mermaid/DOT/JSON DAG exporters) are 100% complete**; all completed design rationale and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Next Entry Points:**
> 1. **Track B `Phase 6` (`Steps 6.1–6.2` — `🟢 Active Next Here`):** `AxisScale`, `RowType::ContainerCohort`, sufficiency bundles, & Tier-2 `ClockTicks`-aligned `EventRateEstimation` per-trial `TensorData` checkpoints (**Note:** [`ShadowOracle` `Phase S4`](shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2) and [Diagnostics `Phase D2` + `Step D3.1`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo) are fully unlocked in parallel!)
> 2. **Track B `Steps 6.1a & 6.2a` $\leftrightarrow$ [Diagnostics `Phase D1` (`Steps D1.1–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1)** (`AxisScale`, `ContainerCohort`, sufficiency bundles, & Tier-2 `ClockTicks`-aligned `TensorData` summaries)
> 3. **[Command Observer `Phases C1–C4`](../Commands/command_observer_roadmap.md)** (`CommandRecorder : public ICommandObserver`, reactive `CommandLogWidget`, `CommandDispatcher` + `KeymapCommandBridge`)  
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

### Phase 5: Bipartite `OpNode` Provenance Arena, Batched `TransformsV2` Wiring, & v1 `Lineage*` Retirement (`✅ 100% Complete — Steps 5.1–5.3`)

* **Parallel Fan-Out:** Once `Steps 5.1–5.2` land, **three streams execute in parallel**: `Step 5.3` (command `OpNode`s & exporters), [`ShadowOracle` `Phase S4`](shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2) (`Laws M1/M2`), and [Diagnostics `Phase D2` (`Steps D2.1–D2.4`) + `Step D3.1` (`ShadowDagEvaluator`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Entity` (`Tier 1` — `src/Entity/Lineage/ProvenanceDag.hpp` & `src/Entity/EntityRegistry.hpp`):** Owns the session bipartite `(VersionedEntityId) <-> (OpNode)` arena, `ContainerEntity`-keyed `FileOriginRecord` / `GeneratorRecipeRecord` anchors, `XXH3` 64-bit `merkle_hash` chaining, multi-hop `resolveToRoot` / `resolveInfluenceWindow`, and `toMermaid()` / `toDot()` / `toJson()` graph exporters—**cleanly deleting** the ~1,200-line v1 string-keyed `LineageTypes` / `LineageRegistry` / `LineageResolver` / `EntityResolver` / `LineageRecorder` stack.
  * **`TransformsV2` & `TensorDesign` (`Tier 2`):** Cache bound typed callables once at `TypedParamExecutor` construction (`0` per-element `ElementRegistry` hash lookups), expose `executeBatch(std::span<In const>, std::span<Out>)`, assemble `RaggedTimeSeries` outputs in bulk SoA vectors, and commit `OpNode`s strictly at bound `DataManager` / `bindDetachedPreview` endpoints (`0` overhead on unbound worker replays).
  * **`Commands` (`Tier 2`):** Records `FileOriginRecord` / `GeneratorRecipeRecord` by `ContainerEntity` `EntityId` (surviving `RenameData` and clearing automatically on Mode 3 `WholesaleReplacement`) and adds `CloneData` + `CopyByEntityIds`.
* **Non-Goals / Forbidden Knowledge:** `Tier 0` untouched; `Entity` never stores payload buffers or depends on `DataManager`; `OpInputEdge` uses positional envelope slot index `input_slot_idx` (`0` = primary `input_key`, `1..k` = `additional_input_keys` / `ColumnRecipe` bindings) rather than `ParameterSchema` tags.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added or Deleted | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Entity` | `Tier 1` | **ADD:** `Lineage/ProvenanceDag.hpp`; methods on `EntityRegistry.hpp`<br>**DELETE:** `Lineage/LineageTypes.hpp`, `Lineage/LineageRegistry.hpp`, `Lineage/LineageResolver.hpp` | `None` | `Entity` + `DataManager` / `Commands` lineage callers |
| `DataManager` | `Tier 2` | **DELETE:** `Lineage/EntityResolver.hpp`, `Lineage/LineageRecorder.hpp`; update `EntityDataSource` callers to `EntityRegistry` + `IPayloadProvider` | `None` | `DataManager` + inspector save-path callers |
| `TransformsV2` | `Tier 2` | **MODIFY:** `detail/ParamExecutor.hpp` (`executeBatch` + cached callable), `core/DataManagerIntegration.hpp` (`OpNode` commit) | `None` | `TransformsV2` + `TensorDesign` |
| `TensorDesign` | `Tier 2` | **MODIFY:** `TensorDesignBuilder.cpp` (commit `OpNode` with `OpInputKind` + positional `input_slot_idx` edges and `mapping_input_slot = 0`) | `None` | `TensorDesign` `.cpp` only |
| `Commands` | `Tier 2` | **ADD:** `Identity/CloneData.hpp`, `Identity/CopyByEntityIds.hpp`<br>**MODIFY:** `IO/LoadData.cpp`, `IO/SavePathResolver.cpp`, `Copy*`/`Move*`/`SetTimeFrame.cpp` | `None` | `Commands` `.cpp` files |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Entity/Lineage/ProvenanceDag.hpp
namespace Neuralyzer::Entity::Lineage {

using OpNodeId = std::uint32_t; ///< 1-based index into EntityRegistry::m_op_nodes (0 = none)
inline constexpr std::uint16_t kAllElementInputSlots = 0xFFFFU;

/// Mutually exclusive endpoint category / ID namespace of an OpInputEdge (100% Tier-1 vocabulary).
enum class OpInputKind : std::uint8_t {
    DataContainer = 0,  ///< ContainerEntity slot in EntityRegistry (slot 0..k interpreted by StepRecipe / mapping_input_slot)
    TimeFrameClock = 1, ///< Source or target TimeFrameEntity coordinate clock slot in EntityRegistry
    ConditionFactor = 2 ///< EntityGroupManager ConditionFactorId + edit_version (Gotcha 4 staleness & covariance audit)
};

struct OpInputEdge {
    VersionedEntityId source{};      ///< ContainerEntity, TimeFrameEntity, or encoded ConditionFactor version
    OpInputKind kind = OpInputKind::DataContainer;
    std::uint16_t input_slot_idx = 0;///< 0 = primary input / row_source, 1..k = additional_input_keys / column slot
};

struct OpOutputEdge {
    VersionedEntityId target{};
    MappingDescriptor mapping{AffineBijection1To1{}};
    CouplingStencil stencil{PointwiseCoupling{}};
    std::uint16_t mapping_input_slot = kAllElementInputSlots; ///< Specific input_slot_idx owning row/element mapping (e.g., 0 for TensorDesign row_source)
};

struct StepRecipe {
    std::string operation_name; ///< Registered TransformsV2 / Command / TensorDesign preset identifier
    std::string params_json;    ///< Canonical serialized parameters for ShadowDagEvaluator replay
};

struct OpNode {
    OpNodeId op_id = 0;
    std::vector<OpInputEdge> inputs;
    std::vector<OpOutputEdge> outputs;
    std::vector<StepRecipe> steps;   ///< 1 entry for single ops; >1 for fused elementwise pipeline segments
    std::uint64_t merkle_hash = 0;   ///< XXH3(parent merkle_hashes, steps, mapping summary)
};

struct FileOriginRecord {
    std::string filepath;
    std::string format;
    std::string data_type;
    std::string load_params_json;
};

struct GeneratorRecipeRecord {
    std::string generator_name;
    std::string output_type;
    std::string params_json;
};

} // namespace Neuralyzer::Entity::Lineage

// MODIFY: src/Entity/EntityRegistry.hpp
class EntityRegistry : public std::enable_shared_from_this<EntityRegistry> {
public:
    // --- Provenance Arena & Root Anchors (keyed by ContainerEntity / TimeFrameEntity EntityId) ---
    Lineage::OpNodeId commitOpNode(Lineage::OpNode node);
    [[nodiscard]] std::optional<Lineage::OpNode> findOpNode(Lineage::OpNodeId op_id) const;
    [[nodiscard]] std::optional<Lineage::OpNode> findProducerOp(VersionedEntityId target) const;

    void setFileOrigin(EntityId container_id, Lineage::FileOriginRecord origin);
    [[nodiscard]] std::optional<Lineage::FileOriginRecord> fileOrigin(EntityId container_id) const;

    void setGeneratorRecipe(EntityId container_id, Lineage::GeneratorRecipeRecord recipe);
    [[nodiscard]] std::optional<Lineage::GeneratorRecipeRecord> generatorRecipe(EntityId container_id) const;

    /// Multi-hop O(M) flat-index lineage back to root anchor container(s) & source indices.
    [[nodiscard]] std::vector<std::pair<VersionedEntityId, std::size_t>> resolveElementToRoots(
            VersionedEntityId target_container,
            std::size_t target_flat_index) const;

    /// Multi-hop O(M) temporal support dilation in physical ClockTicks across clocks.
    [[nodiscard]] Lineage::ClockTicksWindow resolveInfluenceWindow(
            VersionedEntityId target_container,
            Lineage::ClockTicksWindow query,
            std::function<std::shared_ptr<TimeFrame const>(EntityId)> const & clock_lookup) const;

    [[nodiscard]] std::string exportProvenanceMermaid() const;
    [[nodiscard]] std::string exportProvenanceJson() const;
};

// MODIFY: src/TransformsV2/detail/ParamExecutor.hpp
// Cache bound typed callable at construction (0 per-element string-hash lookups) + L1 span batching.
template<typename In, typename Out, typename Params>
class TypedParamExecutor final : public IParamExecutor {
public:
    TypedParamExecutor(TypedTransform<In, Out, Params> bound_fn, Params params);

    void executeBatch(
            std::span<In const> inputs,
            std::span<Out> outputs,
            ComputeContext const & ctx) const;
    // ... existing ElementVariant execute(...) delegates to bound_fn_ ...
};
```

#### 4. Alternatives Considered & Sub-Steps (`Steps 5.1–5.3`)
* **Alternatives Considered:**
  * *Selected:* Bipartite `VersionedEntityId <-> OpNode` arena inside `EntityRegistry` with mutually exclusive endpoint categories (`OpInputKind`: `DataContainer`, `TimeFrameClock`, `ConditionFactor`), positional `input_slot_idx` edges, `OpOutputEdge::mapping_input_slot`, and `EntityId`-keyed `FileOriginRecord` / `GeneratorRecipeRecord`. Survives `RenameData` in $O(1)$, supports unnamed detached widget previews (`key == ""`) and unloaded DAG intermediates (`0 B` payload in `DataManager`), emits mechanically in generic `TransformsV2` / `ShadowDagEvaluator` loops, and lets us delete the entire v1 string-keyed `Lineage*` stack.
  * *Rejected:* (a) Keeping string-keyed `LineageRegistry` alongside `EntityRegistry` (breaks on `RenameData`, detached previews, and Mode 2 revisions `(C, v) -> (C, v+1)`); (b) baking a closed Tier-2 semantic role enum (`PrimarySignal`, `SecondarySignal`, `RowGateSource`, `AlignmentTriggers`) or redundant dataflow bitflags onto Tier-1 `OpInputEdge` (non-exclusive when trigger containers both define rows and anchor $t = 0$, leaks Tier-2 analysis vocabulary into Tier 1, duplicates `OpOutputEdge::mapping_input_slot` + `EntityRegistry` `DM_DataType`, and forces guesswork in generic `TransformsV2` dispatchers).
* **Step 5.1 (`✅ Complete` — `ProvenanceDag` Arena, Root Anchors, & v1 `Lineage*` Deletion):** Landed `ProvenanceDag.hpp/.cpp` + `EntityRegistry` `OpNode` arena, 64-bit `merkle_hash` chaining, `FileOriginRecord` / `GeneratorRecipeRecord`, `IPayloadProvider` root-entity resolvers, `LoadData` / `SynthesizeData` / `JsonConfigLoading` / `SavePathResolver` migration, full v1 `Lineage*` deletion, and green `Bugs E1–E3`.
* **Step 5.2 (`✅ Complete` — Batched `TypedParamExecutor`, Bulk Ragged `PipelineOutputBuilder`, & Auto-Recording):** Landed pre-bound `TypedParamExecutor` / `TypedTimeGroupedParamExecutor` callables + L1-chunked `executeBatch`, bulk SoA `PipelineOutputBuilder::finalize()` with lazy `BitmaskSurvivor1To1` survivor tracking, and automatic bound `OpNode` recording across `DataManagerPipelineExecutor`, `RunTransformsV2Pipeline*`, `TransformsV2Properties_Widget`, and `TensorDesign` (`0` `EntityRegistry` overhead on unbound replays).
* **Step 5.3 (`✅ Complete` — Command `OpNode` Emission & DAG Exporters):** Landed undoable `CloneData` + `CopyByEntityIds` (`23 / 23` commands in `CommandRegistry` and `CommandFuzzCatalog`), emitted `OpNode`s across `Copy*`, `Move*`, `SetTimeFrame`, `DeleteByEntityIds`, `ClearLineDataAtTime`, `UpsampleTimeFrame`, interval coalescing/splitting (`AddInterval`, `SetEventAtTime`, `FlipEventAtTime`), and `undo()`, and verified `exportProvenanceMermaid()`, `exportProvenanceDot()`, and `exportProvenanceJson()`.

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
| **Wave 2** | **5.3** | `Commands` (`Tier 2`), `Entity` (`Tier 1`) | `CloneData`, `CopyByEntityIds`, `Copy*`/`Move*`/`SetTimeFrame` `OpNode`s, & `exportProvenanceMermaid()` | 🟢 Low | 10k-op `ShadowOracle` command+pipeline fuzzer + $N = 200{,}000$ $O(M)$ scaling gate (`Phase S5`). |
| **Wave 2/3** | **6.1b / 6.2b** | `TensorDesign`, `EventRateEstimation`, `Diagnostics` (`Tier 2`) | `OpInputKind` / `mapping_input_slot` emission, `merkle_hash` / `ConditionFactor` checkpoint invalidation, & ensemble regimes *(w/ `D2` & `D3.1`)* | 🟢 Low | Upstream slot & `DM_DataType` tracing for Gotchas 1A, 3, 4A, 7 (`< 2 ms`) + variable-cardinality estimand aggregation. |

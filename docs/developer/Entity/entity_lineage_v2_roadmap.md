# Entity & Lineage System v2 — Active Roadmap (`Track B Phases 4–6`)

> **Status:** **Track A (`Phases 0–3`), `ShadowOracle` v2 `Phases S1–S3` (`21 / 21` commands + `ICommandObserver`), and Track B `Step 4.1` (`IndexMappings`) are complete**; all completed design rationale and verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Parallel Entry Points (`🟢 Wave 1 Ready Today` — Zero `OpNode` Dependency):**
> 1. **Track B `Phase 4` (`Step 4.2`)** (`CouplingStencil` & `TransformCouplingCatalog` — next up after `Step 4.1`)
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

---

## 3. Active Implementation Plan (`Track B Phases 4–6`)

### Phase 4: Compact SoA Lineage Shortcuts & Temporal `CouplingStencil` Primitives (`🟢 Wave 1 — Ready Immediately in Parallel`)

* **Parallel Co-Execution:** Unblocked today by completed Track A. Executes **in parallel** with [`ShadowOracle` `Step S3d`](shadow_oracle_v2_roadmap.md#phase-s3-step-s3d-cohort-4-enrollment-foreachkey-runtransformsv2pipeline-100-completeness-gate--injected-icommandinterceptor--wave-1--ready-now) and [`Steps 6.1a / 6.2a` + Diagnostics `Phase D1`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Entity` (`Tier 1` — `src/Entity/Lineage/`):** Owns compact flat-index bijection/survivor/run algebra (`IndexMappings.hpp`: `24 B` `AffineBijection1To1`, `~26.5 KB` 512-bit rank/select `BitmaskSurvivor1To1` at $N = 200{,}000$, `PiecewiseRunMap`, `TimeGroupedMapping` + compact RLE frame boundaries for unloaded intermediates) and `CouplingStencil` window-dilation arithmetic (`CouplingStencil.hpp`). Hides bitset word/checkpoint packing and binary-search internals.
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/core/`):** Owns `TransformCouplingCatalog` (external sidecar mapping `(transform_name, rfl::Generic const & params)` $\to$ `CouplingStencil`), hiding algorithm-specific kernel width / variance-gain formulas (`GaussianSmooth`, `Bandpass`, `CentralDifference`, `ZScore`).
* **Non-Goals / Forbidden Knowledge:** `Tier 0` (`TimeFrame`, `ParameterSchema`) is untouched; `Tier 1` `Entity` never learns transform names or includes `<rfl/...>`; individual transform algorithm headers under `src/TransformsV2/algorithms/` require **zero** edits; `0 B` added to `DataObject` element storage or `12 B` `EntitySlot`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Entity` | `Tier 1` | `Lineage/IndexMappings.hpp`, `Lineage/CouplingStencil.hpp` (includes only `<cstdint>`, `<variant>`, `<vector>`, `TimeFrame/TimeFrame.hpp`) | `None` | Additive headers only (`0` existing TUs recompiled) |
| `TransformsV2` | `Tier 2` | `core/TransformCouplingCatalog.hpp` | `None` (already links `WhiskerToolbox::Entity`) | Additive header + 1 `.cpp` |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Entity/Lineage/IndexMappings.hpp
namespace Neuralyzer::Entity::Lineage {

/// 24 B, O(1): total 1:1 element transforms (MaskArea, LineLength, CloneData).
struct AffineBijection1To1 {
    std::size_t element_count = 0;
    std::ptrdiff_t src_offset = 0; ///< src_idx = static_cast<size_t>(dst_idx + src_offset)

    [[nodiscard]] std::optional<std::size_t> mapDstToSrc(std::size_t dst_idx) const noexcept;
    [[nodiscard]] std::optional<std::size_t> mapSrcToDst(std::size_t src_idx) const noexcept;
};

/// ~26.5 KB at N = 200k (0.13 B/elem), O(1) rank1/select1: 1:0 / 1:1 transforms with drops.
class BitmaskSurvivor1To1 {
public:
    BitmaskSurvivor1To1() = default;
    explicit BitmaskSurvivor1To1(std::vector<std::uint64_t> survivor_words, std::size_t source_count);

    [[nodiscard]] std::size_t sourceCount() const noexcept { return _source_count; }
    [[nodiscard]] std::size_t survivorCount() const noexcept { return _survivor_count; }
    [[nodiscard]] std::optional<std::size_t> mapDstToSrc(std::size_t dst_idx) const noexcept; ///< select1
    [[nodiscard]] std::optional<std::size_t> mapSrcToDst(std::size_t src_idx) const noexcept; ///< rank1
private:
    std::size_t _source_count = 0;
    std::size_t _survivor_count = 0;
    std::vector<std::uint64_t> _words;              ///< 1 bit per source element
    std::vector<std::uint32_t> _block512_rank_sums; ///< Prefix popcount every 8 uint64_t words
};

struct ContiguousIndexRun {
    std::size_t dst_start = 0;
    std::size_t src_start = 0;
    std::size_t count = 0;
};

struct SparseIndexOutlier {
    std::size_t dst_idx = 0;
    std::size_t src_idx = 0;
};

/// 24 * R bytes + sparse merge/split pairs, O(log R): CopyByTimeRange, interval split/coalesce.
class PiecewiseRunMap {
public:
    PiecewiseRunMap() = default;
    PiecewiseRunMap(std::vector<ContiguousIndexRun> runs, std::vector<SparseIndexOutlier> outliers = {});

    void mapDstToSrc(std::size_t dst_idx, std::vector<std::size_t> & out_src_indices) const;
    void mapSrcToDst(std::size_t src_idx, std::vector<std::size_t> & out_dst_indices) const;
private:
    std::vector<ContiguousIndexRun> _runs;
    std::vector<SparseIndexOutlier> _outliers; ///< Sorted by dst_idx for O(log K) lookup
};

/// Compact RLE frame-count summary retained when a ragged intermediate container is unloaded.
struct RleFrameBoundary {
    TimeFrameIndex start_frame{0};
    std::uint32_t frame_run_length = 1;
    std::uint32_t elements_per_frame = 1;
};

enum class TimeGroupKind : std::uint8_t {
    AllToOneByTime = 0,
    OneToAllByTime = 1,
    IntervalWindowGather = 2
};

struct TimeGroupedMapping {
    TimeGroupKind kind = TimeGroupKind::AllToOneByTime;
    std::vector<RleFrameBoundary> retained_src_frame_rle{}; ///< Non-empty only if intermediate evicted
};

using MappingDescriptor = std::variant<
        AffineBijection1To1,
        BitmaskSurvivor1To1,
        PiecewiseRunMap,
        TimeGroupedMapping>;

} // namespace Neuralyzer::Entity::Lineage

// NEW: src/Entity/Lineage/CouplingStencil.hpp
namespace Neuralyzer::Entity::Lineage {

struct PointwiseCoupling {};

struct WindowStencil {
    std::int64_t past_extent = 0;     ///< Lookback radius (frames if !in_clock_ticks, else ClockTicks)
    std::int64_t future_extent = 0;   ///< Lookahead radius (> 0 flags acausal t=0 bleed in Gotcha 6)
    bool in_clock_ticks = false;
    double noise_variance_gain = 1.0; ///< sum(w_i^2) for analytic SE scaling & N_eff (Gotchas 2 & 3)
    double second_moment_h2 = 0.0;    ///< sum(i^2 * w_i) for O(h^2 f'') smoothing-bias audit (Gotcha 6)
};

struct IntervalWindowCoupling {
    ClockTicks pre_offset_ticks{0};
    ClockTicks post_offset_ticks{0};
};

struct GlobalMomentCoupling {
    bool couples_all_times = true;    ///< Whole-trace ZScore mean/SD, Whitening/PCA covariance
    std::uint16_t estimated_dofs = 1;
};

using CouplingStencil = std::variant<
        PointwiseCoupling,
        WindowStencil,
        IntervalWindowCoupling,
        GlobalMomentCoupling>;

/// Physical ClockTicks window [start_ticks, end_ticks] (inclusive) used across clock boundaries.
struct ClockTicksWindow {
    ClockTicks start{0};
    ClockTicks end{0};
    bool couples_entire_session = false;
};

/// Dilate [query.start, query.end] backward (upstream causal support) or forward (glitch taint)
/// across one step using the step's source TimeFrame when stencil extents are in frame units.
[[nodiscard]] ClockTicksWindow dilateBackwardSupport(
        ClockTicksWindow query,
        CouplingStencil const & stencil,
        TimeFrame const * source_clock) noexcept;

[[nodiscard]] ClockTicksWindow dilateForwardTaint(
        ClockTicksWindow query,
        CouplingStencil const & stencil,
        TimeFrame const * target_clock) noexcept;

} // namespace Neuralyzer::Entity::Lineage

// NEW: src/TransformsV2/core/TransformCouplingCatalog.hpp
namespace Neuralyzer::Transforms::V2 {

using StencilExtractorFn = std::function<Entity::Lineage::CouplingStencil(std::string_view params_json)>;

class TransformCouplingCatalog {
public:
    static TransformCouplingCatalog const & instance();
    void registerExtractor(std::string transform_name, StencilExtractorFn extractor);
    /// Defaults to PointwiseCoupling{} when transform_name has no custom neighborhood stencil.
    [[nodiscard]] Entity::Lineage::CouplingStencil resolveStencil(
            std::string_view transform_name,
            std::string_view params_json) const;
};

} // namespace Neuralyzer::Transforms::V2
```

#### 4. Alternatives Considered & Sub-Steps (`Steps 4.1–4.2`)
* **Alternatives Considered:**
  * *Selected:* SoA flat-index `BitmaskSurvivor1To1` (`26.5 KB` at 200k elements) + external `TransformCouplingCatalog` sidecar in `TransformsV2` + `ClockTicksWindow` cross-clock dilation.
  * *Rejected:* (a) Storing `std::unordered_map<EntityId, EntityId>` (`EntityMappedLineage`, `> 15 MB` and `360k` allocations at 200k elements); (b) adding virtual `CouplingStencil` hooks onto every `TransformsV2` algorithm struct (invasive across 60+ files); (c) passing naked `TimeFrameIndex` intervals across multi-clock steps (violates the `ClockTicks` boundary rule).
* **Step 4.1 (`IndexMappings.hpp/.cpp` — ✅ Complete):** Implemented `AffineBijection1To1`, 512-bit rank/select `BitmaskSurvivor1To1` + `BitmaskSurvivorBuilder`, `PiecewiseRunMap` ($O(\log R + \log K)$ bidirectional lookup), and `TimeGroupedMapping` RLE helpers; property-tested across word/block boundaries ($N \in \{0..2049, 200{,}000\}$, drop rates $0\%\text{–}100\%$) verifying `<= 27 KB` footprint at $N = 200{,}000$ ([IndexMappings.qmd](Lineage/IndexMappings.qmd)).
* **Step 4.2 (`CouplingStencil.hpp/.cpp` + `TransformCouplingCatalog.hpp/.cpp` — Active Next):** Implement `ClockTicksWindow` backward/forward dilation + built-in extractors for smoothing/filtering/derivative/normalization transforms; verify multi-clock chain dilation in $O(M)$ arithmetic.

---

### Phase 5: Bipartite `OpNode` Provenance Arena, Batched `TransformsV2` Wiring, & v1 `Lineage*` Retirement (`⏳ Wave 2 — After Phase 4`)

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
| `TensorDesign` | `Tier 2` | **MODIFY:** `TensorDesignBuilder.cpp` (commit `OpNode` with `OpInputRole` edges) | `None` | `TensorDesign` `.cpp` only |
| `Commands` | `Tier 2` | **ADD:** `Identity/CloneData.hpp`, `Identity/CopyByEntityIds.hpp`<br>**MODIFY:** `IO/LoadData.cpp`, `IO/SavePathResolver.cpp`, `Copy*`/`Move*`/`SetTimeFrame.cpp` | `None` | `Commands` `.cpp` files |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Entity/Lineage/ProvenanceDag.hpp
namespace Neuralyzer::Entity::Lineage {

using OpNodeId = std::uint32_t; ///< 1-based index into EntityRegistry::m_op_nodes (0 = none)

enum class OpInputRole : std::uint8_t {
    PrimarySignal = 0,        ///< Trace to uncropped AnalogTimeSeries (Gotcha 7 full-session SD)
    SecondarySignal = 1,      ///< Full-TimeFrame covariate signal including C_hat=0 (Gotcha 1)
    RowGateSource = 2,        ///< Row-defining interval/event gate (Contact C_hat=1 for Gotcha 1 erosion)
    AlignmentTriggers = 3,    ///< Peri-event t=0 triggers (Gotcha 6 acausal bleed & trigger jitter)
    TimeFrameClock = 4,       ///< Source or target TimeFrameEntity clock
    ConditionFactorGroup = 5  ///< EntityGroupManager ConditionFactorId (GroupId + edit_version for Gotcha 4)
};

struct OpInputEdge {
    VersionedEntityId source{};      ///< ContainerEntity, TimeFrameEntity, or encoded ConditionFactor version
    OpInputRole role = OpInputRole::PrimarySignal;
    std::uint16_t input_slot_idx = 0;///< 0 = primary input, 1..k = additional_input_keys / column slot
};

struct OpOutputEdge {
    VersionedEntityId target{};
    MappingDescriptor mapping{AffineBijection1To1{}};
    CouplingStencil stencil{PointwiseCoupling{}};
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
  * *Selected:* Bipartite `VersionedEntityId <-> OpNode` arena inside `EntityRegistry` with positional `input_slot_idx` edges and `EntityId`-keyed `FileOriginRecord` / `GeneratorRecipeRecord`. Survives `RenameData` in $O(1)$, supports unnamed detached widget previews (`key == ""`) and unloaded DAG intermediates (`0 B` payload in `DataManager`), and lets us delete the entire v1 string-keyed `Lineage*` stack.
  * *Rejected:* Keeping string-keyed `LineageRegistry` alongside `EntityRegistry` (breaks on `RenameData`, detached previews, and Mode 2 revisions `(C, v) -> (C, v+1)`).
* **Step 5.1 (`ProvenanceDag` Arena, Root Anchors, & v1 `Lineage*` Deletion):** Implement `OpNode` arena + `merkle_hash` chaining + `FileOriginRecord` / `GeneratorRecipeRecord` on `EntityRegistry`; migrate `LoadData`, `SynthesizeData`, and `SavePathResolver`; delete v1 `Lineage*` files and resolve `Bugs E1–E3` in `KnownBugsRegression.test.cpp`.
* **Step 5.2 (Batched `TypedParamExecutor`, Bulk Ragged `PipelineOutputBuilder`, & Auto-Recording):** Cache bound function pointers in `TypedParamExecutor` + `executeBatch`, switch ragged pipeline outputs from per-element `addAtTime` to bulk SoA `finalize()`, and commit single/fused `OpNode`s + `BitmaskSurvivor1To1` bitsets when `ContainerIdentity::isBound()`.
* **Step 5.3 (Command `OpNode` Emission & DAG Exporters):** Add `CloneData` + `CopyByEntityIds` (bringing `CommandRegistry` to `23` commands with matching `CommandFuzzCatalog` entries), emit `OpNode`s on `Copy*`, `Move*`, `SetTimeFrame`, interval coalescing, and `undo()`, and verify `exportProvenanceMermaid()` / `exportProvenanceJson()`.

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
* **Steps 6.1b & 6.2b (`Wave 2/3` Glue After `Steps 5.1–5.2`):** Emit `OpInputRole` edges (`RowGateSource`, `PrimarySignal`, `SecondarySignal`, `AlignmentTriggers`, `ConditionFactorGroup`) on `TensorDesign` / `TensorRateSummary` `OpNode`s, wire `upstream_merkle_hash` + `ConditionFactorId` `edit_version` checkpoint invalidation, and connect fixed-grid vs. variable-cardinality `ShadowDagEvaluator` aggregation (`Diagnostics Step D3.1`).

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
| **Wave 2/3** | **6.1b / 6.2b** | `TensorDesign`, `EventRateEstimation`, `Diagnostics` (`Tier 2`) | `OpInputRole` emission, `merkle_hash` / `ConditionFactor` checkpoint invalidation, & ensemble regimes *(w/ `D2` & `D3.1`)* | 🟢 Low | Upstream role tracing for Gotchas 1A, 3, 4A, 7 (`< 2 ms`) + variable-cardinality estimand aggregation. |

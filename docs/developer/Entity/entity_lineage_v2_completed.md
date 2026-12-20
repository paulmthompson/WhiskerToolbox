# Entity & Lineage v2 + `ShadowOracle` v2 — Completed Engineering Diary & Baseline Audit

**Purpose:** Historical baseline audit, architectural decision rationale (including rejected alternatives), and step-by-step verification receipts for completed **Entity Track A (`Phases 0–2: Steps 0.1–0.2, 1.1–1.4, 2.1–2.4`)** and **`ShadowOracle` v2 (`Phases S1–S2: Steps S1.1–S1.3, S2.1–S2.2`)**.  
**Active Forward-Looking Plans:** [Entity & Lineage System v2 Roadmap](entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap](shadow_oracle_v2_roadmap.md) · [Propagated Uncertainty & Pre-Analytical Diagnostics Roadmap](../architecture/uncertainty_and_diagnostics_roadmap.md)  
**Canonical Module Reference Docs:** [Entity Library (`index.qmd`)](index.qmd) · [ContainerIdentity (`ContainerIdentity.qmd`)](ContainerIdentity.qmd) · [EntityGroupManager v2 (`EntityGroupManager.qmd`)](EntityGroupManager.qmd) · [IPayloadProvider & Write Modes (`../DataManager/IPayloadProvider.qmd`)](../DataManager/IPayloadProvider.qmd) · [Identity & Ownership Commands (`../Commands/identity_commands.qmd`)](../Commands/identity_commands.qmd) · [Entity Invariant Checker & `ShadowOracle` Harness (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [C++26 Static Reflection Opportunities (`../architecture/cpp26_reflection_opportunities.qmd`)](../architecture/cpp26_reflection_opportunities.qmd)

---

## 1. Historical Baseline Audit (v1 State Prior to v2 Refactor)

*(Historical snapshot captured prior to Track A Phases 0–2; Gaps 1, 2, 5, and 8 are now resolved in `src/`, Gap 3 is scheduled for Track A Phase 3, and Gaps 4, 6, and 7 are scheduled for Track B Phases 4–6.)*

1. **`EntityRegistry` v1 Double Hash-Map, String Duplication, & Per-Element Locking *(✅ Resolved in Phase 1)*:**
   - Stored `std::unordered_map<EntityTupleKey, EntityId>`, `std::unordered_map<EntityId, EntityDescriptor>`, and `std::unordered_set<EntityId> m_deleted_ids`.
   - For a 200,000-mask dataset under `"whisker_masks_left_camera"`, `ensureId()` acquired `m_mutex` 200,000 times, allocated 400,000 hash nodes, and duplicated the key string 400,000 times.
2. **Incomplete Ownership, Liveness, & `local_index` Sync Across Containers + Missing Identity Commands *(✅ Resolved in Phases 1–2)*:**
   - **Bug A (Same-Frame Delete-Then-Append Collision in `RaggedTimeSeries`):** `addAtTime(t, val)` computed `local_index = end - start` and called `ensureId(..., t, local_index)`. Deleting element `0` of 3 at frame `t` dropped `end - start` from 3 to 2, causing the next `addAtTime(t, ...)` to query `local_index = 2` and collide with the still-live `EntityId` originally minted at `local_index = 2`.
   - **Bug B (Move Into Occupied Timestamp in `EntityRegistry::rebindDataKey`):** Kept the source's `local_index`, overwriting `m_tuple_to_id` whenever the destination container already had an element at `(t, local_index)`.
   - **Bug C (`DigitalEventSeries::rebuildAllEntityIds` & `addEvent` Tuple Corruption):** Passed loop index `TimeFrameIndex{i}` (`0, 1, 2, ...`) instead of `owning->getEvent(i)` as the event timestamp, and `owning->size()` instead of `0` as `local_index`.
   - **Bug D (Missing Tombstoning & Rebinding Across `RaggedTimeSeries`, `DigitalEventSeries`, & `DigitalIntervalSeries`):** `DigitalEventSeries::removeEvent()` / `clear()` omitted `markDeleted()` (uncovered by `ShadowOracle` on seed 4), and neither `RaggedTimeSeries` (`PointData`, `LineData`, `MaskData`) nor `DigitalIntervalSeries` wired `rebindOwnerAndIndex()` on `moveByEntityIds()` or `markDeleted()` on removal/clear.
   - **Bug E (32-Bit `interval.end` Packing Into `int local_index`):** `DigitalIntervalSeries` packed 64-bit `interval.end` timestamps into 32-bit `int local_index`, truncating hardware clock ticks `> INT_MAX` and tripping `assert(local_index >= 0)` on negative relative intervals.
   - **Bug F (`DigitalEventSeries::moveByEntityIds` Collision Orphan):** Moving an event onto a timestamp already occupied in `target` failed `target.addEvent(t, id)` yet still deleted `id` from `source` and called `rebindDataKey(id, target)`, leaving an orphaned ghost `EntityId` (**confirmed semantic: skip/leave colliding events in `source` by default**).
   - **Bug G (`DigitalIntervalSeries::setEventAtTime(t, false)` Split):** Splitting an interval removed the original interval without `markDeleted()` and inserted both split sub-intervals with sentinel `EntityId{0}`.
   - Missing `RenameData`, `RenameTimeFrame`, `DeleteData`, `SetTimeFrame`, `MoveByEntityIds`, and `DeleteByEntityIds` commands.
3. **Eager `_entity_to_index` Hash Maps Dominate Bulk Append Cost *(⏳ Scheduled for Track A Phase 3)*:**
   - `OwningRaggedStorage`, `OwningDigitalEventStorage`, and `OwningDigitalIntervalStorage` eagerly populate `std::unordered_map<EntityId, size_t>` (~77% of monotonic append runtime in `BM_RaggedStorage_AppendMonotonic`).
4. **No Fault-Tolerant SoA Shortcut Between `ImplicitEntityMapping` and 200k-Node `EntityMappedLineage` *(⏳ Scheduled for Track B Phase 4)*:**
   - `LineageResolver::resolveByEntityId()` only handled `EntityMappedLineage` (`~15+ MB`, 360k heap allocations for 180k lines), while `resolveToSource()` / `resolveToRoot()` returned `{}` across `EntityMappedLineage` hops and `EntityResolver::resolveByEntityIdToRoot()` was a 1-hop stub.
5. **$O(N)$ Linear Scans in `DataManagerEntityDataSource` *(✅ Resolved in Step 0.2; storage-internal `OwningDigitalIntervalStorage` overlapping fallback scheduled for Step 3.1)*:**
   - `getEntityIds()`, `getAllEntityIdsAtTime()`, and `getElementCount()` scanned all elements linearly for `DigitalEventSeries` and `DigitalIntervalSeries`.
6. **Commands & Transform Executors Bypass Provenance Recording *(⏳ Scheduled for Track B Phase 5)*:**
   - `ContainerTransformMetadata` lacked lineage fields, and `RunTransformsV2Pipeline`, `DataManagerPipelineExecutor`, `TensorDesignBuilder`, and `CopyByTimeRange` executed without recording derived recipes.
7. **Zero Representation of Temporal Neighbor Coupling or In-Place Revisions *(✅ Mode 2 revisions resolved in Step 2.2; `CouplingStencil` scheduled for Track B Step 4.2)*:**
   - Filtering, smoothing, derivatives, and Z-scoring lacked a compact neighborhood descriptor (`CouplingStencil`).
8. **Synthetic `EntityId` Substitution for Non-Entity Scatter Rows *(✅ Resolved in Step 2.4b–2.4c)*:**
   - `applyFeatureColorsToScene()` and `ScatterPlotOpenGLWidget` previously stuffed raw 0-based scatter indices (`0..N-1`) into `EntityId::id`.

---

## 2. Confirmed Architectural Decisions & Rejected Alternatives

1. **Decision 1 — Identity-Stable 64-bit `EntityId` + 24-Byte `EntitySlot` Arena (`edit_version` & `owner_or_meta_idx`):**
   - `EntityId` remains a monotonically assigned 1-based 64-bit integer (`1, 2, 3, ...`) directly indexing `std::vector<EntitySlot> m_slots` in `EntityRegistry`, with `owner_or_meta_idx` pointing to the owning `ContainerMeta` slot (`O(1)` container rename without touching 200k element slots) and true 0-based `local_index` ordinals across all discrete kinds (including `IntervalEntity`).
   - Historical snapshots and DAG edges use `VersionedEntityId { EntityId id; uint32_t version; }`.
   - *Why alternatives were rejected:* Bit-packing version bits into `EntityId` breaks `id - base_id` Tier 1 subtraction and invalidates `EntityGroupManager` / `SelectionContext` memberships on every in-place edit; 128-bit `EntityId` doubles SoA `_entity_ids` memory bandwidth for zero lookup gain; recycling dead IDs introduces ABA aliasing risks on external foreign keys (`EntityGroupManager`, `RowType::EntityId`, `SpatialIndex`).
2. **Decision 2 — Distinct `ContainerEntity` (`DataObject`s) & `TimeFrameEntity` (`TimeFrame` Clocks) + Bipartite Multi-In/Out `OpNode`s:**
   - Keeping `TimeFrameEntity` distinct from `ContainerEntity` prevents namespace collisions when a data key and clock key share a name (e.g., `"camera"`), keeps neural/behavioral `ContainerCohort` groups free of clocks, and allows clock-sync / TTL frame-drop uncertainty to attach directly to a clock's `EntityId`.
   - True bipartite multi-input / multi-output `OpNode`s represent `MoveByTimeRange(A -> B)` (`2 in -> 2 out`), batch Kilosort/DLC loads (`1 file -> 400 units`), and `createTensorColumnViews` (`1 Tensor -> C Analog`) atomically.
3. **Decision 3 — Intrinsic `ContainerIdentity` Embedded in Every `DataObject` & `TimeFrame` + Two-Layer `EntityRegistry` / `DataManager` Split:**
   - Replaced cached `(std::string _identity_data_key, EntityRegistry *)` inside `DataObject`s with header-light `ContainerIdentity` (`{weak_ptr<EntityRegistry>, EntityId container_id, uint32_t edit_version, uint32_t head_op_id, uint64_t merkle_hash}`), eliminating stale-string bugs on `RenameData`.
   - Default-constructed, copied, CoW-view, and `ShadowReplay` objects stay unbound (`container_id = EntityId{0}`, `0` locks, `0` arena growth across $K = 1{,}000$ Monte Carlo draws); detached interactive widget previews reuse **one** unbound preview `ContainerEntity` slot for the widget's lifetime (`bindDetachedPreview`), promoting in $O(1)$ on save.
   - `EntityRegistry` is the single zero-payload naming, topology, and provenance authority; `DataManager` indexes materialized payloads strictly by `EntityId` (`_data_by_id`, `_times_by_id`) and implements `IPayloadProvider` alongside thread-local `OverlayPayloadProvider`.
4. **Decision 4 — Three Explicit Container Write Modes, `InMemoryRoot` Protection, & Session-Preserving Logical Serialization:**
   - **Mode 1 (`NewContainer`):** Out-of-place `A -> B` with fresh contiguous `[base_id, base_id + N_B)` IDs.
   - **Mode 2 (`InPlaceRevision`):** Identity-preserving `A(v) -> A(v+1)` carrying surviving `_entity_ids` forward and tombstoning only `0`-bit drops; defaults to Mode 1 when `A` has `AnchorState::InMemoryRoot` so unbacked in-memory raw values are not clobbered before uncertainty replay unless destructive overwrite is explicitly requested.
   - **Mode 3 (`WholesaleReplacement`):** Bulk-tombstones old owned elements before binding an unrelated replacement payload under the same key.
   - Workspace serialization persists logical keys/tuples/recipes rather than ephemeral session `EntityId` integers.

---

## 3. Completed Entity Track A Diary (`Phases 0–2`)

### Phase 0: Baseline State-Machine Harness & Fast Datasource Lookups

- **Step 0.1 — `ShadowOracle` v1 & `validateEntityInvariants()` Property Test (`✅ Complete`):**
  - Built production `validateEntityInvariants(dm)` (`src/DataManager/Entity/EntityInvariantChecker.hpp/.cpp`) enforcing exact live `EntitySlot` $\leftrightarrow$ owning container `_entity_ids` bijections, plus the initial randomized `ShadowOracle` harness that immediately exposed undocumented Bugs C, D, and multi-hop `LineageResolver` breaks alongside audited Bugs A and B (`1,000` random seeds in `< 1 s`).
- **Step 0.2 — Fix $O(N)$ Linear Scans in `DataManagerEntityDataSource` (`✅ Complete`):**
  - Replaced linear scans in `src/DataManager/Lineage/DataManagerEntityDataSource.cpp` with `std::ranges::equal_range` binary search on `DigitalEventSeries`, version-coherent `prefix_max_end` $O(\log N)$ range search on `DigitalIntervalSeries` (handling overlapping/nested intervals), $O(1)$ sized-range lookups on `RaggedTimeSeries`, and `TimeFrame`-independent `getStoredEntityId()` extraction. Verified across 200k-element $O(\log N)$ latency gates under ASan (`0` `clang-tidy` warnings).

### Phase 1: Core Entity Types, `EntityRegistry` v2 Flat Arena, & Owning-Storage Sync

- **Step 1.1 — `ContainerEntity`, `TimeFrameEntity`, & `VersionedEntityId` in `EntityTypes.hpp` (`✅ Complete`):**
  - Added `EntityKind::ContainerEntity`, `EntityKind::TimeFrameEntity`, `constexpr` exhaustive `entityKindToString()` / `entityKindFromString()` / `isDiscreteElementEntityKind()` / `isContainerLevelEntityKind()`, modernized `EntityId` (`constexpr`, `<=>`, `isValid()`), and defined `VersionedEntityId` (`77/77` `ctest` targets under `-Werror=switch`, `0` warnings).
- **Step 1.2 — `EntityRegistry` v2 Flat 24-Byte `EntitySlot` Arena, `ContainerMeta` Catalog, & True 0-Based `IntervalEntity` Indexing (`✅ Complete`):**
  - Replaced `m_id_to_descriptor` and `m_deleted_ids` with `std::vector<EntitySlot> m_slots` (`static_assert(sizeof(EntitySlot) == 24)`), added `DataKeyId` string interning + `std::vector<ContainerMeta> m_containers` (with separate `DataObject` vs. `TimeFrame` key namespaces), replaced string-heavy `m_tuple_to_id` with a flat open-addressed `CompactTupleKey` table, and switched `DigitalIntervalSeries` / `OwningDigitalIntervalStorage` to canonical `(start, end)` ordering with true 0-based `local_index` ordinals (fixing 64-bit timestamps `> INT_MAX` and negative relative intervals). Verified `81/81` `ctest` suites; 200k-entity footprint measured at `~8.0 MB` (`<= 10 MB` gate).
- **Step 1.3 — Complete Owning-Storage Liveness, Ownership, & Same-Frame `local_index` Compaction Across All 5 Discrete Containers (`✅ Complete`):**
  - Wired `markDeleted()`, `rebindOwnerAndIndex()`, and same-frame sibling `local_index` compaction inside owning storage mutators across `PointData`, `LineData`, `MaskData` (`RaggedTimeSeries`), `DigitalEventSeries`, and `DigitalIntervalSeries`; kept CoW views (`createView` / `materialize`) unbound; skipped colliding target timestamps in `DigitalEventSeries::moveByEntityIds()`; and tombstoned/minted proper IDs on `DigitalIntervalSeries` coalescing and `setEventAtTime(t, false)` splits. Removed `[!shouldfail]` from all 17 `Bugs A–G` regressions (`100%` green across `82/82` `ctest` targets).
- **Step 1.4 — Batch `ensureIds()` & Contiguous `[base_id, base_id + N)` Range Allocation (`✅ Complete`):**
  - Added single-lock `ensureIds()`, `ensureIdsGroupedByTime()`, `ensureIdsAtTime()`, and `ensureSequentialIds()` with single `m_slots.resize()` + pre-sized `m_tuple_buckets` `[base_id, base_id + N)` fast path whenever `live_element_count == 0` and tuples are monotonic. Verified `DataManager::setData()` on 200,000 masks acquires `m_mutex` **exactly `1` time** (`mutexLockCount()` delta `== 1`).

### Phase 2: `ContainerIdentity`, `EntityId`-Primary `DataManager`, Identity Commands, & `EntityGroupManager` v2

- **Step 2.1 — Unified 1-Based `version()` & Embedded `ContainerIdentity` Across All `DataObject`s + `TimeFrame` (`✅ Complete`):**
  - Unified container/clock `version()` onto 1-based `std::uint32_t` across all `DataObject`s and `TimeFrame`; declared `std::shared_ptr<EntityRegistry> _entity_registry` first in `DataManager` (above `_times_by_id` and `_data_by_id`) with `enable_shared_from_this` + `stackLifetimeToken()`; embedded `ContainerIdentity` across `PointData`, `LineData`, `MaskData`, `DigitalEventSeries`, `DigitalIntervalSeries`, `AnalogTimeSeries`, `RaggedAnalogTimeSeries`, `TensorData`, `MediaData`, and `TimeFrame`; deleted cached `_identity_data_key` strings; wired single-lock `registerContainerWithGroupedElements(...)` (`ownerContainer(elem_id) == obj->containerId()`) and single-slot detached preview reuse (`bindDetachedPreview`).
- **Step 2.2 — `EntityRegistry` Naming Authority, `EntityId`-Primary `DataManager`, `IPayloadProvider`, & Three Write Modes (`✅ Complete`):**
  - Made `EntityRegistry` the authoritative naming & history catalog (`renameContainer`, `historicalContainersForKey`, `historicalTimeFramesForKey`, `liveContainers`, `liveTimeFrames`, `catalogObservers()`); refactored `DataManager` to store payloads/clocks strictly by `EntityId` (`_data_by_id`, `_times_by_id`, `getData<T>(EntityId)`, `getTime(EntityId)`) and split `DataManager` internals into focused translation units; implemented `IPayloadProvider` & thread-local `OverlayPayloadProvider`; stamped `DiskBackedAnchor` / `GeneratorAnchor` / `InMemoryRoot`; and implemented `writeData` / `reviseDataInPlace` (`NewContainer`, `InPlaceRevision` with 1:1 & survivor-index carry-forward, `WholesaleReplacement`).
- **Step 2.3 — Undoable Container & Ownership Identity Commands (`✅ Complete`):**
  - Implemented, registered, documented, and fuzz-verified (`execute()` + LIFO `undo()` stack-drain workspace restoration) six commands under `src/Commands/Identity/`: `RenameData`, `RenameTimeFrame`, `SetTimeFrame` (bumping `edit_version`), `DeleteData`, `MoveByEntityIds` (supporting cross-clock timestamp conversion and batch collision skipping via `moveByEntityIdsAtTimes`), and `DeleteByEntityIds`.
- **Step 2.4 — `EntityGroupManager` v2, `RowType::EntityId` on `TensorData::RowDescriptor`, & Scatter Glyph `point_indices` Cleanup (`✅ Complete`):**
  - **2.4a:** Added 1-based group/factor `edit_version`, `GroupRole::{Scratchpad, ConditionLevel, ContainerCohort}`, mutually exclusive `ConditionFactor` levels (`Lick_Left` / `Lick_Right`), `ContainerCohort` helpers, read-only `EntityRegistry::findId`, and logical JSON group export/import (`0` orphan minting) + `constexpr` `entityKindFromString` deduplication.
  - **2.4b:** Added `RowType::EntityId` (`std::shared_ptr<std::vector<EntityId> const>` foreign-key rows) + single-table `constexpr` `rowTypeToString`/`rowTypeFromString`, `RowDescriptor::filterRows` ($O(1)$ zero-copy identity fast path), and `TensorData::create2D`, propagating row `EntityId`s through `PCA`/`t-SNE`/`RobustPCA`/`ICA`/`TensorWhitening`/`TensorCAR`, `MLCore` (`DimReductionPipeline`, `SupervisedDimReductionPipeline`, and `LabelAssembler` with `isAlive` checks), CSV `#<id>` / Numpy `_rows.npy` IO, Python bindings, `TensorTableModel`, `MLCore_Widget`, and `ShadowOracle` `ten_eid`.
  - **2.4c:** Eliminated synthetic `0..N-1` `EntityId` stuffing in `CorePlotting` and `ScatterPlotWidget` via `IndexedMappedElement`, `RenderableGlyphBatch::point_indices`, `RenderableScene::point_spatial_index` (`queryPointIndex`), and matching-`EntityId` `TensorEntityId × TensorEntityId` scatter/feature-color joins.
- **Step 2.5 — Post-Phase 2 Seam Hardening: Lazy `TensorColumnBuilders` `RenameData` TDD Fix & Misuse-Resistant `ClockTicks` / `EntityRegistry` Lookups (`✅ Complete`):**
  - **Red $\to$ Green TDD (`TensorColumnBuilders` + `TensorDesignBuilder`):** Demonstrated 5 failing Red tests where lazy `ColumnProviderFn` closures and `InvalidationWiringFn` broke after `EntityRegistry::renameContainer` (including silent wrong-container reads when a vacated key name was reused, shifted invalidation indices on mixed `interval_property` + data columns, and an ASan `stack-use-after-return` from dangling `[&storage, &tensor]` observer captures when `TensorData` was moved out of `buildTensor()`). Fixed by binding closures to `ContainerEntity` `EntityId` + `IPayloadProvider const &` (supporting `OverlayPayloadProvider` without `DataManager`), aligning 1:1 `EntityId` invalidation slots across `interval_property` columns, and adding move- and destruction-safe `LazyInvalidationRelay` on `TensorData` (preserving `ShadowOracle` bystander version invariance).
  - **Zero-Allocation `ClockTicks` & `EntityRegistry` Lookups + Legacy `EntityDescriptor` Retirement:** Deleted `EntityDescriptor`, `EntityTupleKey`, `EntityTupleKeyHash`, `EntityRegistry::get()`, and `EntityRegistry::getLive()`. Added `IPayloadProvider::resolveEntityClockTicks(EntityId) -> std::optional<ClockTicks>` (enforcing `ClockTicks` at cross-object boundaries and returning `std::nullopt` for tombstoned IDs and `ContainerEntity`/`TimeFrameEntity`), plus `trivially_copyable` zero-allocation `ClockScopedStorageLocation` (`findLiveStorageLocation`), `HistoricalEntityRecord` (`getHistorical`), `getSlotIfAlive`, and interned `DataKeyId` queries (`findInternedKeyId`, `findLiveOwnerKeyId`, `findTimeFrameByKeyId`), migrating all production and test callers (`EntityInvariantChecker`, `LabelAssembler`, `TimeEntityGroupQueries`, `BuildScatterPoints`, `EntityGroupManager`).

---

## 4. Completed `ShadowOracle` v2 Diary (`Phases S1–S2`)

*(Motivation: Replaced the 1,370-line operational `ShadowOracle` v1 model—whose duplicate shadow math scaled $O(N_{\text{methods}})$—with a zero-shadow-state pre/post snapshot + 7-bucket algebraic contract architecture that scales in $O(1)$ harness code.)*

- **Step S1.1 — `IdentitySnapshot`, `SnapshotDiff`, & `TombstoneLedger` (`✅ Complete`):**
  - Built `tests/Entity/oracle_v2/IdentitySnapshot.hpp/.cpp` capturing containers, elements (`edit_version`), clocks (`TimeEntity` slots), `EntityGroupManager` groups (`edit_version`), and direct-indexed `RegistrySlotSnapshot`s with zero observer side effects, plus $O(1)$ bitflag `TombstoneLedger` non-resurrection tracking.
- **Step S1.2 — Universal Bucket `0–6` Transition Verifiers (`✅ Complete`):**
  - Built `tests/Entity/oracle_v2/IdentityContractVerifier.hpp/.cpp` verifying `IdentityInvariant`, `InPlaceValueMutation`, `PureMint`, `MonotonicTombstone`, `PartitionTransfer`, `CoalesceOrBranch`, and `DerivedTransformMapping` alongside `validateEntityInvariants(dm)`.
- **Step S1.3 — v1 Parity Validation & `[!shouldfail]` Regression Consolidation (`✅ Complete`):**
  - Confirmed `ShadowOracle` v2 caught all v1 bug classes (`Bugs A–G`) with zero method-specific shadow state, consolidated regressions into `tests/Entity/oracle_v2/KnownBugsRegression.test.cpp`, and retired `ShadowOracle` v1.
- **Step S2.1 — Modular `method_tables/` & Shared `tests/shared/stochastic/` Fuzzer (`✅ Complete`):**
  - Extracted oracle-agnostic `FuzzRng`, `StochasticDataBuilders`, and `StochasticWorkspaceSeeder` under `tests/shared/stochastic/`, added `consteval containerToString<T>()` / `containerToDmDataType<T>()` to `DataTraits`, and organized 77 C++ `DataObject` operations across per-type files in `tests/Entity/oracle_v2/method_tables/` (`52,000` ASan fuzzer ops + `1,000` invariant audits in `~1.05 s`).
- **Step S2.2 — Frozen Copy-on-Write View Isolation (`Law A3`) & Multi-Clock `TimeEntity` Invariants (`✅ Complete`):**
  - Built `FrozenCowViewPool` (`CowViewIsolationVerifier.hpp/.cpp`) auditing bit-exact float (`std::bit_cast<uint32_t>`), timestamp, and `EntityId` immutability across live CoW views and 2-level views-of-views (`DigitalEventSeries`, `DigitalIntervalSeries` disjoint/overlapping, `AnalogTimeSeries`, `TensorColumnAnalogStorage`, `TensorData` including `RowType::EntityId`), plus `MultiClockTimeEntityTracker` (`20,000+` `Law A3` checks within the `< 1.5 s` ASan budget).

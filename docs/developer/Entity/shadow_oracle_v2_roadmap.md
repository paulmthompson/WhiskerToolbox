# `ShadowOracle` v2 — Active Roadmap (`Phases S4–S5`)

> **Status:** Phases `S1`, `S2`, `S3`, & **`S4` (`Steps S4.0a–S4.0d, S4.1, S4.2` — deduplicated `oracle_v2`, lean `MetamorphicLineageVerifier` Laws M1/M2, `TransformFuzzCatalog` 100% `ElementRegistry` auto-discovery, and unguarded `TransformFuzzCoverage` sweep)** are **implemented** (`0` `src/` edits; `Tests #114–#115` intentionally left unguarded and failing on the 4 real production bugs / stencil mismatches cataloged below for the upcoming bugfix/fuzz branch).  
> **Active Next Step (`🟢 Wave 3 Ready`):** Incorporate the Phase S4 findings on the bugfix/fuzz branch, then proceed to **Phase S5 (Coverage-Guided Google `FuzzTest` Integration, Trace Shrinking, & $N = 200{,}000$ Big-O Gate)** alongside [Entity Track B `Steps 5.4a–5.4e` & `Phase 6`](entity_lineage_v2_roadmap.md), [Diagnostics `Phases D1–D3`](../architecture/uncertainty_and_diagnostics_roadmap.md), and [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).  
> **Related Docs:** [Entity Invariant Checker & `ShadowOracle` Reference (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [Command Observer Roadmap (`../Commands/command_observer_roadmap.md`)](../Commands/command_observer_roadmap.md) · [Widget Command Routing Roadmap (`../Commands/widget_command_routing_roadmap.md`)](../Commands/widget_command_routing_roadmap.md) · [Entity & Lineage System v2 Roadmap](entity_lineage_v2_roadmap.md) · [Diagnostics & Uncertainty Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Completed Diary (`entity_lineage_v2_completed.md`)](entity_lineage_v2_completed.md)

---

## 1. Active Contract Buckets & Algebraic / Metamorphic Laws

`ShadowOracle` v2 verifies arbitrary sequences of `DataObject` methods, `ICommand`s, and `TransformsV2` pipelines in **$O(1)$ harness code** by capturing pre/post `IdentitySnapshot`s (`captureIdentitySnapshotInto`), checking `validateEntityInvariants(dm)` and monotonic `TombstoneLedger` non-resurrection, and asserting one of **seven declarative `IdentityContract` buckets** (`tests/Entity/oracle_v2/IdentityContract.hpp`):

| Bucket (`IdentityContract`) | Allowed Transitions & Invariants Checked Automatically |
| :--- | :--- |
| **`0: IdentityInvariant`** | Queries, CoW views, exporters, `RenameData`, `RenameTimeFrame`, failed commands (`!result.success`): identical `container_id`, ordered elements, `1`-based `container_version`, `merkle_hash`, groups, and live IDs (allowing only `old_key -> new_key` alias change on `Rename`). |
| **`1: InPlaceValueMutation`** | Mutable handles, `SetTimeFrame`, `ChangeImageSize`, `UpsampleTimeFrame(overwrite)`, Mode 2 1:1 in-place revisions (`A -> A`): bystanders unchanged; `A` keeps `container_id` and ordered element `EntityId`s (`0` minted/tombstoned, 100% group retention) with `container_version` incremented on mutation. |
| **`2: PureMint`** | `addAtTime`, `addEvent`, `LoadData` (fresh), `SynthesizeData` (fresh), `CopyByTimeRange`, `CloneData`: bystanders/sources untouched; `B_before ⊆ B_after`; minted IDs disjoint from `ledger.ever_seen_ids` and `isAlive == true`. |
| **`3: MonotonicTombstone`** | `clearByEntityIds`, `clearAtTime`, `removeEvent`, `clear`, `DeleteData`: bystanders untouched; `A_after ⊆ A_before` (`0` minted); vanished IDs satisfy `isAlive == false` and enter `ledger.ever_tombstoned_ids`. |
| **`4: PartitionTransfer`** | `moveByEntityIds(A -> B)`, `MoveByEntityIds`, `MoveByTimeRange`: exact set conservation `(A_after ∪ B_after) == (A_before ∪ B_before)` and `A_after ∩ B_after == ∅`; `0` minted/tombstoned; moved IDs rebind `owner == B` and retain group memberships. |
| **`5: CoalesceOrBranch`** | Interval coalescing, `setEventAtTime(t, false)` split, `RunTransformsV2PipelineAtTime` frame merge: vanished IDs tombstoned (`isAlive == false`); new IDs disjoint from `ledger.ever_seen_ids`. |
| **`6: DerivedTransformMapping`** | Out-of-place `TransformsV2` & `TensorDesignBuilder` (+ Mode 3 `WholesaleReplacement` on existing target keys): upstream inputs `{X_1..X_k}` 100% untouched; output `Y` mints fresh IDs and passes `Laws M1 & M2`. |

* **Law A1 (`ICommand` `execute()` + `undo()` Round-Trip — ✅ Live):** Undoable commands satisfy their forward contract (`S_0 -> S_1`) and reverse `undo()` contract (`S_1 -> S_2`) across mid-stream pops and LIFO stack drains without resurrecting tombstoned `EntityId`s.
* **Law A2 (`Rename` & Alias Commutativity — ✅ Live):** `EntityRegistry::renameContainer` / `RenameData` / `RenameTimeFrame` commute with lazy `TensorDesign` (`LazyColumnTensorStorage`), group memberships, key history, and `VersionedEntityId` DAG replay.
* **Law A3 (Frozen Copy-on-Write View Isolation — ✅ Live):** Pinned CoW views and 2-level views-of-views remain bit-for-bit immutable (`std::bit_cast<uint32_t>(float)`, timestamps, `EntityId`s) across arbitrary mutations on owning source containers.
* **Law M1 (Non-Ancestor Counterfactual Invariance — Phase S4):** Perturbing or deleting input elements in $X' \setminus \text{resolveToRoot}(Y, y_j)$ (outside `resolveInfluenceWindow`) leaves $y_j$ unchanged under $Y' = P(X')$.
* **Law M2 (Localized Ancestor Sensitivity — Phase S4):** Perturbing a single claimed ancestor $r \in \text{resolveToRoot}(Y, y_j)$ never alters any output $y_k$ whose claimed root set excludes $r$.

---

## 2. Completed Phases Summary (`Phases S1–S3` — Archived)

Detailed verification receipts and architectural rationale are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md):

- [x] **Steps S1.1–S1.3 (`IdentitySnapshot`, Bucket `0–6` Verifiers, & v1 Retirement)** — Zero-side-effect snapshots, $O(1)$ `TombstoneLedger`, and 17 green `Bugs A–G` regression gates in `KnownBugsRegression.test.cpp`.
- [x] **Steps S2.1–S2.2 (Modular `method_tables/` + `Law A3` CoW View & Multi-Clock `TimeEntity` Fuzzer)** — 77 C++ `DataObject` operations across 7 families (`52,000` ASan ops + `20,000+` CoW checks in `< 1.5 s`).
- [x] **Step S3a (Cohort 1 `6 / 21` Identity Commands + `SchemaParamSynthesizer` + `Diagnostics` Sampling)** — `RenameData`, `RenameTimeFrame`, `SetTimeFrame`, `DeleteData`, `MoveByEntityIds`, `DeleteByEntityIds` (`6 / 6` undoable).
- [x] **Step S3b (Cohort 2 `15 / 21` Frame-Range, Interval, Clock Upsample, & Navigation Commands)** — `${current_frame}` / `${mark_frame}` substitution, `TimeController`, and 6 production storage/command bug fixes (`7 / 15` undoable).
- [x] **Step S3c + Post-S3c Decoupling (Cohort 3 `18 / 21` Generator & Persistence Round-Trips + `CommandFuzzCatalog` Sidecar)** — RAII `/tmp` `ScratchArtifactPool` (`0` leaks), 20-generator `SynthesizeData` synthesis, `ContainerEntity`-addressed `LoadData::undo()` (`8 / 18` undoable), and eviction of all fuzzer/contract enums out of `src/` into `tests/Entity/oracle_v2/CommandFuzzCatalog.hpp`.
- [x] **Step S3d + Entity Step 5.3 Enrollment (`ICommandObserver` Dispatch Seam, Unified `executeSequence` Routing, `ForEachKey` / `RunTransformsV2Pipeline*` / `CloneData` / `CopyByEntityIds`, & `23 / 23` = 100% Completeness Gate)** — Landed Tier-2 `ICommandObserver` / `CommandObserverHub` / `undoCommand()`, `ForEachKey` nested `executeSequence()` delegation (`nesting_depth + 1`), `ScratchPipelineSynthesizer`, `CommandContractGuard`, and undoable `CloneData` + `CopyByEntityIds` (`10` statically undoable commands verified across `1,000` ASan seeds).

---

## 3. Active Implementation Plan (`Phases S4–S5`)

### Phase S4: `oracle_v2` Deduplication, Lean Metamorphic Lineage Oracle (`Laws M1 & M2`), & Registry-Driven `TransformsV2` Coverage (`Wave 2 — Unlocks After Entity Steps 5.1–5.2`)

> **Prerequisite Tier-2 Cleanup (Complete):** `ElementRegistry::getAllContainerTransformNames()`, chained `BitmaskSurvivor1To1` composition in `composeSequentialMappings()` (deduplicated across `TransformPipeline.cpp` and `DataManagerIntegration.cpp`), and missing `TransformCouplingCatalog` extractors (`PruneOverlappingIntervals`, `ShiftDigitalEventSeries`, `NormalizeDigitalEventSeriesRelative`) have already landed.
> **Execution Rule:** Execute **stepwise** (`S4.0b -> S4.0c -> S4.0d -> S4.1 -> S4.2`), keeping `test_entity_state_machine` green at each step. Cohesive core modules (`IdentitySnapshot`, `IdentityContractVerifier`, `CommandContractGuard`, `CommandFuzzCatalog`, `method_tables/*`, `KnownBugsRegression`) are intentionally left untouched.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/` + `tests/shared/stochastic/`):**
  * Owns one shared bit-exact element digest & window helper (`ContainerDigest`), one shared workspace query/seeding layer (`StochasticWorkspaceSeeder`), one in-memory pipeline synthesizer (`ScratchPipelineSynthesizer` reusing `TransformPipeline` / `TypeChainResolver` / `PipelineLoader`), `TransformFuzzCatalog` (small sidecar rules reading `ElementRegistry`), and `MetamorphicLineageVerifier` (read-only counterfactual replay checking `Laws M1 & M2` via `uint64_t` bit digests).
* **Non-Goals / Forbidden Knowledge:** `TransformsV2` (`Tier 2`) and `Entity` (`Tier 1`) undergo **zero** header edits for Phase S4. `TransformMetadata` and `ContainerTransformMetadata` do **not** learn about `IdentityContract` or `MetamorphicLineageVerifier`. No parallel copies of pipeline builders, 8-type snapshot visitors, or workspace seeders may be introduced inside `tests/Entity/oracle_v2/`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TransformsV2` | `Tier 2` | `None` (queried read-only via `ElementRegistry::getAllTransformNames()`, `getAllContainerTransformNames()`, & `getParameterSchema()`) | `None` | **Zero** production rebuild |
| `test_entity_state_machine` | `Test` | **`S4.0b`:** **NEW** `oracle_v2/ContainerDigest.hpp` (extracted from `CowViewIsolationVerifier.cpp`)<br>**`S4.0c`:** **MODIFY** `tests/shared/stochastic/StochasticWorkspaceSeeder.hpp` & `oracle_v2/ScratchPipelineSynthesizer.hpp`<br>**`S4.0d`:** `RegistryCommandFuzzer.cpp` internal split (`0` `.hpp` edits)<br>**`S4.1–S4.2`:** **NEW** `oracle_v2/MetamorphicLineageVerifier.hpp`, `oracle_v2/TransformFuzzCatalog.hpp` | `None` (already links `TransformsV2` from `Step S3d`) | Single leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW (Step S4.0b): tests/Entity/oracle_v2/ContainerDigest.hpp
// Single shared bit-exact hashing, element-count, & ClockTicks window extraction reused by
// CowViewIsolationVerifier (Law A3), RegistryCommandFuzzer, and MetamorphicLineageVerifier (Laws M1 & M2).
namespace Neuralyzer::Entity::OracleV2 {

class BitDigest64 {
public:
    void mixU64(std::uint64_t v) noexcept;
    void mixI64(std::int64_t v) noexcept;
    void mixF32Bits(float v) noexcept; // std::bit_cast<std::uint32_t>(v)
    void mixBool(bool v) noexcept;
    void mixString(std::string_view sv) noexcept;
    [[nodiscard]] std::uint64_t value() const noexcept;
};

[[nodiscard]] std::size_t containerElementCount(DataTypeVariant const & container);

/// 8-byte per-element bit-exact digest (`std::bit_cast<uint32_t>(float)` + timestamps),
/// avoiding heavyweight geometry snapshot copies under AddressSanitizer.
[[nodiscard]] std::vector<std::uint64_t> hashElementsBitExact(DataTypeVariant const & container);

/// Whole-container bit-exact digest (used by FrozenCowViewPool).
[[nodiscard]] std::uint64_t hashContainerBitExact(DataTypeVariant const & container);

/// Per-element physical ClockTicks intervals `[start, end]` in container iteration order.
[[nodiscard]] std::vector<Lineage::ClockTicksWindow> extractElementClockTicksWindows(
        DataTypeVariant const & container,
        TimeFrame const * clock);
} // namespace Neuralyzer::Entity::OracleV2

// MODIFY (Step S4.0c): tests/shared/stochastic/StochasticWorkspaceSeeder.hpp
// Consolidates duplicated workspace queries/seeding from SchemaParamSynthesizer,
// ScratchPipelineSynthesizer, MethodTableFuzzer, and RegistryCommandFuzzer.
namespace Neuralyzer::TestStochastic {

struct LiveContainerEntry {
    EntityId container_id{0};
    std::string key;
    DM_DataType data_type{DM_DataType::Unknown};
    EntityId clock_id{0};
    std::string time_key;
};

[[nodiscard]] std::vector<LiveContainerEntry> collectLiveContainers(DataManager & dm);
[[nodiscard]] std::vector<std::string> collectLiveClockKeys(DataManager & dm);
[[nodiscard]] std::vector<EntityId> collectOwnedDiscreteElements(
        DataManager & dm, EntityId container_id);
TwoClockHandles seedAllWorkspaceFamilies(
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_payload_serial,
        std::vector<HostedDataSlot> & out_slots);
} // namespace Neuralyzer::TestStochastic

// MODIFY (Step S4.0c): tests/Entity/oracle_v2/ScratchPipelineSynthesizer.hpp
// Single pipeline builder returning an in-memory validated TransformPipeline (used by Phase S4)
// while synthesizeScratchPipeline() remains a thin JSON-file wrapper for RunTransformsV2Pipeline*.
namespace Neuralyzer::Entity::OracleV2 {

struct SynthesizedTransformPipeline {
    Transforms::V2::TransformPipeline pipeline;
    Transforms::V2::Examples::PipelineDescriptor descriptor;
    DM_DataType output_data_type{DM_DataType::Unknown};
    std::vector<std::string> step_names{};
};

[[nodiscard]] std::optional<SynthesizedTransformPipeline> synthesizeTransformPipeline(
        DM_DataType input_data_type,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        std::size_t max_steps = 3U,
        bool prefer_mergeable_output = false,
        TransformFuzzCatalog const * catalog = nullptr);
} // namespace Neuralyzer::Entity::OracleV2

// NEW (Step S4.1): tests/Entity/oracle_v2/MetamorphicLineageVerifier.hpp
namespace Neuralyzer::Entity::OracleV2 {

struct MetamorphicVerificationReport {
    bool ok = true;
    std::size_t sampled_outputs_checked = 0;
    std::size_t law_m1_checks = 0;
    std::size_t law_m2_checks = 0;
    std::vector<std::string> violations{};
};

/// Read-only counterfactual verifier over a hosted source -> derived container pair.
/// Resolves claimed ancestors via EntityRegistry::resolveElementToRoots + resolveInfluenceWindow
/// (in ClockTicks; treats GlobalMomentCoupling as whole-session coupled), runs unbound replays
/// P(X') and P(X'') via Transforms::V2::executePipeline, and compares uint64_t bit digests:
/// - Law M1 (Non-Ancestor Invariance): perturbing X \ Ancestors(y_j) leaves digest(y_j) identical.
/// - Law M2 (Localized Sensitivity): perturbing r in Ancestors(y_j) never alters digest(y_k)
///   for any y_k whose claimed ancestor set excludes r.
[[nodiscard]] MetamorphicVerificationReport verifyPipelineMetamorphicLineage(
        DataManager const & dm,
        Transforms::V2::TransformPipeline const & pipeline,
        EntityId source_container_id,
        EntityId derived_container_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_outputs = 16);
} // namespace Neuralyzer::Entity::OracleV2

// NEW (Step S4.2): tests/Entity/oracle_v2/TransformFuzzCatalog.hpp
// Tiny test-owned sidecar rules for TransformsV2 auto-discovery; 0 edits to ElementRegistry.hpp.
namespace Neuralyzer::Entity::OracleV2 {

struct TransformFuzzRule {
    bool skip_pipeline_fuzz = false;         ///< True for multi-input or pre_reductions-bound transforms
    bool skip_metamorphic_replay = false;    ///< Auto-set from !is_deterministic
    bool is_expensive = false;               ///< Auto-set from metadata::is_expensive (capped under ASan)
    IdentityContract out_of_place_contract = IdentityContract::DerivedTransformMapping;
    IdentityContract mode2_in_place_contract = IdentityContract::InPlaceValueMutation;
    TestStochastic::FuzzFieldBindingMap param_bindings{};
};

class TransformFuzzCatalog {
public:
    void setRuleOverride(std::string transform_name, TransformFuzzRule rule);
    /// Returns registered override if present, or auto-derived rule from ElementRegistry metadata.
    [[nodiscard]] TransformFuzzRule resolveRule(std::string_view transform_name) const;
};

[[nodiscard]] TransformFuzzCatalog const & defaultTransformFuzzCatalog();
} // namespace Neuralyzer::Entity::OracleV2
```

#### 4. Alternatives Considered & Concrete Stepwise Checklist (`Steps S4.0–S4.2`)
* **Alternatives Considered:**
  * *Selected:* Deduplicate `oracle_v2` primitives first in three small independent commits (`S4.0b–S4.0d`), reuse `ScratchPipelineSynthesizer` + `RunTransformsV2Pipeline` / `TransformPipeline` instead of writing a second pipeline builder, and use `8 B` `uint64_t` bit-digests + bounded ASan-safe perturbations in `MetamorphicLineageVerifier`.
  * *Rejected:* (a) Adding `IdentityContract` onto `TransformMetadata` / `ContainerTransformMetadata` (violates Mandatory Stop-Rule #1); (b) adding a standalone `TransformPipelineFuzzer` that re-implements pipeline building, validation, `OpNode` commitment, and a third 8-type geometry snapshotter (added >2,300 redundant LOC and spiked ASan memory usage under LibTorch/OpenCV).

* **Step S4.0 — Stepwise Deduplication of Existing `tests/Entity/oracle_v2/` (`~550–650 LOC` net reduction across audited files):**
  - [x] **`Step S4.0a` (Read-Only Duplication Audit — Complete):** Audited all `39` files (`17,593 LOC`) across `oracle_v2` & `tests/shared/stochastic`, identifying the 5 exact duplication hotspots (`CowViewIsolationVerifier` `BitDigest64` + 7 `pin*View` copies, 4-file `collectLiveContainers`/seeding copies, disk-coupled `ScratchPipelineSynthesizer`, and monolithic 507-line `runRegistryCommandFuzzer`).
  - [x] **`Step S4.0b` (`ContainerDigest` Extraction + `CowViewIsolationVerifier` Slimming — Complete):**
    * Created `tests/Entity/oracle_v2/ContainerDigest.{hpp,cpp}` exposing `BitDigest64`, `containerElementCount()`, `hashContainerBitExact()`, `hashElementsBitExact()`, and `extractElementClockTicksWindows()`.
    * Refactored `CowViewIsolationVerifier.cpp` (`-117 LOC` net) to consume `ContainerDigest` and collapse the 7 copy-pasted `pin*View` methods into 1 shared `makePinnedEntry` helper; `CowViewIsolation` + `ContainerDigest` tests (`Tests #75–#78`) and `clang-tidy` (`0` warnings) green.
  - [x] **`Step S4.0c` (Shared `StochasticWorkspaceSeeder` Queries + In-Memory `ScratchPipelineSynthesizer` — Complete):**
    * Consolidated `LiveContainerEntry`, `kSeededWorkspaceFamilies`, `collectLiveContainers()`, `collectLiveClockKeys()`, `collectOwnedDiscreteElements()`, and `seedAllWorkspaceFamilies()` into `tests/shared/stochastic/StochasticWorkspaceSeeder.{hpp,cpp}`, removing duplicated copies across `SchemaParamSynthesizer.cpp`, `ScratchPipelineSynthesizer.cpp`, `MethodTableFuzzer.cpp`, and `RegistryCommandFuzzer.cpp`.
    * Factored `ScratchPipelineSynthesizer.{hpp,cpp}` to expose `synthesizeTransformPipeline(...)` returning a validated in-memory `TransformPipeline` (accepting an optional `TransformEligibilityFn` predicate), with `synthesizeScratchPipeline(...)` reduced to a thin `savePipelineToFile` wrapper; `24 / 24` `ShadowOracle` tests (`22.49 s`) and `clang-tidy` (`0` warnings) green.
  - [x] **`Step S4.0d` (`RegistryCommandFuzzer.cpp` Targeted Cleanup — Complete):**
    * Dropped 7 concrete `DataObject` headers, replaced the 7-type `has_rows` `if/else` chain with `containerElementCount() > 0U` from `ContainerDigest`, and split `runRegistryCommandFuzzer()` into `buildGeneratorCatalog`, `recordSavedScratchArtifact`, and `runFuzzSeed` (`-108 LOC` net across `S4.0c–S4.0d` on `RegistryCommandFuzzer.cpp`); full `24 / 24` `ShadowOracle` suite and `clang-tidy` (`0` warnings) green.

* **Step S4.1 — Lean Counterfactual Lineage Verifier (`Laws M1 & M2`) & Deterministic Fault-Injection Gate (`✅ Complete`):**
  - [x] Implemented `tests/Entity/oracle_v2/MetamorphicLineageVerifier.{hpp,cpp}` directly atop `ContainerDigest::hashElementsBitExact()` (`8 B` `uint64_t` compares) and `extractElementClockTicksWindows()`, taking read-only `DataManager const &`, executing unbound `executePipeline()` replays, and applying strictly bounded perturbations (`perturbMaskBounded` keeps bounding boxes compact under ASan + OpenCV/LibTorch).
  - [x] Verified fast deterministic fault-injection & integration tests (`tests/Entity/oracle_v2/MetamorphicLineageVerifier.test.cpp`, `3 / 3` passed in `1.90 s` under ASan, `clang-tidy` `0` warnings): (1) 1-bit shift in `BitmaskSurvivor1To1` fails Laws M1/M2 while clean passes with `0` new `EntityRegistry` slots; (2) 1-sample shrunk `WindowStencil` radius fails Laws M1/M2; (3) multi-step `MaskToLine -> ExtractLineSubsegment`, `GlobalMomentCoupling` (`PruneOverlappingIntervals`), and `ClockTicks` `ShiftDigitalEventSeries` all pass cleanly.

* **Step S4.2 — Thin Registry-Driven `TransformsV2` Coverage & Bounded Fuzzer (`✅ Implemented — Unguarded Failing on Real Findings`):**
  - [x] Implemented `tests/Entity/oracle_v2/TransformFuzzCatalog.{hpp,cpp}` (`90` + `93` LOC) auto-resolving every element (`getAllTransformNames()`) and container (`getAllContainerTransformNames()`) transform from `ElementRegistry` metadata and replaced `ScratchPipelineSynthesizer`'s hardcoded 3-name denylist (`-14` LOC).
  - [x] Added `tests/Entity/oracle_v2/TransformFuzzCoverage.test.cpp` (`~485` LOC, `Tests #113–#115`): (1) `ElementRegistry` auto-discovery completeness gate (`Test #113` passes in `0.51 s`); (2) exhaustive single-transform Mode 1 / Mode 2 (`ManualInMemory` protection + Derived `InPlaceRevision`) / Laws M1 & M2 sweep (`Test #114`, `0.61 s` under ASan); (3) bounded 15-seed × 4-pipeline 1-to-4 step randomized pipeline fuzzer (`Test #115`, `0.64 s` under ASan) reusing `ScratchPipelineSynthesizer::synthesizeTransformPipeline`.
  - [x] Left `Tests #114–#115` **strictly unguarded** (using `CHECK(meta.ok)` so every violation is reported without aborting on the first bug) and deferred all `src/` fixes to the dedicated bugfix/fuzz branch.

#### 5. Production Bugs & Stencil Discrepancies Discovered by Phase S4 (Tracked in [Fuzz Bug Ledger](../fuzz/fuzz_bug_ledger.md))

Running `Tests #113–#115` unguarded (`1.84 s` total under ASan; `0` crashes, `0` Mode 1 / Mode 2 `IdentityContract` violations) immediately exposed the following real `src/` issues (plus one test-perturbation ordering nuance to check), now registered as **`FUZZ-003`–`FUZZ-007`** in [`tests/fuzz/bug_ledger.json`](../../../tests/fuzz/bug_ledger.json) and [Fuzzing Bug Ledger](../fuzz/fuzz_bug_ledger.md):

1. **[`FUZZ-003` — CRITICAL Silent Data Corruption] `AnalogTimeSeries::setData(values, times)` scrambles value-to-timestamp alignment on non-chronological inputs:**
   * **Repro pipelines (`Test #115`):** `PointCoordinateReduction -> SumReduction -> ...`, `PointCoordinate -> SumReduction -> SumReduction`, `ExtractLineSubsegmentWithContext -> CalculateLineLengthWithContext -> SumReduction -> AnalogDifference`, `CalculateMaskAreaWithContext -> SumReduction -> AnalogDifference`, `CalculateLineAngleWithContext -> SumReduction -> AnalogIntervalThreshold`.
   * **Root cause:** `OwningRaggedStorage::_insertEntry()` (`src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/storage/OwningRaggedStorage.hpp:391-403`) appends out-of-order timestamp blocks at the back (`_blocks_chronological = false`), so `RaggedTimeSeries::elements()` iterates in insertion-block order (e.g., `[t=7, t=2]`). Both `PointCoordinateReduction` (`src/TransformsV2/algorithms/PointCoordinateReduction/PointCoordinateReduction.cpp:94-125`) and `PipelineOutputBuilder<AnalogTimeSeries, float>::finalize()` (`src/TransformsV2/detail/PipelineOutputBuilder.hpp:128-137`) pass those unsorted `(values, times)` vectors to `AnalogTimeSeries::setData(analog_vector, time_vector)` (`src/DataObjects/AnalogTimeSeries/Analog_Time_Series.cpp:181-191`). `setData` stores `analog_vector` as-is while `SparseTimeIndexStorage` (`src/TimeFrame/TimeIndexStorage.cpp:206-210`) silently runs `std::sort(_time_indices.begin(), _time_indices.end())`, pairing frame `7`'s value with frame `2` and vice versa.
   * **Candidate fix:** In `AnalogTimeSeries::setData(analog_vector, time_vector)`, add an $O(N)$ `std::is_sorted(time_vector.begin(), time_vector.end())` fast-path and co-sort `(time_vector, analog_vector)` when unsorted (fixing all callers in one place with zero header/ABI changes).

2. **[`FUZZ-004` — CRITICAL Unit/Scale Corruption] `shiftDigitalEventSeries()` writes `ClockTicks` directly into `TimeFrameIndex` storage:**
   * **Repro pipelines (`Test #114` stdout + `Test #115`):** `ShiftDigitalEventSeries -> EventToInterval` (and `Index 70/90/180/270 out of range for time frame of size 40` warnings during `Test #114`/`#115`).
   * **Root cause:** `shiftDigitalEventSeries()` (`src/TransformsV2/algorithms/Temporal/NormalizeTime.hpp:243-276`) iterates `input.view()` (which converts stored `TimeFrameIndex` values into physical `ClockTicks`, e.g., `frame 7 -> tick 70` on a 10-tick clock), adds `params.offset`, and then constructs `TimeFrameIndex(shifted_event.getValue())` (`TimeFrameIndex{70 + offset}`) on the original `TimeFrame` without converting `ClockTicks` back to `TimeFrameIndex` (scaling indices by the clock stride and pushing them past `getTotalFrameCount()`).

3. **[`FUZZ-005` — Stencil Mismatch] Sample-index neighbor transforms vs. frame-unit `WindowStencil` on sparse/gapped containers:**
   * **Repro pipelines (`Test #114` & `Test #115`):** `TensorCentralDifference` on gapped `ten_time` (`t = {2, 10, 20}`), `AnalogDifference` on gapped `ana_sparse` (`t = {1, 4, 9, 15, 22, 29}`), and `SumReduction -> AnalogDifference`.
   * **Root cause:** `AnalogDifference` (`src/TransformsV2/algorithms/AnalogDifference/AnalogDifference.cpp`), `TensorCentralDifference` (`src/TransformsV2/algorithms/TensorCentralDifference/TensorCentralDifference.cpp:130-143`), and `TensorTemporalNeighbors` (`src/TransformsV2/algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.cpp`) read adjacent **array rows** (`src_r ± w`) regardless of `TimeFrameIndex` gaps, while `TransformCouplingCatalog.cpp:102-159` models them with `WindowStencil{.in_clock_ticks = false}` in **`TimeFrameIndex` frame units** (exact on dense unit-stride containers, under-approximated across gaps).

4. **[`FUZZ-006` — Stencil Mismatch] `AnalogIntervalThreshold` (and `AnalogEventThreshold`) local `WindowStencil` vs. greedy lockout / run-merging cascades:**
   * **Repro pipelines (`Test #114` & `Test #115`):** `AnalogIntervalThreshold`, `AnalogIntervalThreshold -> IntervalToEvent`, `AnalogIntervalThreshold -> IntervalToEvent -> NormalizeDigitalEventSeriesRelative -> ShiftDigitalEventSeries`.
   * **Root cause:** `TransformCouplingCatalog.cpp:173-208` declares a local `WindowStencil(lockout_time, min_duration)` for downstream diagnostics, whereas greedy lockout / contiguous threshold-run merging can shift or merge intervals across arbitrarily long runs when non-ancestor samples cross threshold.

5. **[`FUZZ-007` — Investigate on Fuzz Branch] `NormalizeDigitalEventSeriesRelative -> NormalizeDigitalEventSeriesRelative` Law M1 index shift (`Test #115`):**
   * **Repro pipeline (`Test #115`):** `NormalizeDigitalEventSeriesRelative -> NormalizeDigitalEventSeriesRelative` failed Law M1 at `output idx=3` after perturbing 5 non-ancestor events.
   * **Likely cause:** Check both (a) `TransformCouplingCatalog` stencil composition for signed `alignment_time` offsets and (b) `MetamorphicLineageVerifier`'s `DigitalEventSeries` perturbation in `cloneWithPerturbedElements`: shifting a non-ancestor event *across* an ancestor event's timestamp in sorted `DigitalEventSeries` order changes `y_j`'s flat array index while keeping `cf_digests.size() == n_dst`, tripping `digestPreserved`'s positional index check.

---

### Phase S5: Coverage-Guided Google `FuzzTest` Integration, Trace Shrinking, & $N = 200{,}000$ Big-O Gate (`Wave 3`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/`):** Owns `FuzzActionDescriptor` and `FuzzActionStreamInterpreter` (deterministic state-machine replay independent of any fuzzing framework) plus the $N = 200{,}000$ empirical $O(M)$ scaling gate.
  * **`fuzz_shadow_oracle_v2` (`Test` — `tests/fuzz/integration/`):** Adapts Google `FuzzTest` domain combinators onto `std::vector<FuzzActionDescriptor>` for coverage-guided mutation and automatic 2–4 step counterexample shrinking.
* **Non-Goals / Forbidden Knowledge:** Zero changes under `src/`; `tests/Entity/` stays decoupled from GoogleTest/`FuzzTest` link dependencies so Catch2 `ctest` runs remain fast.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `test_entity_state_machine` | `Test` | `oracle_v2/FuzzActionStreamInterpreter.hpp` + `oracle_v2/LineageScalingGate.test.cpp` | `None` | Leaf test binary |
| `fuzz_shadow_oracle_v2` | `Test` | `tests/fuzz/integration/fuzz_shadow_oracle_v2.cpp` | Links `oracle_v2` sources + `fuzztest` (`ENABLE_FUZZ_TESTS`) | Optional leaf fuzz binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: tests/Entity/oracle_v2/FuzzActionStreamInterpreter.hpp
namespace Neuralyzer::Entity::OracleV2 {

enum class FuzzActionKind : std::uint8_t {
    DataObjectMethod = 0,
    RegisteredCommand = 1,
    PinCowView = 2,
    PopLifoUndo = 3,
    TransformPipelineStep = 4
};

struct FuzzActionDescriptor {
    FuzzActionKind kind = FuzzActionKind::DataObjectMethod;
    std::uint16_t selector = 0;       ///< Modulo-mapped into active method/command/transform table
    std::uint64_t param_seed = 0;     ///< Deterministic sub-seed for SchemaParamSynthesizer
};

/// Replays an arbitrary shrinkable action vector against a fresh workspace, verifying
/// Bucket 0-6 transitions, Laws A1-A3, Laws M1-M2, and validateEntityInvariants(dm).
[[nodiscard]] ContractVerificationReport executeFuzzActionStream(
        std::span<FuzzActionDescriptor const> actions);
} // namespace Neuralyzer::Entity::OracleV2
```

#### 4. Sub-Steps & Exit Gates (`Steps S5.1–S5.2`)
* **Step S5.1 — Coverage-Guided `FUZZ_TEST` Target (`tests/fuzz/integration/fuzz_shadow_oracle_v2.cpp`):** Wraps `executeFuzzActionStream` in `FUZZ_TEST(ShadowOracleV2Fuzz, ArbitraryActionStreamsPreserveContracts)` so multi-step violations automatically shrink to minimal 2–4 step reproducers.
* **Step S5.2 — Empirical $O(M)$ Scaling & `< 64 KB` Memory Gate at $N = 200{,}000$:** Construct $N = 200{,}000$ source entities, execute chains of $M \in \{1, 8, 32\}$ steps (10%-drop `MaskToLine`, windowed filters, `MoveByEntityIds`, `RenameData`, reductions), and assert:
  1. Single-element `resolveToRoot` latency at $N = 200{,}000$ is $\le 2\times$ latency at $N = 1{,}000$ ($O(1)$ in $N$).
  2. Latency scales linearly in step depth $M$ ($\le O(M)$).
  3. Peak lineage arena overhead for a 200k-element 10%-drop step stays `< 64 KB` (vs. `> 15 MB` in v1 `EntityMappedLineage`).

---

## 4. Cross-Roadmap Co-Evolution Matrix (`ShadowOracle` v2 $\leftrightarrow$ Entity & Lineage v2 $\leftrightarrow$ Diagnostics)

| Wave | `ShadowOracle` v2 Phase | Parallel Partner Work Across Entity & Diagnostics | Touched `src/` Tiers | Net Test-Code Scaling |
| :---: | :--- | :--- | :---: | :--- |
| **Done** | **Phases S1–S3 (`23 / 23` gate)** | Entity Track A `Phases 0–3`, Track B `Phase 4` + `Steps 5.1–5.3` (`ProvenanceDag` `OpNode` arena, batched `TransformsV2`, `CloneData` + `CopyByEntityIds`), & partner [Command Observer `Phases C1–C4`](../Commands/command_observer_roadmap.md) *(pending merge)* | Archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) | `23 / 23` commands (`10` undoable) live; **1 sidecar entry per new `Phase W3` `ICommand`** |
| **Wave 2**<br>*(Now)* | **Phase S4** *(Unlocked)* | **Parallel with:** [Entity `Steps 5.4a–5.4e` & `Phase 6`](entity_lineage_v2_roadmap.md) + [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md) + [Diagnostics `Phases D1–D2` (`D1.1–D2.4`)](../architecture/uncertainty_and_diagnostics_roadmap.md) | **None** (`0` `src/` edits) | **$0$ lines per new `TransformsV2` algorithm** |
| **Wave 3** | **Phase S5** | **Parallel with:** [Diagnostics `Phase D3` (`ShadowDagEvaluator` `D3.1–D3.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d3-wave-3---unlocks-once-entity-steps-5152-land-parallel-shadowdagevaluator-gotcha-9-pipeline-fuzzing-propagated-error--upstream-surrogates) | **None** (`0` `src/` edits) | ~120 lines `FUZZ_TEST` adapter |

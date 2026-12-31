# `ShadowOracle` v2 — Active Roadmap (`Phases S4–S5`)

> **Status:** Phases `S1`, `S2`, `S3`, **`S4` (`Steps S4.0a–S4.0d, S4.1, S4.2` — deduplicated `oracle_v2`, lean `MetamorphicLineageVerifier` Laws M1/M2, `TransformFuzzCatalog` 100% `ElementRegistry` auto-discovery, and `WT_FUZZ_*`-scaled multi-threaded `TransformFuzzCoverage` Stage-1 campaign enrollment)**, & **`S4.4` (`[STANDALONE-PREREQ]` exception-free `std::expected<T, PipelineError>` orchestration & blanket-catch retirement; see [`PipelineError.qmd`](../transforms_v2/PipelineError.qmd))** are **implemented and green** (`9 / 9` Phase S4 findings `FUZZ-003`–`FUZZ-011` resolved on `main`).  
> **Active Next Step (`🟢 Wave 3 Ready`):** Execute **Phase S4.3 (100% Cross-Module Command Completeness, Multi-Input `TensorDesign` Lineage, & Metamorphic Uncertainty Laws `U1–U4`)** alongside [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise--provenance-continuity), then proceed to **Phase S5 (Coverage-Guided Google `FuzzTest` Integration, Trace Shrinking, & $N = 200{,}000$ Big-O Gate)** alongside [Entity Track B `Phase 6`](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation), [Propagated Uncertainty & Diagnostics (`Levels 1.7–5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15), and [Widget Command Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md).  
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
* **Law M1 (Non-Ancestor Counterfactual Invariance — ✅ Live):** Perturbing or deleting input elements in $X' \setminus \text{resolveToRoot}(Y, y_j)$ (outside `resolveInfluenceWindow`) leaves $y_j$ unchanged under $Y' = P(X')$.
* **Law M2 (Localized Ancestor Sensitivity — ✅ Live):** Perturbing a single claimed ancestor $r \in \text{resolveToRoot}(Y, y_j)$ never alters any output $y_k$ whose claimed root set excludes $r$.
* **Laws U1–U4 (Metamorphic Uncertainty & `CompiledShadowDag` Invariants — Phase S4.3):**
  * **Law U1 (Zero-Noise Identity & Zero Registry Allocation):** `sd = 0, shared_offset_sd = 0` yields `lower == nominal == upper`, `sd == 0`, `bias == 0` (`std::nullopt` on `IntervalTensor`), and `0` minted `EntitySlot`s / `OpNode`s during shadow replay.
  * **Law U2 (`RenameData` & Bystander-Mutation Invariance):** `RenameData` on roots/intermediates/target or mutating an unreached bystander container leaves `propagateMonteCarlo` (fixed `seed`) and `propagateDeltaInterval` bitwise identical.
  * **Law U3 (Small-Noise Interior Convergence):** On smooth `PointwiseCoupling` subgraphs away from boundary kinks, `DeltaIntervalPropagator` and `MonteCarloPropagator` `extractStandardError` agree within $O(1/\sqrt{K})$ sampling tolerance as $\sigma \to 0$.
  * **Law U4 (Non-Pointwise `CouplingStencil` Guard):** `propagateDeltaInterval` deterministically rejects subgraphs traversing `WindowStencil` (`past/future > 0`), `IntervalWindowCoupling`, or `GlobalMomentCoupling` edges rather than emitting canceled `0.0` bounds.

---

## 2. Completed Phases Summary (`Phases S1–S3` — Archived)

Detailed verification receipts and architectural rationale are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md):

- [x] **Steps S1.1–S1.3 (`IdentitySnapshot`, Bucket `0–6` Verifiers, & v1 Retirement)** — Zero-side-effect snapshots, $O(1)$ `TombstoneLedger`, and 17 green `Bugs A–G` regression gates in `KnownBugsRegression.test.cpp`.
- [x] **Steps S2.1–S2.2 (Modular `method_tables/` + `Law A3` CoW View & Multi-Clock `TimeEntity` Fuzzer)** — 77 C++ `DataObject` operations across 7 families (`52,000` ASan ops + `20,000+` CoW checks in `< 1.5 s`, all migrated onto Tier-1 physical `ClockTicks` / `ClockTicksInterval` query, `createView`, and mutator APIs with bulk `std::vector` unbound construction).
- [x] **Step S3a (Cohort 1 `6 / 21` Identity Commands + `SchemaParamSynthesizer` + `Diagnostics` Sampling)** — `RenameData`, `RenameTimeFrame`, `SetTimeFrame`, `DeleteData`, `MoveByEntityIds`, `DeleteByEntityIds` (`6 / 6` undoable).
- [x] **Step S3b (Cohort 2 `15 / 21` Frame-Range, Interval, Clock Upsample, & Navigation Commands)** — `${current_frame}` / `${mark_frame}` substitution, `TimeController`, and 6 production storage/command bug fixes (`7 / 15` undoable).
- [x] **Step S3c + Post-S3c Decoupling (Cohort 3 `18 / 21` Generator & Persistence Round-Trips + `CommandFuzzCatalog` Sidecar)** — RAII `/tmp` `ScratchArtifactPool` (`0` leaks), 20-generator `SynthesizeData` synthesis, `ContainerEntity`-addressed `LoadData::undo()` (`8 / 18` undoable), and eviction of all fuzzer/contract enums out of `src/` into `tests/Entity/oracle_v2/CommandFuzzCatalog.hpp`.
- [x] **Step S3d + Entity Step 5.3 & Widget W1–W3 Enrollment (`ICommandObserver` Dispatch Seam, Unified `executeSequence` Routing, `ForEachKey` / `RunTransformsV2Pipeline*` / `CloneData` / `CopyByEntityIds`, & `27 / 27` Core Completeness Gate)** — Landed Tier-2 `ICommandObserver` / `CommandObserverHub` / `undoCommand()`, `ForEachKey` nested `executeSequence()` delegation (`nesting_depth + 1`), `ScratchPipelineSynthesizer`, `CommandContractGuard`, and undoable `CloneData` + `CopyByEntityIds` (`23 / 23` core commands at `Step S3d`, expanded to `27 / 27` in `CommandFuzzCatalog` with `10` statically undoable commands verified across `1,000` ASan seeds, and expanding to `31 / 31` core commands / `14` undoable as `DeclareTimeFrame`, `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, and `CreateMaxValueTimeFrame` land in [JsonConfigLoading `Phase 1d`](../DataManager/IO/json_config_loading_refactor_roadmap.md); cross-module `BuildTensorDesign` & `PropagateUncertainty` queued for `Phase S4.3` catalog enrollment).

---

## 3. Active Implementation Plan (`Phases S4–S5`)

### Phase S4: `oracle_v2` Deduplication, Lean Metamorphic Lineage Oracle (`Laws M1 & M2`), & Registry-Driven `TransformsV2` Coverage (`✅ Complete`)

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

* **Step S4.2 — Thin Registry-Driven `TransformsV2` Coverage & `WT_FUZZ_*`-Scaled Multi-Threaded Campaign Fuzzer (`✅ Complete — All 6 Surfaced Findings Resolved, Enrolled in Stage 1`):**
  - [x] Implemented `tests/Entity/oracle_v2/TransformFuzzCatalog.{hpp,cpp}` (`90` + `93` LOC) auto-resolving every element (`getAllTransformNames()`) and container (`getAllContainerTransformNames()`) transform from `ElementRegistry` metadata and replaced `ScratchPipelineSynthesizer`'s hardcoded 3-name denylist (`-14` LOC).
  - [x] Added `tests/Entity/oracle_v2/TransformFuzzCoverage.test.cpp` (`Tests #123–#125`): (1) `ElementRegistry` auto-discovery completeness gate; (2) exhaustive single-transform Mode 1 / Mode 2 (`ManualInMemory` protection + Derived `InPlaceRevision`) / Laws M1 & M2 sweep; (3) multi-threaded 1-to-4 step randomized pipeline & metamorphic fuzzer wired to `FuzzCampaignEnv` (`WT_FUZZ_*` seed/date-seed/single-seed replay), `SwarmSubsetSampler` transform-subset selection, idempotent `resolvePipelinesPerSeed` scaling (`64` seeds × `4` pipelines in `ctest`/`smoke`, `50,000` seeds × `4` pipelines = `200,000` pipelines in `burn`, `300,000` seeds × `5` pipelines = `1,500,000` pipelines in `nightly`), `DeduplicatedSeedFailure` collection, and Stage-1 `SHADOW_ORACLE_SUITES` enrollment in `tools/ci/run_nightly_fuzz.py`.
  - [x] Kept the exhaustive sweep and multi-step pipeline fuzzer strictly unguarded so every violation is reported without aborting on the first failure, surfacing **`FUZZ-003`–`FUZZ-008`** in a single pass; all 6 findings are now resolved with colocated regression tests (`100%` PASS). *(Follow-up `[STANDALONE-PREREQ]` surface expansions—throttled `is_expensive` transform sampling on small containers, multi-input / `PipelineValueStore` pipeline synthesis, and coverage-guided `TransformsV2` execution under `Phase S5`—can land independently without touching `src/`.)*

#### 5. Production Bugs & Stencil Discrepancies Discovered & Resolved in Phase S4 (Tracked in [Fuzz Bug Ledger](../fuzz/fuzz_bug_ledger.md))

Running the Phase S4 sweep unguarded (`1.84 s` total under ASan; `0` crashes, `0` Mode 1 / Mode 2 `IdentityContract` violations) immediately exposed 5 production `src/` issues and 1 oracle perturbation ordering bug, tracked and closed as **`FUZZ-003`–`FUZZ-008`** in [`tests/fuzz/bug_ledger.json`](../../../tests/fuzz/bug_ledger.json) and [Fuzzing Bug Ledger](../fuzz/fuzz_bug_ledger.md):

1. **[`FUZZ-003` — ✅ Fixed (`4fe8da3b43`)] `AnalogTimeSeries::setData(values, times)` scrambled value-to-timestamp alignment on non-chronological inputs:** Co-sorted `(time_vector, analog_vector)` via `std::ranges::is_sorted` fast path + `std::ranges::stable_sort` in `Analog_Time_Series.cpp` with colocated regression tests in `Analog_Time_Series.test.cpp`. *(Unmasked `FUZZ-008` below.)*
2. **[`FUZZ-004` — ✅ Fixed (`4fe8da3b43`)] `shiftDigitalEventSeries()` wrote physical `ClockTicks` directly into `TimeFrameIndex` storage:** Updated `NormalizeTime.hpp` to convert shifted `ClockTicks` back via `TimeFrame::getIndexAtTime()` on populated clocks with colocated regression tests in `NormalizeTime.test.cpp`.
3. **[`FUZZ-005` — ✅ Fixed (`97060b164b`)] Sample-index neighbor transforms vs. frame-unit `WindowStencil` on sparse/gapped containers:** Migrated `AnalogDifference`, `TensorCentralDifference`, and `TensorTemporalNeighbors` onto physical `ClockTicks` contiguous segments (`SegmentGapPolicy` + `GapSegmentsTag` via `detail/SegmentedExecution.hpp`) with segment-local `Clamp`, `DerivativeScaling::PerClockTick` default, and gap-policy-aware `TransformCouplingCatalog` stencils. See [Temporal Gap Semantics & Physical Continuity](../TimeFrame/temporal_gap_semantics.qmd).
4. **[`FUZZ-006` — ✅ Fixed (`954fa5860e`)] `AnalogIntervalThreshold` (and `AnalogEventThreshold`) local `WindowStencil` vs. greedy lockout / run-merging cascades:** Updated `TransformCouplingCatalog` (`GlobalMomentCoupling` for `AnalogIntervalThreshold` always and `AnalogEventThreshold` when `lockout_time > 0`), migrated `lockout_time`/`min_duration` to physical `ClockTicks`, and replaced `AnalogIntervalThreshold`'s `timestamps[0..2]` heuristic with `SegmentGapPolicy` + `GapSegmentsTag` (`#124` exhaustive single-transform coverage now 100% PASS).
5. **[`FUZZ-007` — ✅ Fixed (`f5b4cd2db1`), `oracle_spec_bug`] `DigitalEventSeries` perturbation index crossing in `MetamorphicLineageVerifier`:** Constrained `DigitalEventSeries` perturbations in `cloneWithPerturbedElements()` to stay strictly within `(prev_unperturbed, next_unperturbed)` so shifted non-ancestors cannot jump across unperturbed ancestors and shift sorted flat indices (`#125` and all `31 / 31` `ShadowOracle` tests now 100% PASS).
6. **[`FUZZ-008` — ✅ Fixed (`1e769c45c9`)] Unsorted `RaggedTimeSeries -> AnalogTimeSeries` provenance order mismatch (unmasked by `FUZZ-003` fix):** Updated `TransformPipeline::executeImpl`, added `deriveContainerTransformMapping` (shared by `TransformPipeline.cpp` and `DataManagerIntegration.cpp`), and extended `composeSequentialMappings` via `composeFlatIndexMappings` so unsorted ragged-to-`AnalogTimeSeries` reductions emit exact chronological `PiecewiseRunMap` provenance (verified with colocated regression tests in `tests/TransformsV2/test_transform_lineage_integration.test.cpp`).
7. **[`FUZZ-009` — ✅ Fixed] `IntervalToEvent` (`Overlapping` `end`/`center` reordering & collisions) and `ShiftDigitalEventSeries` (boundary/coarse-bin collisions) provenance mismatch:** Surfaced immediately upon scaling `TransformFuzzCoverage` to `50,000` `WT_FUZZ_*` Swarm seeds; populated `*ctx.output_mapping` (`AffineBijection1To1` fast path when strictly increasing, `PiecewiseRunMap::fromIndexPairs` when reordered or deduplicated) with colocated regression tests in `IntervalToEvent.test.cpp` and `NormalizeTime.test.cpp`.
8. **[`FUZZ-010` — ✅ Fixed] Unbounded exponential column expansion in multi-step `TensorTemporalNeighbors` chains:** Added overflow-safe output column/element caps in `TensorTemporalNeighbors.cpp` (returning `nullptr` / `PipelineError` instead of attempting multi-GB allocations) plus ASan `hard_rss_limit_mb` campaign guardrails and colocated regression tests in `TensorTemporalNeighbors.test.cpp`.
9. **[`FUZZ-011` — ✅ Fixed] IEEE-754 `float32` `256.0f + 1e-5f` infinite loop in `resample_line_points` and unguarded `size_t` ratio cast in `generate_smoothed_line`:** Accumulated traversal distances in `double` with a bounded per-polyline sample cap in `line_resampling.cpp`, guarded non-finite/huge ratios in `parametric_polynomial_utils.cpp`, and added colocated regression tests in `LineResample.test.cpp`.

> **Orchestration Hardening & `TensorDesign` v2 Enrollment Completed (`Phase S4.4` & `TensorDesign` v2 — ✅ Trimmed):** Blanket `try / catch (std::exception const &)` and `catch (...)` wrappers across `TransformsV2`, `TensorDesign`, `Diagnostics`, and `oracle_v2` are retired in favor of `std::expected<T, PipelineError>` ([`PipelineError.qmd`](../transforms_v2/PipelineError.qmd)); `CompiledTensorDesignPlan` / `CompiledTensorDesignShadowOp` unification, `fuzz_tensor_design_registry` expansion, `BuildTensorDesign` (`32 / 32` commands in `CommandFuzzCatalog`), `verifyTensorDesignMetamorphicLineage`, and Stage-1 `TensorDesignFuzzCoverage` enrollment are shipped (see [`CompiledTensorDesignPlan.qmd`](../TensorDesign/CompiledTensorDesignPlan.qmd) and [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md)).

---

### Phase S4.3: Cross-Module Command Completeness, Multi-Input `TensorDesign` Lineage, & Metamorphic Uncertainty Laws (`U1–U4`)

* **Co-Implemented With:** [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise--provenance-continuity) and [Entity `Phase 6A` (`EventHistogramTensor` & `TransformsV2` Rate/Filter Consolidation)](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) *(with `TensorDesign` v2 + `BuildTensorDesign` `32 / 32` enrollment already shipped; see [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md))*.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/`):**
  * Registers all Tier-2 command modules (`register_core_commands()`, `register_tensordesign_commands()`, `register_diagnostics_commands()`) before asserting 100% `CommandFuzzCatalog` completeness (`enrolled.size() == reg.availableCommands().size()` — `29 / 29` pre-Phase-1d or `33 / 33` after [JsonConfigLoading `Phase 1d`](../DataManager/IO/json_config_loading_refactor_roadmap.md) enrolls `DeclareTimeFrame`, `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, and `CreateMaxValueTimeFrame`) so commands defined outside `src/Commands/` never bypass `IdentityContract` and `Law A1/A2` verification. Adds `secondary_output_key_field` (`"output_draws_key"`) on `CommandContractSpec` plus ancestor-root synthesis for `PropagateUncertaintyParams::root_uncertainties` (`std::vector<RootUncertaintyInput>`) so dual-output 2D+3D `PropagateUncertainty` runs never trigger false bystander violations. Because `Entity Phase 6A` consolidates rate collapse, kernel smoothing, IIR filtering, interval erosion/subdivision, condition demeaning, ACF, and estimand reduction (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `ResidualizeTensorByCondition`, `AnalogFilter`, `AdjustDigitalIntervals`, `SubdivideDigitalIntervals`, `Autocorrelation`, `SummarizeTensorEstimand`) as standard `TransformsV2` algorithms, **every new analysis operator enrolls automatically in `TransformFuzzCatalog` with `0` new test lines and `0` new commands**.
  * Extends `MetamorphicLineageVerifier` (`Laws M1 & M2`) to multi-input `"TensorDesign"` `OpNode`s (`mapping_input_slot = 0` row source + external `DataContainer` slots `1..M`, including `EventHistogramTensor` / `AnalogGridTensor` `[N_trials, T_bins]` and `ContainerCohort` designs), and owns `MetamorphicUncertaintyVerifier` checking `Laws U1–U4` over synthesized multi-hop `"TensorDesign" -> TransformsV2` subgraphs (including pipelines whose intermediate `OpNode`s produce variable-cardinality draws $N^{(k)} \neq N$ before terminating in `CollapseTrialTensor` `[T_bins, 1]` or `SummarizeTensorEstimand` `[1, P]`).
* **Non-Goals / Forbidden Knowledge:** Zero test enums or fuzz rules added to `src/TensorDesign/` or `src/Diagnostics/` (Mandatory Stop-Rule #1).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*` | `Tier 0–3` | `None` | `None` | **Zero** production rebuild |
| `test_entity_state_machine` | `Test` | **MODIFY:** `oracle_v2/CommandFuzzCatalog.hpp` (`secondary_output_key_field`, `registerAllFuzzableCommands()`), `oracle_v2/MetamorphicLineageVerifier.hpp`<br>**NEW:** `oracle_v2/MetamorphicUncertaintyVerifier.hpp` | `+ WhiskerToolbox::Diagnostics` (`TensorDesign` already linked) | Single leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: tests/Entity/oracle_v2/CommandFuzzCatalog.hpp
// Enrolls BuildTensorDesign & PropagateUncertainty (100% cross-module CommandRegistry completeness:
// 29 / 29 pre-Phase-1d, 33 / 33 post-JsonConfigLoading Phase 1d) via ContractScopeKind::DerivedOutput,
// adding optional secondary_output_key_field ("output_draws_key") so dual 2D+3D outputs and
// empty-output_key / populated-output_draws_key PropagateUncertainty runs pass bystander verification.
namespace Neuralyzer::Entity::OracleV2 {
struct CommandContractSpec {
    // ... existing fields ...
    /// Optional secondary derived output container key field (e.g. "output_draws_key" on PropagateUncertainty).
    std::string secondary_output_key_field{};
};

/// Idempotently invokes register_core_commands(), register_tensordesign_commands(),
/// and register_diagnostics_commands() so CommandRegistry completeness audits cover every Tier-2 command.
void registerAllFuzzableCommands();
} // namespace Neuralyzer::Entity::OracleV2

// MODIFY: tests/Entity/oracle_v2/MetamorphicLineageVerifier.hpp
namespace Neuralyzer::Entity::OracleV2 {
/// Counterfactual Laws M1 & M2 audit across multi-input "TensorDesign" OpNodes:
/// checks slot-0 row source (mapping_input_slot == 0) and column sources (slots 1..k) independently
/// via OverlayPayloadProvider + TensorDesign::CompiledTensorDesignShadowOp (`0` EntityRegistry allocs).
[[nodiscard]] MetamorphicVerificationReport verifyTensorDesignMetamorphicLineage(
        DataManager const & dm,
        EntityId designed_tensor_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_rows = 16);
} // namespace Neuralyzer::Entity::OracleV2

// NEW: tests/Entity/oracle_v2/MetamorphicUncertaintyVerifier.hpp
namespace Neuralyzer::Entity::OracleV2 {

struct UncertaintyOracleReport {
    bool ok = true;
    std::size_t law_u1_zero_noise_checks = 0;
    std::size_t law_u2_rename_bystander_checks = 0;
    std::size_t law_u3_delta_mc_convergence_checks = 0;
    std::size_t law_u4_non_pointwise_guard_checks = 0;
    std::vector<std::string> violations{};
};

/// Verifies Laws U1-U4 on a hosted root(s) -> derived target subgraph (AnalogTimeSeries or 2D TensorData):
/// - Law U1: sd == 0 & shared_offset_sd == 0 -> lower == nominal == upper, sd == 0, 0 EntityRegistry allocs.
/// - Law U2: RenameData on root/intermediate/target + bystander mutations preserve bitwise identical cubes.
/// - Law U3: When !dag.hasTemporalOrGlobalCoupling(), small-sigma Delta SE agrees with Monte Carlo SE.
/// - Law U4: When dag.hasTemporalOrGlobalCoupling(), propagateDeltaInterval returns std::unexpected.
[[nodiscard]] UncertaintyOracleReport verifySubgraphUncertaintyLaws(
        DataManager & dm,
        EntityId target_container_id,
        std::span<EntityId const> root_container_ids,
        std::mt19937_64 & rng);
} // namespace Neuralyzer::Entity::OracleV2
```

#### 4. Alternatives Considered & Exit Gates (`Steps S4.3a–S4.3b`)
* **Alternatives Considered:**
  * *Selected:* Register all Tier-2 command libraries explicitly in `registerAllFuzzableCommands()` inside `tests/Entity/oracle_v2/` and verify `Laws U1–U4` over synthesized `ScratchPipelineSynthesizer` + `TensorDesign` subgraphs.
  * *Rejected:* Auto-registering `Diagnostics` and `TensorDesign` commands inside `src/Commands/register_core_commands.cpp` (would invert the Tier-2 DAG by making `Commands` link `TensorDesign` and `Diagnostics`).
* **Exit Gates:**
  - [ ] **`Step S4.3a` (100% Cross-Module Command Completeness & Multi-Input / Multi-Clock `TensorDesign` Laws M1/M2):** `CommandRegistry` completeness gate (`enrolled.size() == reg.availableCommands().size()`) fails automatically if any command in `Commands`, `TensorDesign`, or `Diagnostics` lacks a `CommandFuzzCatalog` entry; `RegistryCommandFuzzer` exercises `BuildTensorDesign` + `PropagateUncertainty` (including dual `output_key` + `output_draws_key` and ancestor `root_uncertainties`) interleaved with `RenameData` / `DeleteData` / `Undo` (verifying `"PropagateUncertainty"` `OpNode` commitment and `EntityRegistry::findConsumerOps` staleness exclusion when `target` advances to a newer `edit_version`), and `verifyTensorDesignMetamorphicLineage` passes across multi-input and heterogeneous-`TimeFrame` (`ClockTicks`-converted) `PointData`/`AnalogTimeSeries`/`DigitalIntervalSeries` designs.
  - [ ] **`Step S4.3b` (Metamorphic Uncertainty Laws `U1–U4`):** `verifySubgraphUncertaintyLaws` passes across randomized single- and multi-clock pointwise (`Laws U1–U3`) and temporal/difference/threshold (`Laws U1, U2, U4`) pipelines with `0` `EntityRegistry` slot leaks under ASan.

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

#### 4. Sub-Steps & Exit Gates (`Steps S5.0–S5.2`)
* **Step S5.0 — Coverage-Guided `TransformsV2` Pipeline Execution Target (`tests/fuzz/integration/TransformsV2/fuzz_transforms_v2_execution.cpp`, *Done*):** Thin Google `FuzzTest` domain adapter over framework-agnostic `tests/shared/stochastic/StochasticDataBuilders.{hpp,cpp}` (`DM_DataType`-keyed container synthesis across all 8 non-media types and 5 `TensorData` row/storage backends) and `tests/shared/stochastic/PipelineFuzzFixtures.{hpp,cpp}` (`ElementRegistry::getCompatibleTransformsForContainer`, `SchemaParamSynthesizer::synthesizeJsonFromKnobs`, pre-reduction `PipelineValueStore` bindings, and $O(M)$ `PipelineExecutionProvenance` bounds checks), reaching `> 20,500` SanitizerCoverage edges (up from `333` in `fuzz_v2_parameter_io`) and surfacing `FUZZ-012`–`FUZZ-017`.
* **Step S5.1 — Coverage-Guided `FUZZ_TEST` State-Machine Target (`tests/fuzz/integration/fuzz_shadow_oracle_v2.cpp`):** Wraps `executeFuzzActionStream` in `FUZZ_TEST(ShadowOracleV2Fuzz, ArbitraryActionStreamsPreserveContracts)` so multi-step workspace/command violations automatically shrink to minimal 2–4 step reproducers.
* **Step S5.2 — Empirical $O(M)$ Scaling & `< 64 KB` Memory Gate at $N = 200{,}000$:** Construct $N = 200{,}000$ source entities, execute chains of $M \in \{1, 8, 32\}$ steps (10%-drop `MaskToLine`, windowed filters, `MoveByEntityIds`, `RenameData`, reductions), and assert:
  1. Single-element `resolveToRoot` latency at $N = 200{,}000$ is $\le 2\times$ latency at $N = 1{,}000$ ($O(1)$ in $N$).
  2. Latency scales linearly in step depth $M$ ($\le O(M)$).
  3. Peak lineage arena overhead for a 200k-element 10%-drop step stays `< 64 KB` (vs. `> 15 MB` in v1 `EntityMappedLineage`).

---

## 4. Cross-Roadmap Co-Evolution Matrix (`ShadowOracle` v2 $\leftrightarrow$ Entity & Lineage v2 $\leftrightarrow$ Diagnostics)

| Wave | `ShadowOracle` v2 Phase | Parallel Partner Work Across Entity & Diagnostics | Touched `src/` Tiers | Net Test-Code Scaling |
| :---: | :--- | :--- | :---: | :--- |
| **Done** | **Phases S1–S3 (`27 / 27` core gate)** | Entity Track A `Phases 0–3`, Track B `Phase 4` + `Steps 5.1–5.3` (`ProvenanceDag` `OpNode` arena, batched `TransformsV2`, `CloneData` + `CopyByEntityIds`), & [Command Observer `Phases C1–C4`](../Commands/command_observer_roadmap.md) | Archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) | `27 / 27` core commands (`10` undoable) live; **1 sidecar entry per new `ICommand`** |
| **Done** | **Phase S4** (`31 / 31` green) | Entity `Steps 5.4a–5.4e` (container mutation receipts & `owning*Span()`), [Widget Command Routing `Phases W1–W3`](../Commands/widget_command_routing_roadmap.md), [Diagnostics `Level 1` Core (`CompiledShadowDag`)](../architecture/uncertainty_and_diagnostics_roadmap.md), & `FUZZ-003`–`FUZZ-008` fixes | Bugfixes only (`0` test hooks in `src/`) | **$0$ lines per new `TransformsV2` algorithm** |
| **Done** | **Phase S4.4** (`std::expected<T, PipelineError>`) | Exception-free `TransformsV2` / `TensorDesign` / `Diagnostics` orchestration & fault-injection unmasking gate ([`PipelineError.qmd`](../transforms_v2/PipelineError.qmd)) | **`Tier 2` only** (`TransformsV2`, `TensorDesign`, `Diagnostics`; `0` Tier-0/1 edits, `0` test hooks in `src/`) | STL throws no longer masked as `IdentityInvariant` |
| **Wave 2.5**<br>*(Next)* | **Phase S4.3** (`PropagateUncertainty` `33 / 33` + `Laws U1–U4`; `BuildTensorDesign` `32 / 32` ✅ shipped) | **Co-Impl with:** [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise--provenance-continuity) + [Entity `Phase 6A`](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) (`AxisScale`, `EventHistogramTensor` / `AnalogGridTensor`, `TransformsV2` rate/filter/estimand algorithms) | **None** (`0` `src/` edits in `S4.3`) | **`0` test lines** for all `Phase 6A` / `Step 1.7` `TransformsV2` algorithms |
| **Wave 3** | **Phase S5** *(Ready)* | **Parallel with:** [Widget Command Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md) + [Propagated Uncertainty & Diagnostics `Levels 2–5`](../architecture/uncertainty_and_diagnostics_roadmap.md#pre-level-2-prerequisite-gate-entity-phase-6a-tensordesign-v2--unified-12-tutorial-dag-recipe-map) + [Entity `Phase 6B`](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) | **None** (`0` `src/` edits) | ~120 lines `FUZZ_TEST` adapter |

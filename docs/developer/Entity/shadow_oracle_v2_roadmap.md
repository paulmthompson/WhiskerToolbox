# `ShadowOracle` v2 — Active Roadmap (`Phases S4–S5`)

> **Status:** Phases `S1`, `S2`, `S3`, **`S4` (`Steps S4.0a–S4.0d, S4.1, S4.2` — deduplicated `oracle_v2`, lean `MetamorphicLineageVerifier` Laws M1/M2, `TransformFuzzCatalog` 100% `ElementRegistry` auto-discovery, and `TransformFuzzCoverage` Stage-1 campaign enrollment; `FUZZ-003`–`FUZZ-011` resolved)**, **`S4.4` (exception-free `std::expected<T, PipelineError>` orchestration; [`PipelineError.qmd`](../transforms_v2/PipelineError.qmd))**, and **`TensorDesign` v2 enrollment (`32 / 32` commands including all 4 `TimeFrame` commands + `BuildTensorDesign`, `verifyTensorDesignMetamorphicLineage`, and Stage-1 `TensorDesignFuzzCoverage`; [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md))** are **implemented and green**.  
> **Active Next Step (`🟢 Wave 2.5 Ready`):** Execute **Phase S4.3 (`PropagateUncertainty` `33 / 33` Command Completeness, `WindowedBlockRegistry` `TensorDesign` Coverage, & Metamorphic Uncertainty Laws `U1–U4`)** alongside [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise-uncertaintystore-retirement--provenance-continuity), then proceed to **Phase S5 (Coverage-Guided Google `FuzzTest` Integration, Trace Shrinking, & $N = 200{,}000$ Big-O Gate)** alongside [Entity Track B `Phase 6`](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation), [Propagated Uncertainty & Diagnostics (`Levels 1.7–5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15), and [Widget Command Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md).  
> **Related Docs:** [Entity Invariant Checker & `ShadowOracle` Reference (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [Command Core Types & Observers (`../Commands/core_types.qmd`)](../Commands/core_types.qmd) · [Widget Command Routing Roadmap (`../Commands/widget_command_routing_roadmap.md`)](../Commands/widget_command_routing_roadmap.md) · [Entity & Lineage System v2 Roadmap](entity_lineage_v2_roadmap.md) · [Diagnostics & Uncertainty Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Completed Diary (`entity_lineage_v2_completed.md`)](entity_lineage_v2_completed.md)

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

## 2. Completed Phases Summary (`Phases S1–S4.4` & `TensorDesign` v2 Enrollment — Archived)

Detailed verification receipts and architectural rationale are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md), [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md), and [Fuzzing Bug Ledger (`../fuzz/fuzz_bug_ledger.md`)](../fuzz/fuzz_bug_ledger.md):

- [x] **Steps S1.1–S1.3 (`IdentitySnapshot`, Bucket `0–6` Verifiers, & v1 Retirement)** — Zero-side-effect snapshots, $O(1)$ `TombstoneLedger`, and 17 green `Bugs A–G` regression gates in `KnownBugsRegression.test.cpp`.
- [x] **Steps S2.1–S2.2 (Modular `method_tables/` + `Law A3` CoW View & Multi-Clock `TimeEntity` Fuzzer)** — 77 C++ `DataObject` operations across 7 families (`52,000` ASan ops + `20,000+` CoW checks in `< 1.5 s`, all migrated onto Tier-1 physical `ClockTicks` / `ClockTicksInterval` query, `createView`, and mutator APIs with bulk `std::vector` unbound construction).
- [x] **Steps S3a–S3d + `TimeFrame` & `TensorDesign` Command Enrollment (`32 / 32` Enrolled Commands, `14` Statically Undoable)** — `SchemaParamSynthesizer`, `ScratchArtifactPool`, `ICommandObserver` / `CommandObserverHub` / `undoCommand()`, `ForEachKey` nested `executeSequence()`, `ScratchPipelineSynthesizer`, `CommandContractGuard`, `registerAllEnrolledCommandLibraries()` (`register_core_commands()` + `register_tensordesign_commands()`, covering all 4 `TimeFrame` commands and `BuildTensorDesign`), `verifyTensorDesignMetamorphicLineage` (multi-hop slot-0 row source + external column slots `1..M`), and Stage-1 `TensorDesignFuzzCoverage` (`PropagateUncertainty` queued as command `#33` in `Phase S4.3`).
- [x] **Phase S4 (`Steps S4.0–S4.2`) & Phase S4.4 (`std::expected<T, PipelineError>`)** — Extracted `ContainerDigest`, shared `StochasticWorkspaceSeeder` queries, in-memory `ScratchPipelineSynthesizer`, `MetamorphicLineageVerifier` (`Laws M1 & M2`), `TransformFuzzCatalog` 100% `ElementRegistry` auto-discovery, Stage-1 `TransformFuzzCoverage` (`FUZZ-003`–`FUZZ-011` resolved with colocated regression tests in [`bug_ledger.json`](../../../tests/fuzz/bug_ledger.json)), and blanket-catch retirement ([`PipelineError.qmd`](../transforms_v2/PipelineError.qmd)).

---

## 3. Active Implementation Plan (`Phases S4.3 & S5`)

### Phase S4.3: Cross-Module Command Completeness, Multi-Input `TensorDesign` Lineage, & Metamorphic Uncertainty Laws (`U1–U4`)

* **Co-Implemented With:** [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise-uncertaintystore-retirement--provenance-continuity) and [Entity `Phase 6A` (`WindowedBlockRegistry` & `TransformsV2` Consolidation)](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) *(`BuildTensorDesign` `32 / 32`, `verifyTensorDesignMetamorphicLineage`, and `TensorDesignFuzzCoverage` are already live; see [`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md))*.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/` & `tests/shared/stochastic/`):**
  * Extends existing `registerAllEnrolledCommandLibraries()` with `register_diagnostics_commands()` (`33 / 33` commands across all Tier-2 command modules), adding `secondary_output_key_field` (`"output_draws_key"`) on `CommandContractSpec` plus ancestor-root synthesis for `PropagateUncertaintyParams::root_uncertainties` so dual-output 2D+3D `PropagateUncertainty` runs pass bystander verification. Because `Entity Phase 6A/6B` implements rate collapse, smoothing, IIR filtering, interval erosion/subdivision, condition demeaning, ACF, and estimand reduction (`CollapseTrialTensor`, `SmoothTensorAxis`, `NormalizeTensorAxis`, `ResidualizeTensorByCondition`, `AnalogFilter`, `AdjustDigitalIntervals`, `SubdivideDigitalIntervals`, `Autocorrelation`, `SummarizeTensorEstimand`) as standard `TransformsV2` container transforms, **every new analysis operator enrolls automatically in `TransformFuzzCatalog` with `0` new test lines**, while `TensorDesignFuzzFixtures` auto-discovers `WindowedBlockRegistry` (`EventHistogramTensor`, `AnalogGridTensor`) by `input_container_type`.
  * Owns `MetamorphicUncertaintyVerifier` checking `Laws U1–U4` over synthesized multi-hop `"TensorDesign" -> TransformsV2` subgraphs (including pipelines whose intermediate `OpNode`s produce variable-cardinality draws $N^{(k)} \neq N$ before terminating in `CollapseTrialTensor` `[T_bins, 1]` or `SummarizeTensorEstimand` `[1, P]`).
* **Non-Goals / Forbidden Knowledge:** Zero test enums or fuzz rules added to `src/TensorDesign/` or `src/Diagnostics/` (Mandatory Stop-Rule #1).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*` | `Tier 0–3` | `None` | `None` | **Zero** production rebuild |
| `test_entity_state_machine` | `Test` | **MODIFY:** `oracle_v2/CommandFuzzCatalog.hpp` (`secondary_output_key_field`; add `register_diagnostics_commands()` inside `registerAllEnrolledCommandLibraries()`), `tests/shared/stochastic/TensorDesignFuzzFixtures.cpp` (`WindowedBlockRegistry` `block_reduction` synthesis once `Entity Phase 6A.1c` lands)<br>**NEW:** `oracle_v2/MetamorphicUncertaintyVerifier.hpp` | `+ WhiskerToolbox::Diagnostics` (`TensorDesign` already linked) | Single leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: tests/Entity/oracle_v2/CommandFuzzCatalog.hpp
// Enrolls PropagateUncertainty (`33 / 33` total commands across Commands + TensorDesign + Diagnostics)
// via ContractScopeKind::DerivedOutput, adding optional secondary_output_key_field ("output_draws_key")
// so dual 2D+3D outputs and empty-output_key / populated-output_draws_key runs pass bystander checks.
namespace Neuralyzer::Entity::OracleV2 {
struct CommandContractSpec {
    // ... existing fields ...
    /// Optional secondary derived output container key field (e.g. "output_draws_key" on PropagateUncertainty).
    std::string secondary_output_key_field{};
};

/// Existing helper extended to also invoke register_diagnostics_commands() alongside
/// register_core_commands() and register_tensordesign_commands() (`33 / 33` enrolled commands).
void registerAllEnrolledCommandLibraries();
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
  * *Selected:* Register all Tier-2 command libraries explicitly in `registerAllEnrolledCommandLibraries()` inside `tests/Entity/oracle_v2/` and verify `Laws U1–U4` over synthesized `ScratchPipelineSynthesizer` + `TensorDesign` subgraphs.
  * *Rejected:* Auto-registering `Diagnostics` and `TensorDesign` commands inside `src/Commands/register_core_commands.cpp` (would invert the Tier-2 DAG by making `Commands` link `TensorDesign` and `Diagnostics`).
* **Exit Gates:**
  - [ ] **`Step S4.3a` (`33 / 33` Cross-Module Command Completeness & `"PropagateUncertainty"` `OpNode` Staleness Gate):** `CommandRegistry` completeness gate (`enrolled.size() == reg.availableCommands().size() == 33`) fails automatically if any command in `Commands`, `TensorDesign`, or `Diagnostics` lacks a `CommandFuzzCatalog` entry; `RegistryCommandFuzzer` exercises `PropagateUncertainty` (dual `output_key` + `output_draws_key` and ancestor `root_uncertainties`) interleaved with `BuildTensorDesign`, `RenameData`, `DeleteData`, and `Undo`, verifying `"PropagateUncertainty"` `OpNode` commitment and `EntityRegistry::findConsumerOps` staleness exclusion when `target` advances to a newer `edit_version`. *(Once `Entity Phase 6A.1c–d` lands `WindowedBlockRegistry`, `TensorDesignFuzzFixtures` auto-synthesizes `EventHistogramTensor` / `AnalogGridTensor` `block_reduction` columns under `verifyTensorDesignMetamorphicLineage`.)*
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
| **Done** | **Phases S1–S3 (`27 / 27` core gate)** | Entity Track A `Phases 0–3`, Track B `Phase 4` + `Steps 5.1–5.3` (`ProvenanceDag` `OpNode` arena, batched `TransformsV2`, `CloneData` + `CopyByEntityIds`), & [Command Observer `Phases C1–C4`](../Commands/core_types.qmd#icommandobserver-commandobserverhub-commandrecorder--commanddispatcher) | Archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) | `27 / 27` core commands (`10` undoable) live; **1 sidecar entry per new `ICommand`** |
| **Done** | **Phase S4** (`31 / 31` green) | Entity `Steps 5.4a–5.4e` (container mutation receipts & `owning*Span()`), [Widget Command Routing `Phases W1–W3`](../Commands/widget_command_routing_roadmap.md), [Diagnostics `Level 1` Core (`CompiledShadowDag`)](../architecture/uncertainty_and_diagnostics_roadmap.md), & `FUZZ-003`–`FUZZ-008` fixes | Bugfixes only (`0` test hooks in `src/`) | **$0$ lines per new `TransformsV2` algorithm** |
| **Done** | **Phase S4.4 & `TensorDesign` v2** | Exception-free `std::expected<T, PipelineError>` orchestration ([`PipelineError.qmd`](../transforms_v2/PipelineError.qmd)) + `BuildTensorDesign` (`32 / 32`), `verifyTensorDesignMetamorphicLineage`, & Stage-1 `TensorDesignFuzzCoverage` ([`tensor_design_v2_refactor_completed.md`](../TensorDesign/tensor_design_v2_refactor_completed.md)) | **`Tier 2` only** (`0` Tier-0/1 edits, `0` test hooks in `src/`) | `32 / 32` commands (`14` undoable) + multi-input cell lineage live |
| **Wave 2.5**<br>*(Next)* | **Phase S4.3** (`PropagateUncertainty` `33 / 33` + `Laws U1–U4`) | **Co-Impl with:** [Diagnostics Level-1 Hardening (`Steps 1.6–1.7`)](../architecture/uncertainty_and_diagnostics_roadmap.md#step-16-specification-level-1-propagation-guardrails-shared-step-1-noise-uncertaintystore-retirement--provenance-continuity) + [Entity `Phase 6A`](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) (`AxisScale`, `WindowedBlockRegistry` `EventHistogramTensor` / `AnalogGridTensor`, `TransformsV2` rate/filter/estimand algorithms) | **None** (`0` `src/` edits in `S4.3`) | **`0` test lines** for all `Phase 6A` / `Step 1.7` `TransformsV2` algorithms |
| **Wave 3** | **Phase S5** *(Ready)* | **Parallel with:** [Widget Command Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md) + [Propagated Uncertainty & Diagnostics `Levels 2–5`](../architecture/uncertainty_and_diagnostics_roadmap.md#pre-level-2-prerequisite-gate-entity-phase-6a-tensordesign-v2--unified-12-tutorial-dag-recipe-map) + [Entity `Phase 6B`](entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) | **None** (`0` `src/` edits) | ~120 lines `FUZZ_TEST` adapter |

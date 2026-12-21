# `ShadowOracle` v2 — Active Roadmap (`Phases S3–S5`)

> **Status:** Phases `S1` & `S2` (`Steps S1.1–S1.3, S2.1–S2.2`) and Phase `S3` **`Steps S3a`–`S3c`** (`Cohorts 1 + 2 + 3`: `18 / 21` commands, `8 / 18` undoable + `SchemaParamSynthesizer` + `ScratchArtifactPool` + `RegistryCommandFuzzer`) are **complete and live in `tests/Entity/oracle_v2/`** (`Phases S1–S2` archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md)).  
> **Active Next Step (`🟢 Wave 1 Ready Today`):** **Phase S3 `Step S3d` (`Cohort 4`: `21 / 21` = 100% completeness gate + `CommandContractGuard`)** — runs **in parallel** with [Entity Track B `Phase 4` & `Steps 6.1a/6.2a`](entity_lineage_v2_roadmap.md#phase-4-compact-soa-lineage-shortcuts--temporal-couplingstencil-primitives--wave-1--ready-immediately-in-parallel) and [Diagnostics `Phase D1`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1).  
> **Related Docs:** [Entity Invariant Checker & `ShadowOracle` Reference (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [Entity & Lineage System v2 Roadmap](entity_lineage_v2_roadmap.md) · [Diagnostics & Uncertainty Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [C++26 Static Reflection Opportunities (`../architecture/cpp26_reflection_opportunities.qmd`)](../architecture/cpp26_reflection_opportunities.qmd)

---

## 1. Active Contract & Law Reference (Cheat-Sheet)

`ShadowOracle` v2 verifies arbitrary sequences of `DataObject` methods, `ICommand`s, and `TransformsV2` pipelines in **$O(1)$ harness code** by capturing pre/post `IdentitySnapshot`s (`captureIdentitySnapshotInto`), checking `validateEntityInvariants(dm)` and monotonic `TombstoneLedger` non-resurrection, and verifying one of **seven declarative `IdentityContract` buckets**:

| Bucket (`IdentityContract`) | Allowed Transitions & Invariants Checked Automatically |
| :--- | :--- |
| **`0: IdentityInvariant`** | Queries, CoW views, exporters, `RenameData`, `RenameTimeFrame`: identical `container_id`, ordered elements, `1`-based `container_version`, `merkle_hash`, groups, and live IDs (allowing only `old_key -> new_key` alias change on `Rename`). |
| **`1: InPlaceValueMutation`** | Mutable handles, Mode 2 1:1 in-place revisions (`A -> A`): bystander containers unchanged; `A` keeps identical `container_id` and ordered element `EntityId`s (`0` minted, `0` tombstoned, 100% group retention) with `container_version` incremented when mutated. |
| **`2: PureMint`** | `addAtTime`, `addEvent`, `LoadData`, `SynthesizeData`, `Copy`, `CloneData`: bystanders/sources untouched; `B_before ⊆ B_after`; minted IDs disjoint from `ledger.ever_seen_ids` and `isAlive == true`. |
| **`3: MonotonicTombstone`** | `clearByEntityIds`, `clearAtTime`, `removeEvent`, `clear`, `DeleteData`: bystanders untouched; `A_after ⊆ A_before` (`0` minted); vanished IDs satisfy `isAlive == false` and enter `ledger.ever_tombstoned_ids`. |
| **`4: PartitionTransfer`** | `moveByEntityIds(A -> B)`, `MoveByTimeRange(A -> B)`: exact set conservation `(A_after ∪ B_after) == (A_before ∪ B_before)` and `A_after ∩ B_after == ∅`; `0` minted/tombstoned; moved IDs rebind `owner == B` and keep all group memberships. |
| **`5: CoalesceOrBranch`** | Interval coalescing, `setEventAtTime(t, false)` split: vanished IDs tombstoned (`isAlive == false`); new IDs disjoint from `ledger.ever_seen_ids`. |
| **`6: DerivedTransformMapping`** | Out-of-place `TransformsV2` & `TensorDesignBuilder`: all upstream inputs `{X_1..X_k}` 100% untouched; output `Y` mints fresh IDs and passes Metamorphic Lineage Laws `M1` & `M2`. |

### Five Algebraic & Metamorphic Laws

* **Law A1 (`ICommand` `execute()` + `undo()` Round-Trip):** When `supports_undo == true`, `execute()` satisfies `CommandInfo::identity_contract` (`S_0 -> S_1`) and `undo()` (`S_1 -> S_2`) restores container/clock keys, element bijections, and `validateEntityInvariants(dm)` without resurrecting minted `S_1` IDs on subsequent mints.
* **Law A2 (`Rename` & Alias Commutativity):** Executing `EntityRegistry::renameContainer` / `RenameData` / `RenameTimeFrame` before vs. after a pipeline, lazy `TensorDesign` (`LazyColumnTensorStorage`) build, or group assignment yields identical `resolveToRoot` `EntityId` sets, identical lazy-column materialization and invalidation behavior, identical group memberships and `merkle_hash`, chronological key history, collision rejection, and unbroken `VersionedEntityId`-bound DAG replay.
* **Law A3 (Frozen Copy-on-Write View Isolation — ✅ Live):** Pinned CoW views and 2-level views-of-views remain bit-for-bit immutable (`std::bit_cast<uint32_t>(float)`, timestamps, `EntityId`s) across arbitrary mutations on owning source containers.
* **Law M1 (Non-Ancestor Counterfactual Invariance — Phase S4):** Perturbing or deleting input elements in $X' \setminus \text{resolveToRoot}(Y, y_j)$ (outside `resolveInfluenceWindow`) leaves $y_j$ unchanged under $Y' = P(X')$ (catches any missed causal/window dependency).
* **Law M2 (Localized Ancestor Sensitivity — Phase S4):** Perturbing a single claimed ancestor $r \in \text{resolveToRoot}(Y, y_j)$ never alters any output $y_k$ whose claimed root set excludes $r$ (catches 1-bit shifts in `BitmaskSurvivor1To1`).

> **C++26 Static Reflection Migration Path:** `method_tables/`, open `FieldAnnotations` (`ParameterSchema.hpp`), and the test-side `CommandFuzzCatalog` sidecar (`tests/Entity/oracle_v2/CommandFuzzCatalog.hpp`) sit behind clean decoupled boundaries (`0` test-oracle or fuzzer enums inside `src/ParameterSchema` or `src/Commands`), matching C++26 P2996 + P3394 open struct annotations (`[[= Tag{}]]`); see [C++26 Static Reflection Opportunities](../architecture/cpp26_reflection_opportunities.qmd).

---

## 2. Completed Phases Summary (`Phases S1–S2` — Archived)

Detailed verification receipts are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) and documented in [EntityInvariantChecker.qmd](../DataManager/Entity/EntityInvariantChecker.qmd):

- [x] **Step S1.1 (`IdentitySnapshot`, `SnapshotDiff`, & `TombstoneLedger`)** — Zero-side-effect workspace identity snapshots and $O(1)$ bitflag non-resurrection ledger.
- [x] **Step S1.2 (Universal Bucket `0–6` Transition Verifiers)** — `verifyContractTransition` & `verifyLiveContractTransition` catching duplicate mints, leaked owners, and bystander mutations.
- [x] **Step S1.3 (Parity Validation & `[!shouldfail]` Regression Consolidation)** — Caught all v1 bug classes (`Bugs A–G`) in `KnownBugsRegression.test.cpp`; retired 1,370-line `ShadowOracle` v1.
- [x] **Step S2.1 (Modular `method_tables/` & `tests/shared/stochastic/` Builders)** — 77 C++ `DataObject` operations across 7 container families (`52,000` ASan ops in `~1.05 s`).
- [x] **Step S2.2 (`Law A3` Frozen CoW View Pool & Multi-Clock `TimeEntity` Tracker)** — `20,000+` bit-exact CoW view isolation checks (including `RowType::EntityId` `ten_eid`) + multi-clock `TimeEntity` audits within `< 1.5 s`.

---

## 3. Active Implementation Plan (`Phases S3–S5`)

### Phase S3: Test-Side `CommandFuzzCatalog` Sidecar, Injected `SchemaParamSynthesizer` Bindings, & Iterative 4-Cohort `ICommand` Auto-Fuzzing (`🟢 Wave 1 — Ready Now`)
* **Behavioral Risk:** 🟢 **Low** (zero test-fuzzer or contract footprint in `src/ParameterSchema/` or `src/Commands/`; open `FieldAnnotations` + intrinsic `FieldTypes` in `ParameterSchema` and `TransformSensitivityRegistry` in `Diagnostics`).
* **Parallel Co-Execution:** Unblocked today by completed Entity Track A. Executes **in parallel** with [Entity Track B `Phase 4` (`Steps 4.1–4.2`)](entity_lineage_v2_roadmap.md#phase-4-compact-soa-lineage-shortcuts--temporal-couplingstencil-primitives--wave-1--ready-immediately-in-parallel) and [Diagnostics `Phase D1` (`Steps D1.1–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1), while `Diagnostics::ParameterPerturbation` + `TransformSensitivityRegistry` feed Gotcha 9 Sobol knob sampling (`Diagnostics Step D3.2`).

#### Core Design for Decoupled Sidecar Enrollment & Variable/Polymorphic Commands

There are **21 registered `ICommand`s** across the codebase (`18` in `src/Commands/register_core_commands.cpp`, `1` in `src/DataSynthesizer/register_datasynthesizer_commands.cpp`, and `2` in `src/TransformsV2/register_transformsv2_commands.cpp`). To keep production libraries completely free of test-harness vocabulary (`ScratchFilePath`, `CommandContractSpec`, `IdentityContract`):

1. **Test-Owned Sidecar Catalog With a Monotonic Ratchet (`CommandFuzzCatalog` in `tests/Entity/oracle_v2/CommandFuzzCatalog.hpp`):**
   - `CommandFuzzCatalog` maps each enrolled command name (and `DataManager`-coupled generator name) to its `CommandContractSpec` and `FuzzFieldBindingMap`, injected into `SchemaParamSynthesizer` and `RegistryCommandFuzzer` at the point of use.
   - `validateEnrolledCommandSpecs` verifies every sidecar field reference against the live `CommandInfo::parameter_schema` in `CommandRegistry`, while a monotonic ratchet assertion (`enrolled_commands.size() >= K`: `6 -> 15 -> 18 -> 21`) flips to a **100% `CommandRegistry` Completeness Gate** in `Step S3d`.
2. **Pre-Execution `(params_json, S_before) -> ResolvedCommandContract` Resolution:**
   - The ~15 single-mode commands use a fixed declarative `IdentityContract`.
   - State-dependent commands (`RunTransformsV2Pipeline`, `RunTransformsV2PipelineAtTime`, `AddInterval` with `create_if_missing`, `UpsampleTimeFrame` with `overwrite`, `LoadData`, `SynthesizeData`) provide an optional lightweight pre-execution resolver inspecting `(params_json, S_before)` **before** `execute()` to select the exact strict contract:
     - *`RunTransformsV2Pipeline` (`storePipelineOutputReplace`):* **`Bucket 6: DerivedTransformMapping`** when `output_key` is absent from `S_before`; **Mode 3 `WholesaleReplacement`** (old `ContainerEntity` + old owned elements tombstoned, fresh IDs minted, `input_key` untouched when `!= output_key`) when `output_key` already exists with matching `DM_DataType`.
     - *`RunTransformsV2PipelineAtTime` (`storePipelineOutputMerged`):* **`Bucket 6: DerivedTransformMapping`** when `output_key` is new; **`Bucket 5: CoalesceOrBranch`** when `output_key` exists and `mergeOverwriteTo` replaces/tombstones only elements at frame `time` while preserving all elements at frames `t' != time`.
3. **Universal Failure-Atomicity Law (`!result.success ==> Bucket 0: IdentityInvariant`):**
   - Whenever *any* command returns `CommandResult::success == false` (e.g., key collision on `RenameData`, cross-clock `MoveByEntityIds` with `convert_clock == false`, or type-mismatched existing `output_key` on `RunTransformsV2Pipeline`), the oracle asserts **`Bucket 0: IdentityInvariant` (`S_after == S_before`)** — proving failed executions never leak `EntityRegistry` slots or half-applied mutations.
4. **Compositional Verification for Meta-Commands (`ForEachKey`):**
   - `ForEachKey` can wrap arbitrary sub-commands and is tagged `CompositeMetaCommand`: each expanded inner `CommandDescriptor` (after `${variable}` substitution) is verified against *its own* resolved contract as `SequenceExecution` dispatches it (`S_i -> S_{i+1}`), while the outer `ForEachKey` call verifies `TombstoneLedger` monotonicity, `validateEntityInvariants(dm)`, and full `Law A1` `undo()` when sub-commands are undoable.
5. **Decoupling Inner Pipeline Math (`Phase S3`) From Lineage Counterfactuals (`Phase S4`):**
   - Because `executePipeline(input_variant, pipeline)` runs on an unbound temporary `DataTypeVariant`, `EntityRegistry` is touched only at `storePipelineOutputReplace` / `storePipelineOutputMerged`. `Step S3d` synthesizes genuinely varied 1–3 step type-chained scratch pipeline JSONs via `TypeChainResolver` + `SchemaParamSynthesizer` to verify container/element identity across all target regimes, while `Phase S4` adds counterfactual ancestor checks (`Laws M1/M2`).

| Sub-Step | Infrastructure Added | Commands Enrolled (Cumulative) | Undoable (`Law A1`) |
| :--- | :--- | :--- | :---: |
| **`Step S3a`** *(Cohort 1 — ✅ Done)* | Open `FieldAnnotations` + intrinsic `FieldTypes`, `CommandFuzzCatalog` sidecar, `SchemaParamSynthesizer` (`tests/shared/stochastic/`), `Diagnostics::ParameterPerturbation` & `TransformSensitivityRegistry`, `RegistryCommandFuzzer` | `RenameData`, `RenameTimeFrame`, `SetTimeFrame`, `DeleteData`, `MoveByEntityIds`, `DeleteByEntityIds` (**6 / 21**) | **6 / 6** |
| **`Step S3b`** *(Cohort 2 — ✅ Done)* | `FrameIndex` (`start_frame <= end_frame` & `${current_frame}` / `${mark_frame}`), `TimeController`, pre-execution `(params, S_before)` resolver for `create_if_missing` / `overwrite`, `SingleClock` `InPlaceValueMutation` | + `MoveByTimeRange`, `CopyByTimeRange`, `AddInterval`, `SetEventAtTime`, `FlipEventAtTime`, `ClearLineDataAtTime`, `ChangeImageSize`, `UpsampleTimeFrame`, `AdvanceFrame` (**15 / 21**) | + `MoveByTimeRange` (**7 / 15**) |
| **`Step S3c`** *(Cohort 3 — ✅ Done)* | Ephemeral `/tmp` `ScratchFilePath` pool (`SaveData -> LoadData` pairing) & dynamic `GeneratorRegistry` sub-schema lookup | + `SynthesizeData`, `SaveData`, `LoadData` (**18 / 21**) | + `LoadData` (**8 / 18**) |
| **`Step S3d`** *(Cohort 4)* | `TypeChainResolver` 1–3 step scratch pipeline synthesizer, compositional `ForEachKey` checking, **100% Completeness Gate**, & debug `CommandContractGuard` | + `ForEachKey`, `RunTransformsV2Pipeline`, `RunTransformsV2PipelineAtTime` (**21 / 21 = 100%**) | + `ForEachKey` (when inner undoable) |

---

#### Step S3a — Open `FieldAnnotations`, Sidecar `CommandFuzzCatalog`, `SchemaParamSynthesizer`, & Cohort 1 (`6` Identity Commands) (`✅ Done`)
* **Completed & Verified:**
  1. Kept `ParameterSchema.hpp` completely free of fuzzer/contract enums by adding an open type-indexed `FieldAnnotations` bag (`src/ParameterSchema/ParameterSchema.hpp`) and intrinsic domain quantities (`SampleRateHz`, `PositiveDouble`, `PositiveFloat`, `ChannelIndex`, `RandomSeed`) in `src/ParameterSchema/FieldTypes.hpp`, while placing `IdentityContract` and `CommandFuzzCatalog` (`CommandContractSpec` + `FuzzFieldBindingMap`) strictly inside `tests/Entity/oracle_v2/`.
  2. Initialized the Qt-free `Diagnostics` library (`src/Diagnostics/Sampling/SobolSequence.hpp/.cpp` + `ParameterPerturbation.hpp/.cpp` with intrinsic `FieldTypes` role recognition, log-scale positive hyperparameter geometry, and `TransformSensitivityRegistry` coupled physics overrides, tested by `tests/Diagnostics/ParameterPerturbation.test.cpp`) for Gotcha 9 sensitivity sweeps, alongside workspace-aware `SchemaParamSynthesizer` (`tests/shared/stochastic/SchemaParamSynthesizer.hpp/.cpp`) and `RegistryCommandFuzzer` (`tests/Entity/oracle_v2/RegistryCommandFuzzer.hpp/.cpp`), enrolling all 6 Cohort 1 commands (`enrolled >= 6`).
  3. Caught and fixed a Mode 2 `InPlaceRevision` pointer-swap observer notification & subscription migration bug in `DataManager::_reviseHostedContainerInPlace` and `TensorColumnBuilders::buildInvalidationWiringFnForEntities`; 1,000-seed ASan `RegistryCommandFuzzer`, `Law A2` lazy `TensorDesign` rename immunity, and `test_diagnostics` Sobol/perturbation checks all pass.

#### Step S3b — Cohort 2 Enrollment: Frame-Range, Interval Coalesce/Split, TimeFrame, & Navigation Commands (`15 / 21`) (`✅ Done`)
* **Completed & Verified:**
  1. Extended `SchemaParamSynthesizer` (`tests/shared/stochastic/SchemaParamSynthesizer.hpp/.cpp`) and `RegistryCommandFuzzer` (`tests/Entity/oracle_v2/RegistryCommandFuzzer.cpp`) with ordered `FrameIndex` range synthesis (`start_frame <= end_frame`), `${current_frame}` / `${mark_frame}` template-variable emission + `commands::substituteVariables` integration, live `TimeController` state, conditional `create_if_missing` / `overwrite` key targeting, paired optional field matching, and checkpointed undo stack handling across mixed undoable/non-undoable streams.
  2. Extended `IdentityContractVerifier` (`tests/Entity/oracle_v2/IdentityContractVerifier.cpp`) with `SingleClock` support under `Bucket 1: InPlaceValueMutation` (`UpsampleTimeFrame` with `overwrite = true`) and `TombstoneLedger` non-resurrection checks on newly minted `TimeFrameEntity` clocks under `Bucket 2: PureMint`.
  3. Annotated and enrolled all 9 Cohort 2 commands (`MoveByTimeRange`, `CopyByTimeRange`, `AddInterval`, `SetEventAtTime`, `FlipEventAtTime`, `ClearLineDataAtTime`, `ChangeImageSize`, `UpsampleTimeFrame`, `AdvanceFrame`) in `src/Commands/CommandUIHints.hpp` and `src/Commands/register_core_commands.cpp` (`enrolled >= 15`, `7 / 15` undoable).
  4. Caught and fixed self-copy reallocation in `RaggedTimeSeries::copyByEntityIds`, unset `ImageSize` handling in `LineData` / `MaskData::changeImageSize`, 64-bit upsampling overflow bounds in `createUpsampledTimeFrame`, `AddInterval` wrong-type overwrite & renamed-`"time"` failure-atomicity bugs, `SetEventAtTime` / `FlipEventAtTime` `IntervalLayout::Overlapping` assertion aborts, and `MoveByTimeRange` colliding-timestamp `undo()` tracking; all 15 enrolled commands pass 1,000-seed ASan mixed-stream fuzzing.

#### Step S3c — Cohort 3 Enrollment: Generator Synthesis & Scratch Persistence Round-Trips (`18 / 21`) (`✅ Done`)
* **Completed & Verified:**
  1. Extended `CommandFuzzCatalog` (`tests/Entity/oracle_v2/CommandFuzzCatalog.hpp/.cpp`) and `FuzzFieldRole` (`tests/shared/stochastic/SchemaParamSynthesizer.hpp`) with Cohort 3 test-side bindings (`GeneratorName`, `FormatIdentifier`, `DataTypeIdentifier`, `DynamicSubParams`, `undo_contract_if_primary_missing` / `exists`, `dynamic_data_type_field`, `companion_time_key_field` / `mode_field`) with zero fuzzer coupling in `src/`.
  2. Added RAII `/tmp` `ScratchArtifactPool` (`tests/shared/stochastic/ScratchArtifactPool.hpp/.cpp`) pairing `SaveData` CSV outputs across all 7 container families (plus baseline `PointData` CSV and binary `TimeFrame` fixtures) with compatible `LoadData` format options and unconditional destructor cleanup (`0` `/tmp` leaks).
  3. Extended `SchemaParamSynthesizer` and `RegistryCommandFuzzer` with multi-hop topological dependency ordering, dynamic `GeneratorRegistry` sub-schema lookup across all 20 registered generators (including `rfl::TaggedUnion` `MovingPoint` motion models and sidecar-bound `InhomogeneousPoissonEvents`), and `IdentityContractVerifier` companion-clock transition checks, enrolling `SaveData`, `LoadData`, and `SynthesizeData` (`enrolled >= 18`, `8 / 18` undoable).
  4. Hardened `SaveData` (empty-field failure atomicity), `LoadData` (pre-mutation `hasTime()` check, `ContainerEntity`-addressed `undo()` surviving `RenameData`, and full Mode 3 `WholesaleReplacement` container/`TimeFrame` restoration under `Law A1`), and `SynthesizeData` (pre-generation clock collision checks, max-frame `TimeFrame` sizing for discrete series, and 0-sample clock creation); all 18 enrolled commands pass 1,000-seed ASan mixed-stream fuzzing (`3.90 s`) with zero `/tmp` leaks.

#### Step S3d — Cohort 4 Enrollment (`ForEachKey`, `RunTransformsV2Pipeline*`), 100% Completeness Gate, & Injected `ICommandInterceptor` Guard (`21 / 21`)
* **Work:**
  1. Add a `TypeChainResolver`-backed 1–3 step scratch pipeline JSON generator (sampling type-compatible steps from `ElementRegistry` / `ContainerRegistry` matched to `dm.getType(input_key)` and sampling `output_key` across fresh, existing same-type `!= input_key`, `output_key == input_key`, and wrong-type failure-atomicity regimes) to enroll `RunTransformsV2Pipeline` and `RunTransformsV2PipelineAtTime` in `CommandFuzzCatalog`.
  2. Enroll `ForEachKey` via compositional inner-dispatch verification (`CompositeMetaCommand`).
  3. Flip the ratchet to the **100% `CommandRegistry` Completeness Gate** (`every registered command in CommandRegistry has an entry in CommandFuzzCatalog`) and add an optional dependency-injected `ICommandInterceptor` hook around `commands::executeSingleCommand()` (`SequenceExecution.cpp`) so debug test suites can inject `CommandContractGuard` without `src/Commands/` depending on `IdentitySnapshot` or `CommandFuzzCatalog`.
* **Exit Gate:** 21/21 (`100%`) registered commands auto-fuzz cleanly; adding any unannotated `ICommand` to `CommandRegistry` fails the completeness gate immediately; all existing `Commands` tests pass with `CommandContractGuard` enabled.

---

### Phase S4: Registry-Driven `TransformsV2` Auto-Fuzzer & Metamorphic Counterfactual Lineage Oracle (`Wave 2`)
* **Behavioral Risk:** 🟢 **Low** (additive metadata field on `TransformMetadata` / `ContainerTransformMetadata`; zero changes to transform math functions).
* **Parallel Co-Execution:** Unlocks as soon as [Entity `Steps 5.1–5.2`](entity_lineage_v2_roadmap.md#phase-5-multi-input--multi-output-provenance-dag-arena-batched-transformsv2-wiring--exporters--wave-2--synchronizes-after-step-s31--phase-4) land, running **in parallel** with `Entity Step 5.3` and [Diagnostics `Phase D2` (`Steps D2.1–D2.4`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo).

#### Step S4.1 — Auto-Discover & Fuzz All `ElementRegistry` and `ContainerRegistry` Transforms (`Bucket 6` & `Bucket 1` Mode 2 In-Place)
* **Work:** Add `IdentityContract` (defaulting automatically to `DerivedTransformMapping` out-of-place, and `InPlaceValueMutation` / `MonotonicTombstone` for Mode 2 in-place revisions) to `TransformMetadata` and `ContainerTransformMetadata`. Use `SchemaParamSynthesizer` to build and execute random 1-to-4 step `TransformPipeline`s across all deterministic registered transforms.
* **Exit Gate:** All deterministic `TransformsV2` algorithms execute cleanly under random schema-valid parameters and pass `Bucket 6` / `Bucket 1` contracts + `validateEntityInvariants(dm)`.

#### Step S4.2 — Implement Metamorphic Counterfactual Lineage Checker (`Law M1` & `Law M2`)
* **Work:** After executing each synthesized multi-step pipeline $Y = P(X)$ (including pipelines with element drops, reductions, and windowed filters), sample output elements $y_j$, resolve claimed root ancestors `resolveToRoot(Y, y_j)` / `resolveInfluenceWindow(Y, [t_j, t_j])`, and run counterfactual perturbed replays $P(X')$ and $P(X'')$ verifying `Law M1` (Non-Ancestor Invariance) and `Law M2` (Localized Ancestor Sensitivity).
* **Exit Gate:** Deliberately injecting a 1-bit shift in `BitmaskSurvivor1To1` or shrinking a `WindowStencil` radius by 1 sample is immediately caught by `Law M2` / `Law M1` without any transform-specific oracle code.

---

### Phase S5: Coverage-Guided Google `FuzzTest` Integration, Trace Shrinking, & $N = 200{,}000$ Big-O Gate (`Wave 3`)
* **Behavioral Risk:** 🟢 **Low** (fuzz & benchmark targets under `tests/fuzz/` and `tests/Entity/`).
* **Parallel Co-Execution:** Runs **in parallel** with [Diagnostics `Phase D3` (`ShadowDagEvaluator` & Ensemble Clients `Steps D3.1–D3.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d3-wave-3---unlocks-once-entity-steps-5152-land-parallel-shadowdagevaluator-gotcha-9-pipeline-fuzzing-propagated-error--upstream-surrogates) once Entity `Steps 5.1–5.2` complete.

#### Step S5.1 — Coverage-Guided `FUZZ_TEST` Target With Automatic Counterexample Shrinking
* **Work:** Wrap the `ShadowOracle` v2 action-stream interpreter in a structured Google `FuzzTest` target (`tests/fuzz/integration/fuzz_shadow_oracle_v2.cpp`) accepting `std::vector<FuzzActionDescriptor>` so multi-step failures automatically shrink to minimal 2–4 step C++ reproducers.
* **Exit Gate:** Runs cleanly in both `ctest` unit mode and continuous coverage-guided fuzzing mode.

#### Step S5.2 — Empirical $O(M)$ Scaling & Memory Budget Gate at $N = 200{,}000$
* **Work:** Construct $N = 200{,}000$ source entities, run random chains of $M \in \{1, 8, 32\}$ steps (mixing 10%-drop `MaskToLine`, windowed filters, `MoveByEntityIds`, `RenameData`, and reductions), and assert:
  - Single-element `resolveToRoot` latency at $N = 200{,}000$ is within $\le 2\times$ of $N = 1{,}000$ ($O(1)$ in $N$).
  - Latency scales linearly in step depth $M$ ($\le O(M)$).
  - Peak lineage arena overhead for a 200k-element 10%-drop step stays `< 64 KB` (vs. `> 15 MB` in v1 `EntityMappedLineage`).

---

## 4. Cross-Roadmap Co-Evolution Matrix (`ShadowOracle` v2 $\leftrightarrow$ Entity & Lineage v2 $\leftrightarrow$ Diagnostics)

| Wave | `ShadowOracle` v2 Phase | Parallel Partner Work Across Entity & Diagnostics | Risk | Net Test-Code Scaling |
| :---: | :--- | :--- | :---: | :--- |
| **Done** | **Phases S1–S2 (Done)** | Entity Track A Phases 0–3 (`EntityRegistry` 12B arena, `LazyEntityIdIndex`, `ContainerIdentity`, CoW `Law A3`) | 🟢 Low | Archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) |
| **Wave 1**<br>*(Now)* | **Phase S3 (`Steps S3a–S3d`)** | **Parallel with:** Entity `Phase 4` (`4.1–4.2`) + Entity `6.1a/6.2a` + [Diagnostics `Phase D1` (`D1.1–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#cross-roadmap-co-execution-matrix-waves-14); `Step S3a` already delivers `SchemaFieldSemantic` (`Step 5.1`) & Sobol sampler (`Step D3.2` Gotcha 9) | 🟢 Low | **$0$ lines per new `ICommand`** (4-cohort ratchet `6 -> 15 -> 18 -> 21/21`) |
| **Wave 2** | **Phase S4** *(after `5.2`)* | **Parallel with:** Entity `Step 5.3` + [Diagnostics `Phase D2` (`D2.1–D2.4`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo) | 🟢 Low | **$0$ lines per new `TransformsV2` algorithm** |
| **Wave 3** | **Phase S5** | **Parallel with:** [Diagnostics `Phase D3` (`ShadowDagEvaluator` `D3.1–D3.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d3-wave-3---unlocks-once-entity-steps-5152-land-parallel-shadowdagevaluator-gotcha-9-pipeline-fuzzing-propagated-error--upstream-surrogates) | 🟢 Low | ~120 lines `FUZZ_TEST` adapter |

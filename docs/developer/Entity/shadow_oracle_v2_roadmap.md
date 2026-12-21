# `ShadowOracle` v2 — Active Roadmap (`Step S3d` & `Phases S4–S5`)

> **Status:** Phases `S1` & `S2` (`Steps S1.1–S1.3, S2.1–S2.2`) and Phase `S3` **`Steps S3a–S3c`** (`Cohorts 1–3`: `18 / 21` commands, `8 / 18` undoable + `CommandFuzzCatalog` sidecar + `SchemaParamSynthesizer` + `ScratchArtifactPool`) are **complete** and archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md).  
> **Active Next Step (`🟢 Wave 1 Ready Today`):** **Phase S3 `Step S3d` (`21 / 21` = 100% completeness gate + `ICommandObserver` dispatch seam & unified `S3a–S3d` `executeSequence` routing)** — runs **in parallel** with [Entity Track B `Phase 4` & `Steps 6.1a/6.2a`](entity_lineage_v2_roadmap.md#phase-4-compact-soa-lineage-shortcuts--temporal-couplingstencil-primitives--wave-1--ready-immediately-in-parallel) and [Diagnostics `Phase D1`](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d1-wave-1---ready-immediately-in-parallel-interrogation-contracts-4-trap-scenarios-headless-tensordata-summaries-closed-form-single-table-audits--early-export-part-1).  
> **Related Docs:** [Entity Invariant Checker & `ShadowOracle` Reference (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd) · [Command Observer & Dispatch Decoupling Roadmap (`../Commands/command_observer_roadmap.md`)](../Commands/command_observer_roadmap.md) · [Entity & Lineage System v2 Roadmap](entity_lineage_v2_roadmap.md) · [Diagnostics & Uncertainty Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Completed Diary (`entity_lineage_v2_completed.md`)](entity_lineage_v2_completed.md)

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

## 2. Completed Phases Summary (`Phases S1–S2` & `Steps S3a–S3c` — Archived)

Detailed verification receipts and architectural rationale are archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md):

- [x] **Steps S1.1–S1.3 (`IdentitySnapshot`, Bucket `0–6` Verifiers, & v1 Retirement)** — Zero-side-effect snapshots, $O(1)$ `TombstoneLedger`, and 17 green `Bugs A–G` regression gates in `KnownBugsRegression.test.cpp`.
- [x] **Steps S2.1–S2.2 (Modular `method_tables/` + `Law A3` CoW View & Multi-Clock `TimeEntity` Fuzzer)** — 77 C++ `DataObject` operations across 7 families (`52,000` ASan ops + `20,000+` CoW checks in `< 1.5 s`).
- [x] **Step S3a (Cohort 1 `6 / 21` Identity Commands + `SchemaParamSynthesizer` + `Diagnostics` Sampling)** — `RenameData`, `RenameTimeFrame`, `SetTimeFrame`, `DeleteData`, `MoveByEntityIds`, `DeleteByEntityIds` (`6 / 6` undoable).
- [x] **Step S3b (Cohort 2 `15 / 21` Frame-Range, Interval, Clock Upsample, & Navigation Commands)** — `${current_frame}` / `${mark_frame}` substitution, `TimeController`, and 6 production storage/command bug fixes (`7 / 15` undoable).
- [x] **Step S3c + Post-S3c Decoupling (Cohort 3 `18 / 21` Generator & Persistence Round-Trips + `CommandFuzzCatalog` Sidecar)** — RAII `/tmp` `ScratchArtifactPool` (`0` leaks), 20-generator `SynthesizeData` synthesis, `ContainerEntity`-addressed `LoadData::undo()` (`8 / 18` undoable), and eviction of all fuzzer/contract enums out of `src/` into `tests/Entity/oracle_v2/CommandFuzzCatalog.hpp`.

---

## 3. Active Implementation Plan (`Step S3d` & `Phases S4–S5`)

### Phase S3 (`Step S3d`): `ICommandObserver` Dispatch Seam, Unified `S3a–S3d` `executeSequence` Routing, `ForEachKey` / `RunTransformsV2Pipeline*` Enrollment, & 100% Completeness Gate (`🟢 Wave 1 — Ready Now`)

> **Production Follow-Up Outside `ShadowOracle`:** The `ICommandObserver` / `CommandObserverHub` seam landed here in `Step S3d` also serves as the dependency-injection foundation for production command consumers (`CommandRecorder`, reactive `CommandLogWidget`, `KeymapCommandBridge`, `TriageSession`, `WorkspaceManager`, and `ActionJournal`). Those non-oracle refactors are tracked separately in [Command Observer & Dispatch Decoupling Roadmap (`../Commands/command_observer_roadmap.md`)](../Commands/command_observer_roadmap.md).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/Core/` & `src/Commands/ForEachKey.cpp`):** Owns a generic, zero-mutation `ICommandObserver` lifecycle interface (`beforeExecute`, `afterExecute`, `beforeUndo`, `afterUndo` carrying `CommandDispatchInfo` with `nesting_depth`), a composite `CommandObserverHub` fan-out adapter, `undoCommand(ICommand &, CommandContext const &)`, and `ForEachKey` delegation through `executeSequence()` / `undoCommand()` at `nesting_depth + 1` (eliminating `ForEachKey.cpp`'s direct `cmd->execute()` + `rfl::Generic` round-trip bypass).
  * **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/`):** Owns `CommandFuzzCatalog` (`21 / 21` = `100%` `CommandRegistry` completeness gate), `ScratchPipelineSynthesizer` (building 1–3 step `TransformsV2` pipeline JSON files in `ScratchArtifactPool`), and `CommandContractGuard` (`final : public commands::ICommandObserver`). Refactors `RegistryCommandFuzzer` (`Steps S3a–S3d`) and `RegistryCommandFuzzer.test.cpp` to dispatch all forward and `undo()` steps through `executeSequence()` / `undoCommand()` with `ctx.observer = &contract_guard` instead of bypassing `SequenceExecution` via hand-rolled `cmd->execute()` loops.
* **Non-Goals / Forbidden Knowledge:**
  * `Commands` (`Tier 2`), `TransformsV2` (`Tier 2`), `Entity` (`Tier 1`), and `ParameterSchema` (`Tier 0`) must **never** include or name `IdentityContract`, `IdentitySnapshot`, `TombstoneLedger`, or `CommandFuzzCatalog` (Mandatory Stop-Rule #1: Test / Production Firewall).
  * Existing production `CommandRecorder`, `CommandLogWidget`, `KeymapCommandBridge`, and GUI widget signatures remain backward-compatible during `Step S3d` and migrate separately per [command_observer_roadmap.md](../Commands/command_observer_roadmap.md).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | `Core/ICommandObserver.hpp` (`CommandDispatchInfo`, `ICommandObserver`, `CommandObserverHub`, `0` `<rfl/...>` includes); `ICommandObserver * observer = nullptr` & `std::uint32_t nesting_depth = 0` on `CommandContext.hpp`; `undoCommand(...)` on `SequenceExecution.hpp` | `None` | `Commands` + command callers (`0` Tier 0/1 impact) |
| `test_entity_state_machine` | `Test` | `oracle_v2/ScratchPipelineSynthesizer.hpp`, `oracle_v2/CommandContractGuard.hpp`; 3 remaining entries in `oracle_v2/CommandFuzzCatalog.cpp`; unified `executeSequence` / `undoCommand` dispatch in `oracle_v2/RegistryCommandFuzzer.cpp` & `.test.cpp` | `+ --whole-archive TransformsV2` + `register_transformsv2_commands` | Single leaf test binary |

* **DAG & Memory Check:** `Commands` stays `Tier 2`; `0` `tests/` vocabulary enters `src/`; `0 B` added to any `DataObject` or `EntitySlot`; `0` heap allocations on the dispatch hot path when `ctx.observer == nullptr`.

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Commands/Core/ICommandObserver.hpp
// Generic pre/post execute & undo lifecycle observer; production Commands knows nothing about ShadowOracle.
namespace commands {
struct CommandContext;
struct CommandResult;
class ICommand;

struct CommandDispatchInfo {
    std::string_view command_name;          ///< Post-substitution command name
    std::string_view effective_params_json; ///< Post-substitution JSON passed to factory / command
    std::size_t sequence_index = 0;         ///< 0-based index within current sequence
    std::uint32_t nesting_depth = 0;        ///< 0 = top-level; >0 = nested sub-sequence (e.g. ForEachKey)
};

class ICommandObserver {
public:
    virtual ~ICommandObserver() = default;

    virtual void beforeExecute(
            CommandDispatchInfo const & /*info*/,
            CommandContext const & /*ctx*/) {}

    virtual void afterExecute(
            CommandDispatchInfo const & /*info*/,
            ICommand const & /*command*/,
            CommandResult const & /*result*/,
            CommandContext const & /*ctx*/) {}

    virtual void beforeUndo(
            CommandDispatchInfo const & /*info*/,
            ICommand const & /*command*/,
            CommandContext const & /*ctx*/) {}

    virtual void afterUndo(
            CommandDispatchInfo const & /*info*/,
            ICommand const & /*command*/,
            CommandResult const & /*result*/,
            CommandContext const & /*ctx*/) {}
};

/// Composite fan-out observer allowing multiple non-owning listeners (e.g. CommandRecorder,
/// CommandLogWidget, CommandContractGuard) to coexist on CommandContext::observer.
class CommandObserverHub final : public ICommandObserver {
public:
    void addObserver(ICommandObserver * observer);
    void removeObserver(ICommandObserver * observer) noexcept;
    [[nodiscard]] bool empty() const noexcept;

    void beforeExecute(CommandDispatchInfo const & info, CommandContext const & ctx) override;
    void afterExecute(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandResult const & result,
            CommandContext const & ctx) override;
    void beforeUndo(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandContext const & ctx) override;
    void afterUndo(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandResult const & result,
            CommandContext const & ctx) override;
};
} // namespace commands

// MODIFY: src/Commands/Core/CommandContext.hpp
namespace commands {
class ICommandObserver;

struct CommandContext {
    // ... existing data_manager, time_controller, runtime_variables, on_progress, recorder ...
    /// Optional non-owning dispatch lifecycle observer (nullptr = zero overhead).
    ICommandObserver * observer = nullptr;
    /// Current sequence nesting depth (0 = top-level; incremented by composite commands like ForEachKey).
    std::uint32_t nesting_depth = 0;
};
} // namespace commands

// MODIFY: src/Commands/Core/SequenceExecution.hpp
namespace commands {
/// Execute command.undo(ctx) inside a CommandGuard scope while notifying ctx.observer
/// (beforeUndo / afterUndo) at ctx.nesting_depth.
CommandResult undoCommand(
        ICommand & command,
        CommandContext const & ctx,
        std::size_t sequence_index = 0);
} // namespace commands

// NEW: tests/Entity/oracle_v2/ScratchPipelineSynthesizer.hpp
namespace Neuralyzer::Entity::OracleV2 {
/// Synthesizes 1-to-3 step type-compatible TransformsV2 pipeline JSON files in ScratchArtifactPool
/// via TypeChainResolver + ElementRegistry/ContainerRegistry schemas for RunTransformsV2Pipeline*.
[[nodiscard]] std::string synthesizeScratchPipelineJsonFile(
        DM_DataType input_data_type,
        DataManager & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial);
} // namespace Neuralyzer::Entity::OracleV2

// NEW: tests/Entity/oracle_v2/CommandContractGuard.hpp
namespace Neuralyzer::Entity::OracleV2 {
/// Test-owned ICommandObserver verifying pre/post IdentitySnapshot contracts, failure atomicity
/// (!result.success ==> IdentityInvariant), Law A1 undo() transitions, and nested ForEachKey leaf steps.
/// Attachable in 2 lines (`ctx.observer = &guard`) to RegistryCommandFuzzer or any existing command test.
class CommandContractGuard final : public commands::ICommandObserver {
public:
    explicit CommandContractGuard(
            TombstoneLedger & ledger,
            CommandFuzzCatalog const & catalog = defaultCommandFuzzCatalog());

    void beforeExecute(
            commands::CommandDispatchInfo const & info,
            commands::CommandContext const & ctx) override;
    void afterExecute(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;
    void beforeUndo(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandContext const & ctx) override;
    void afterUndo(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

    [[nodiscard]] bool ok() const noexcept;
    [[nodiscard]] std::vector<std::string> const & violations() const noexcept;
};
} // namespace Neuralyzer::Entity::OracleV2
```

#### 4. Alternatives Considered & Exit Gate
* **Alternatives Considered:**
  * *Selected:* Generic `ICommandObserver` + `CommandObserverHub` + `undoCommand()` on `Commands` (`Tier 2`) paired with `ForEachKey` delegating to `executeSequence()` / `undoCommand()` (`nesting_depth + 1`) and `RegistryCommandFuzzer` (`S3a–S3d`) dispatching through `executeSequence()` / `undoCommand()`. Unifies all 4 hand-rolled snapshot-verify loops in `RegistryCommandFuzzer` onto one `CommandContractGuard`, places `SequenceExecution` itself under 1,000-seed fuzzing, makes `CommandContractGuard` attachable to any pipeline/UI test in 2 lines, and lays the exact seam needed by [command_observer_roadmap.md](../Commands/command_observer_roadmap.md).
  * *Rejected:* (a) Leaving `S3a–S3c` calling `cmd->execute()` directly while only using a hook for `ForEachKey` (duplicates snapshot-verify logic in 4 places and leaves `SequenceExecution` unfuzzed); (b) execute-only `ICommandInterceptor` without `undo` hooks or `nesting_depth` (cannot verify `Law A1` `undo()` or distinguish top-level `ForEachKey` recording from leaf verification); (c) compiling `#ifndef NDEBUG` `IdentitySnapshot` checks inside `SequenceExecution.cpp` (violates Mandatory Stop-Rule #1).
* **Exit Gate (`Step S3d`):**
  1. `ForEachKey` routes inner sub-commands and reverse `undo()` through `executeSequence()` / `undoCommand()` at `ctx.nesting_depth + 1` (preserving top-level-only `CommandRecorder` behavior at `nesting_depth == 0`).
  2. `RegistryCommandFuzzer` (`Steps S3a–S3d`) and deterministic suites in `RegistryCommandFuzzer.test.cpp` dispatch via `executeSequence()` / `undoCommand()` with `CommandContractGuard` attached on `CommandContext::observer`.
  3. `RunTransformsV2Pipeline` (`Bucket 6: DerivedTransformMapping` across fresh `output_key`, Mode 3 `WholesaleReplacement` on existing same-type `output_key` including `output_key == input_key`, and failure atomicity on wrong-type `output_key`), `RunTransformsV2PipelineAtTime` (`DerivedTransformMapping` when missing; `Bucket 5: CoalesceOrBranch` preserving frames `t' != time` when existing), and `ForEachKey` enrolled in `CommandFuzzCatalog`.
  4. **100% `CommandRegistry` Completeness Gate** active: every command in `CommandRegistry::instance().availableCommands()` exists in `defaultCommandFuzzCatalog()` (`21 / 21`).
  5. 1,000-seed ASan `RegistryCommandFuzzer` + `CommandContractGuard`-instrumented `SequenceExecution` tests pass with `0` `/tmp` leaks and `0` `clang-tidy` warnings.

---

### Phase S4: Registry-Driven `TransformsV2` Auto-Fuzzer & Metamorphic Counterfactual Lineage Oracle (`Wave 2 — Unlocks After Entity Steps 5.1–5.2`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/`):** Owns `TransformFuzzCatalog` (mapping non-deterministic or special-domain `TransformsV2` algorithms to test-side constraints while defaulting all deterministic transforms automatically) and `MetamorphicLineageVerifier` (counterfactual input perturbation and replay checking `Law M1` and `Law M2`).
* **Non-Goals / Forbidden Knowledge:** `TransformsV2` (`Tier 2`) and `Entity` (`Tier 1`) undergo **zero** header edits for Phase S4. `TransformMetadata` and `ContainerTransformMetadata` do **not** learn about `IdentityContract` or `MetamorphicLineageVerifier`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TransformsV2` | `Tier 2` | `None` (queried read-only via existing `ElementRegistry` & `ContainerRegistry`) | `None` | **Zero** production rebuild |
| `test_entity_state_machine` | `Test` | `oracle_v2/TransformFuzzCatalog.hpp`, `oracle_v2/MetamorphicLineageVerifier.hpp` | `None` (already links `TransformsV2` from `Step S3d`) | Single leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: tests/Entity/oracle_v2/TransformFuzzCatalog.hpp
// Test-owned sidecar rules for TransformsV2 auto-discovery; 0 edits to ElementRegistry.hpp.
namespace Neuralyzer::Entity::OracleV2 {

struct TransformFuzzRule {
    bool skip_metamorphic_replay = false; ///< True only if transform metadata is_deterministic == false
    IdentityContract out_of_place_contract = IdentityContract::DerivedTransformMapping;
    IdentityContract mode2_in_place_contract = IdentityContract::InPlaceValueMutation;
    TestStochastic::FuzzFieldBindingMap param_bindings{};
};

class TransformFuzzCatalog {
public:
    void setRuleOverride(std::string transform_name, TransformFuzzRule rule);
    /// Returns registered override if present, or default rule (DerivedTransformMapping / InPlaceValueMutation).
    [[nodiscard]] TransformFuzzRule resolveRule(std::string_view transform_name) const;
};

[[nodiscard]] TransformFuzzCatalog const & defaultTransformFuzzCatalog();
} // namespace Neuralyzer::Entity::OracleV2

// NEW: tests/Entity/oracle_v2/MetamorphicLineageVerifier.hpp
namespace Neuralyzer::Entity::OracleV2 {

struct MetamorphicVerificationReport {
    bool ok = true;
    std::size_t sampled_outputs_checked = 0;
    std::vector<std::string> violations{};
};

/// Executes Y = P(X), samples output elements y_j in Y, resolves claimed ancestors via
/// EntityRegistry OpNode mappings + CouplingStencil::resolveInfluenceWindow (in ClockTicks),
/// and runs counterfactual replays P(X') and P(X''):
/// - Law M1 (Non-Ancestor Invariance): perturbing/dropping X \ Ancestors(y_j) leaves y_j bit-identical.
/// - Law M2 (Localized Sensitivity): perturbing r in Ancestors(y_j) never alters y_k where r not in Ancestors(y_k).
[[nodiscard]] MetamorphicVerificationReport verifyPipelineMetamorphicLineage(
        DataManager & dm,
        Transforms::V2::TransformPipeline const & pipeline,
        EntityId source_container_id,
        EntityId derived_container_id,
        std::mt19937_64 & rng,
        std::size_t max_sampled_outputs = 16);
} // namespace Neuralyzer::Entity::OracleV2
```

#### 4. Alternatives Considered & Sub-Steps (`Steps S4.1–S4.2`)
* **Alternatives Considered:**
  * *Selected:* External `TransformFuzzCatalog` sidecar in `tests/Entity/oracle_v2/` reading existing `TransformMetadata::is_deterministic` and `ElementRegistry::getSchema()`.
  * *Rejected:* Adding an `IdentityContract` member onto `TransformMetadata` (`src/TransformsV2/core/ElementRegistry.hpp`) and `ContainerTransformMetadata`. Rejected under Mandatory Stop-Rule #1 because out-of-place transforms uniformly satisfy `DerivedTransformMapping` and no production caller reads `IdentityContract`.
* **Step S4.1 — Auto-Discover & Fuzz All `ElementRegistry` & `ContainerRegistry` Transforms:** Synthesize random 1-to-4 step `TransformPipeline`s via `TypeChainResolver` + `SchemaParamSynthesizer` across all deterministic transforms under both Mode 1 (`DerivedTransformMapping`) and Mode 2 (`InPlaceValueMutation` / `MonotonicTombstone`) write modes.
* **Step S4.2 — Counterfactual Lineage Checker (`Laws M1 & M2`):** Verify that injecting a deliberate 1-bit shift in `BitmaskSurvivor1To1` or shrinking a `WindowStencil` radius by 1 sample fails `Law M2` / `Law M1` immediately with zero transform-specific oracle math.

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
| **Done** | **Phases S1–S2 + S3a–S3c** | Entity Track A Phases 0–3 (`12 B` `EntitySlot`, `LazyEntityIdIndex`, `ContainerIdentity`, CoW `Law A3`, `FieldAnnotations`, `TransformSensitivityRegistry`) | Archived in [entity_lineage_v2_completed.md](entity_lineage_v2_completed.md) | `18 / 21` commands (`8 / 18` undoable) live |
| **Wave 1**<br>*(Now)* | **Phase S3 `Step S3d`** (`21 / 21` gate) | **Parallel with:** [Entity `Phase 4` (`4.1–4.2`) + `6.1a/6.2a`](entity_lineage_v2_roadmap.md#3-active-implementation-plan-track-b-phases-46) + [Diagnostics `Phase D1` (`D1.1–D1.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#3-wave-aligned-phased-implementation-plan); unlocks [Command Observer Roadmap](../Commands/command_observer_roadmap.md) | `Tier 2` (`ICommandObserver` only; `0` Tier 0/1 edits) | **1 sidecar entry per new `ICommand`** |
| **Wave 2** | **Phase S4** *(after `5.1–5.2`)* | **Parallel with:** [Entity `Step 5.3`](entity_lineage_v2_roadmap.md#step-53--command-opnode-emission-clonedata-copy-move-settimeframe-coalesce-undo--dag-exporters) + [Diagnostics `Phase D2` (`D2.1–D2.4`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d2-wave-2---unlocks-once-entity-steps-5152-land-upstream-opnode-context-retention-audits--2-ms-zero-monte-carlo) | **None** (`0` `src/` edits) | **$0$ lines per new `TransformsV2` algorithm** |
| **Wave 3** | **Phase S5** | **Parallel with:** [Diagnostics `Phase D3` (`ShadowDagEvaluator` `D3.1–D3.5`)](../architecture/uncertainty_and_diagnostics_roadmap.md#phase-d3-wave-3---unlocks-once-entity-steps-5152-land-parallel-shadowdagevaluator-gotcha-9-pipeline-fuzzing-propagated-error--upstream-surrogates) | **None** (`0` `src/` edits) | ~120 lines `FUZZ_TEST` adapter |

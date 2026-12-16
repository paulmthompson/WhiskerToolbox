# `ShadowOracle` v2 — Scalable Contract-Bucket, Schema-Driven, & Metamorphic Testing Roadmap

**Status:** Active Implementation (Phase S1 Complete; `ShadowOracle` v1 retired after Step S1.3 parity validation)  
**Related Documents:** [Entity Invariant Checker & `ShadowOracle` Harness](../DataManager/Entity/EntityInvariantChecker.qmd) · [Entity & Lineage System v2 Roadmap](entity_lineage_v2_roadmap.md) · [C++26 Static Reflection Opportunities](../architecture/cpp26_reflection_opportunities.qmd) · [Entity Library (`index.qmd`)](index.qmd)

---

## 1. Motivation & Design Goal: From $O(N_{\text{methods}})$ Bespoke Code to $O(1)$-Scaling Contracts

`ShadowOracle` v1 (retired after Phase S1 parity validation) proved the value of randomized stateful verification immediately: on its very first runs, it uncovered undocumented synchronization and lineage bugs across `DigitalEventSeries`, `LineageResolver`, and `EntityResolver` alongside the previously audited `RaggedTimeSeries` and `EntityRegistry` gaps.

However, `ShadowOracle` v1 is an **operational shadow model**—it re-implements each tested operation (`addEvent`, `moveEventsByIds`, `copyRaggedByIds`, `deriveMaskToLine`) inside a parallel 900-line test class. That design faces three scaling walls as WhiskerToolbox grows:

1. **Linear Code Bloat ($O(N_{\text{methods}})$):** Covering all 8 `DataObject` types, ~25 `ICommand`s in `CommandRegistry`, and 60+ `TransformsV2` algorithms in `ElementRegistry` / `ContainerRegistry` would require thousands of lines of duplicate shadow logic.
2. **Silent Coverage Blind Spots:** Whenever a developer adds a new `ICommand` or `TransformsV2` algorithm, nothing forces it into the bespoke test harness.
3. **Brittle Oracle Maintenance:** Changing a transform's domain behavior requires updating two implementations instead of testing the structural contract that entity identity and lineage actually promise.

### Core Principle of `ShadowOracle` v2

Build **`ShadowOracle` v2** around **four composable primitives whose test code size stays $O(1)$ as the repository adds new commands and transforms**:

```mermaid
flowchart LR
    Reg["1. Action Sources\n• DataObjectMethodTable<T>\n• CommandRegistry (ParameterSchema)\n• TransformsV2 Registries (ParameterSchema)"] --> SnapBefore["2. Pre-Snapshot\nS_before = captureIdentitySnapshot(dm)"]
    SnapBefore --> Exec["Execute Operation\n(C++ Method / ICommand / Pipeline)"]
    Exec --> SnapAfter["3. Post-Snapshot\nS_after = captureIdentitySnapshot(dm)\n+ validateEntityInvariants(dm)"]
    SnapAfter --> Check["4. Universal Verifiers\n• Bucket 0–6 IdentityContract Predicate\n• TombstoneLedger (Non-Resurrection)\n• Metamorphic Counterfactual Lineage Check\n• Undo / View-Isolation / Rename Algebraic Laws"]
```

---

## 2. Core Architecture of `ShadowOracle` v2

### 2.1 Universal `IdentitySnapshot` & Session `TombstoneLedger`

Instead of predicting *how* a method computes new geometry or timestamps, `ShadowOracle` v2 snapshots the complete identity and ownership state of a `DataManager` before and after an action (~80 lines of generic extraction code):

```cpp
struct ElementIdentityRecord {
    EntityId id{0};
    std::int64_t time_value{0};
    std::int32_t local_index{0};
    std::uint32_t edit_version{1};
};

struct ContainerIdentitySnapshot {
    EntityId container_id{0};                // 0 in v1; ContainerEntity ID once Track A Phase 2 lands
    std::string current_key;                 // DataManager string alias ("" if detached)
    DM_DataType data_type{};
    std::string time_key;                    // Bound TimeFrame key / TimeFrameEntity ID
    std::uint32_t container_version{1};
    std::uint64_t merkle_hash{0};
    std::vector<ElementIdentityRecord> elements; // Ordered SoA element identities
    std::unordered_set<EntityId> element_id_set; // O(1) set-algebra queries
};

struct IdentitySnapshot {
    std::map<std::string, ContainerIdentitySnapshot> containers_by_key;
    std::map<GroupId, std::set<EntityId>> groups;
    std::unordered_set<EntityId> all_live_ids;
};

/// Persistent cross-step ledger (~10 lines of state across a 100-step fuzz trace)
struct TombstoneLedger {
    std::unordered_set<EntityId> ever_seen_ids;
    std::unordered_set<EntityId> ever_tombstoned_ids;
};
```

**Why `TombstoneLedger` is the only cross-step memory needed:**
Single-step `S_before -> S_after` diffs verify local transitions, while `TombstoneLedger` guarantees across a 200-step trace that **no deleted `EntityId` is ever resurrected (`ever_tombstoned_ids ∩ S_after.all_live_ids == ∅`)** and **no `"PureMint"` operation ever collides with a historical ID (`minted_ids ∩ ever_seen_ids == ∅`)**.

---

### 2.2 The Seven Declarative `IdentityContract` Buckets

Every testable operation declares a 1-byte `IdentityContract` tag (`src/Entity/IdentityContract.hpp`), checked by a single universal transition verifier `verifyContractTransition(contract, target_scope, S_before, S_after, ledger)`:

```cpp
enum class IdentityContract : std::uint8_t {
    IdentityInvariant = 0,       ///< Queries, CoW views, exporters, RenameData, RenameTimeFrame
    InPlaceValueMutation = 1,    ///< Mutable geometry handles, Mode 2 1:1 in-place transforms (A -> A)
    PureMint = 2,                ///< addAtTime, addEvent, LoadData, SynthesizeData, Copy, CloneData
    MonotonicTombstone = 3,      ///< clearByEntityIds, clearAtTime, removeEvent, clear, DeleteData
    PartitionTransfer = 4,       ///< moveByEntityIds(A -> B), MoveByTimeRange(A -> B)
    CoalesceOrBranch = 5,        ///< Overlapping interval coalescing, 1:k split/merge in place
    DerivedTransformMapping = 6  ///< Out-of-place TransformsV2 pipelines & TensorDesignBuilder
};
```

#### Formal Pre $\to$ Post Predicates Checked Automatically Per Bucket

1. **`Bucket 0: IdentityInvariant`**
   - For every container $C$ (allowing `old_key -> new_key` key rename when `op == Rename`):
     `C_after.container_id == C_before.container_id`, `C_after.elements == C_before.elements`, `C_after.container_version == C_before.container_version`, `C_after.merkle_hash == C_before.merkle_hash`.
   - `S_after.groups == S_before.groups` and `S_after.all_live_ids == S_before.all_live_ids`.
2. **`Bucket 1: InPlaceValueMutation` (Target Container $A$)**
   - For all $C \neq A$: `C_after == C_before`.
   - For $A$: `A_after.container_id == A_before.container_id` and ordered `EntityId` sequence `[e.id for e in A_after.elements] == [e.id for e in A_before.elements]` (`0` minted, `0` tombstoned, 100% of `EntityGroupManager` memberships preserved).
   - Once Track A versioning lands: `A_after.container_version > A_before.container_version` whenever values changed.
3. **`Bucket 2: PureMint` (Target Container $B$, Optional Source $A$)**
   - For all $C \neq B$: `C_after == C_before` (if copying from $A$, $A$ is 100% untouched).
   - `B_before.element_id_set ⊆ B_after.element_id_set`.
   - Every newly added ID $e \in B_{\text{after}} \setminus B_{\text{before}}$ satisfies $e \notin \text{ledger.ever\_seen\_ids}$ and `registry.isAlive(e) == true`.
4. **`Bucket 3: MonotonicTombstone` (Target Container $A$)**
   - For all $C \neq A$: `C_after == C_before`.
   - `A_after.element_id_set ⊆ A_before.element_id_set` (`0` new IDs minted).
   - Every removed ID $e \in A_{\text{before}} \setminus A_{\text{after}}$ satisfies `registry.isAlive(e) == false` and is inserted into `ledger.ever_tombstoned_ids`.
5. **`Bucket 4: PartitionTransfer` (Source $A \to$ Destination $B$)**
   - For all $C \notin \{A, B\}$: `C_after == C_before`.
   - **Set Conservation:** $(A_{\text{after}} \cup B_{\text{after}}) == (A_{\text{before}} \cup B_{\text{before}})$ and $(A_{\text{after}} \cap B_{\text{after}}) == \emptyset$.
   - `0` IDs minted, `0` IDs tombstoned; every transferred $e \in A_{\text{before}} \setminus A_{\text{after}}$ now has `owner == B`, `isAlive(e) == true`, and unchanged membership across all `S_after.groups`.
6. **`Bucket 5: CoalesceOrBranch` (Target Container $A$)**
   - Every vanished ID $e \in A_{\text{before}} \setminus A_{\text{after}}$ satisfies `registry.isAlive(e) == false` (`ever_tombstoned_ids.insert(e)`).
   - Every newly created ID $e' \in A_{\text{after}} \setminus A_{\text{before}}$ satisfies $e' \notin \text{ledger.ever\_seen\_ids}$.
7. **`Bucket 6: DerivedTransformMapping` (Inputs $\{X_1, \dots, X_k\} \to$ Output $Y$)**
   - Every upstream input $X_i$ satisfies `X_i_after == X_i_before` (100% untouched).
   - Output $Y$ mints fresh IDs disjoint from `ledger.ever_seen_ids` and passes the **Metamorphic Counterfactual Lineage Oracle** (§2.4).

---

### 2.3 Registry Metadata Tagging & `ParameterSchema`-Driven Fuzz Synthesis

WhiskerToolbox already centralizes command and transform schemas via `reflect-cpp` and `ParameterSchema`:
- `commands::CommandInfo` (`src/Commands/Core/CommandInfo.hpp`) holds `ParameterSchema parameter_schema`, `supports_undo`, and `supported_data_types`.
- `TransformMetadata` (`src/TransformsV2/core/ElementRegistry.hpp`) and `ContainerTransformMetadata` (`src/TransformsV2/extension/ContainerRegistry.hpp`) hold `input_type`, `output_type`, `is_deterministic`, and `annotate_schema`.

To let `ShadowOracle` v2 discover and fuzz **100% of registered commands and transforms automatically**:

1. **Add `IdentityContract identity_contract` to `CommandInfo`, `TransformMetadata`, and `ContainerTransformMetadata`:**
   - Out-of-place `TransformsV2` transforms default automatically to `IdentityContract::DerivedTransformMapping` (zero manual boilerplate across 60+ existing transforms!).
   - Commands declare their bucket once in `register_core_commands.cpp` (e.g., `MoveByTimeRange -> PartitionTransfer`, `CopyByTimeRange -> PureMint`, `SaveData -> IdentityInvariant`, `RenameData -> IdentityInvariant`).
   - A 10-line **Registry Completeness Gate** asserts that every entry in `CommandRegistry`, `ElementRegistry`, and `ContainerRegistry` has an explicit `IdentityContract` (or documented opt-out for filesystem-external ops).
2. **Add Optional Semantic Role Hints (`SchemaFieldSemantic`) to `ParameterFieldDescriptor` (`src/ParameterSchema/ParameterSchema.hpp`):**
   - Right now, fields like `"source_key"`, `"destination_key"`, `"data_key"`, and `"source_time_key"` in `CommandUIHints.hpp` are plain `"std::string"` descriptors.
   - Adding a lightweight semantic tag on `ParameterFieldDescriptor`:
     ```cpp
     enum class SchemaFieldSemantic : std::uint8_t {
         PlainValue = 0,        ///< Standard numeric/bool/enum/string value synthesized from min/max/allowed_values
         ExistingDataKey = 1,   ///< Bind to a live DataManager key (filtered by allowed DM_DataType if specified)
         TargetDataKey = 2,     ///< Bind to a compatible existing target key or fresh output key
         ExistingTimeKey = 3,   ///< Bind to a registered TimeKey in DataManager
         NewTimeKey = 4,        ///< Mint a fresh TimeKey name (e.g., UpsampleTimeFrame output)
         EntityGroupId = 5,     ///< Bind to a live GroupId in EntityGroupManager
         FrameIndex = 6,        ///< Synthesize within active TimeFrame range [0, max_frame]
         ScratchFilePath = 7    ///< Bind to an ephemeral /tmp scratch path (for SaveData / LoadData round-trips)
     };
     ```
   - **Dual Payoff:**
     1. `SchemaParamSynthesizer` (~120 lines) can generate valid random JSON parameters for **any** `ParameterSchema` (handling `min_value`/`max_value`, `is_exclusive_min`, `allowed_values`, `is_optional`, `is_vector`, `nested_schema`, `variant_alternatives`, and live `DataManager` keys) with **zero per-command generator code**.
     2. `AutoParamWidget` / Guided Command Editors can use the exact same `SchemaFieldSemantic` hint to render type-filtered `DataManager` key combo boxes instead of raw free-text fields!
3. **Compact Templated `DataObjectMethodTable<T>` for Low-Level C++ Container Methods (~100 Lines Total):**
   - For direct C++ methods on `DataObject`s (outside `CommandRegistry`), one templated table over `RaggedTimeSeries<T>` (`PointData`, `LineData`, `MaskData`) plus small tables for `DigitalEventSeries` and `DigitalIntervalSeries` bind each C++ method (`addAtTime`, `clearByEntityIds`, `clearAtTime`, `moveByEntityIds`, `copyByEntityIds`, `mergeOverwriteTo`, `getMutableData`, `createView`, `createFullView`, `viewInRange`, `addEvent`, `removeEvent`, `removeInterval`, `setEventAtTime`) to its `IdentityContract` bucket.

---

### 2.4 Metamorphic Counterfactual Lineage Oracle & Algebraic Laws

To verify lineage accuracy across arbitrary multi-step `TransformsV2` pipelines **without re-implementing any transform's math**:

1. **Law M1 — Non-Ancestor Invariance (Soundness / Zero Missed Dependencies):**
   - Execute any deterministic pipeline $Y = P(X)$ (1 to 4 chained transforms discovered from `ElementRegistry` / `ContainerRegistry`), pick a random output element $y_j$ at time $t_j$, and query its claimed root ancestors $R(y_j) = \text{resolveToRoot}(Y, y_j)$ (or `resolveInfluenceWindow(Y, [t_j, t_j])` once `CouplingStencil` lands in Track B Step 4.2).
   - Clone $X \to X'$, **perturb or delete** input elements in $X' \setminus R(y_j)$, and re-run $Y' = P(X')$.
   - **Assertion:** The value of the element corresponding to $y_j$ in $Y'$ **must equal** $y_j$ in $Y$ (within floating-point tolerance / exact equality). Any change proves `resolveToRoot` or `CouplingStencil` missed a causal dependency!
2. **Law M2 — Localized Ancestor Sensitivity (Catches Off-by-One Survivor Bitmask Shifts):**
   - Clone $X \to X''$, perturb **only** a single claimed root ancestor $r \in R(y_j)$, and re-run $Y'' = P(X'')$.
   - **Assertion:** No output element $y_k$ with $r \notin R(y_k)$ may change! If `BitmaskSurvivor1To1` shifted by 1 index after a failed `MaskToLine` element, perturbing $r$ will mutate a neighbor $y_{j \pm 1}$ whose claimed root set does not contain $r$, immediately tripping Law M2!
3. **Law A1 — `ICommand` `execute()` + `undo()` Round-Trip:**
   - Whenever `CommandInfo::supports_undo == true`, capture `S_0`, run `cmd->execute(ctx)` (verifying `CommandInfo::identity_contract` on `S_0 -> S_1`), then run `cmd->undo(ctx)` $\to S_2$ and assert `validateEntityInvariants(dm).ok()`, container key/element restoration, and non-resurrection of any newly minted `S_1` IDs if re-executed.
4. **Law A2 — `Rename` & Alias Commutativity:**
   - Executing `RenameData(A -> A_renamed)` before vs. after a pipeline or group assignment yields identical `resolveToRoot` `EntityId` sets, identical `EntityGroupManager` memberships, and identical `merkle_hash`.
5. **Law A3 — Frozen Copy-on-Write View Isolation:**
   - Periodically pin a read-only CoW view (`createView` / `createFullView`) of an active container at step $k$ alongside its expected `(time, EntityId, value_hash)` vector; verify at steps $k+1 \dots M$ that arbitrary Bucket 1–5 mutations on the owning source container **never** alter, shift, or invalidate the frozen view.

---

### 2.5 Optional Debug-Build Runtime Guard (`CommandContractGuard`)

Because `CommandInfo::identity_contract` lives in production metadata (`src/Commands/Core/CommandInfo.hpp`), we can optionally enable a lightweight `#ifndef NDEBUG` check inside `commands::executeSingleCommand()` (`SequenceExecution.cpp`) when a debug flag is set—verifying `IdentityContract` and `validateEntityInvariants(dm)` during **real interactive GUI usage and integration tests**, not just synthetic fuzz runs.

---

### 2.6 Forward-Compatibility With C++26 Static Reflection (P2996 + P3394)

In C++23, `reflect-cpp` reflects aggregate *data fields* (`rfl::fields<Params>()`), which gives us zero-boilerplate discovery for `CommandRegistry` and `TransformsV2` parameter structs—**but C++23 cannot reflect C++ class member functions**, requiring the ~100-line `DataObjectMethodTable<T>` in Phase S2 and string-keyed `requireField(schema, ...)` annotations in `CommandUIHints.hpp`.

Both Phase S2 (`DataObjectMethodTable<T>`) and Phase S3 (`SchemaFieldSemantic`) are intentionally structured behind narrow boundaries so that once compiler baselines adopt **C++26 Static Reflection (P2996)** and **Annotations for Reflection (P3394)** (see [C++26 Static Reflection Opportunities](../architecture/cpp26_reflection_opportunities.qmd)):

1. **Deleting `DataObjectMethodTable<T>` via Member-Function Reflection (`std::meta::members_of(^^T)`):**
   - **Zero-Annotation `Bucket 0` Auto-Discovery for `const` Methods:** Every public `const` member function (`std::meta::is_const(fn)`) on every `DataObject` is automatically discovered at compile time and fuzz-tested under `IdentityContract::IdentityInvariant`—guaranteeing that no getter, range view, or `createView()` helper silently mutates identity or registry state.
   - **Inline P3394 `[[= entity::contract(...)]]` on Mutators:** Non-`const` public mutators carry their contract directly on the method declaration:
     ```cpp
     [[= entity::contract(IdentityContract::PureMint)]]
     EntityId addAtTime(TimeFrameIndex time, TData const & data, NotifyObservers notify);

     [[= entity::contract(IdentityContract::MonotonicTombstone)]]
     std::size_t clearByEntityIds(std::unordered_set<EntityId> const & entity_ids, NotifyObservers notify);

     [[= entity::contract(IdentityContract::PartitionTransfer)]]
     std::size_t moveByEntityIds(DerivedTarget & target,
                                 std::unordered_set<EntityId> const & entity_ids,
                                 NotifyObservers notify);
     ```
   - **Automatic Argument Synthesis & Spliced Invocation (`obj.[:fn:](args...)`):** `ShadowOracle` v2 inspects `std::meta::parameters_of(fn)` (`TimeFrameIndex`, `EntityId`, `std::unordered_set<EntityId>`, `NotifyObservers`, `DerivedTarget &`, `TData`), synthesizes valid arguments from the live `DataManager` / `IdentitySnapshot`, and invokes `container.[:fn:](...)` directly—deleting `DataObjectMethodTable<T>` completely.
2. **`consteval` Compile-Time Completeness Gate (Zero Untagged Mutators):**
   - Instead of waiting for a runtime registry smoke test, a `consteval` check over `std::meta::members_of(^^Container)` fails to compile the moment a developer adds a new non-`const` public method to any `DataObject` without an `[[= entity::contract(...)]]` (or `[[= entity::untracked]]`) annotation.
3. **Inline P3394 Field-Role Annotations on Command & Transform Parameter Structs:**
   - String-based `requireField(schema, "source_key")` calls in `CommandUIHints.hpp` collapse directly onto the struct definition:
     ```cpp
     struct [[= entity::contract(IdentityContract::PartitionTransfer)]] MoveByTimeRangeParams {
         [[= schema::existing_data_key]] std::string source_key;
         [[= schema::target_data_key]]   std::string destination_key;
         [[= schema::frame_index]]       std::int64_t start_frame;
         [[= schema::frame_index]]       std::int64_t end_frame;
     };
     ```
   - `ExtractParameterSchema.hpp` reads those annotations once via `std::meta::annotations_of_with_type(...)`, simultaneously driving `AutoParamWidget` dropdowns, `CommandInfo::identity_contract`, `ShadowOracle` v2's `SchemaParamSynthesizer`, and Google `FuzzTest` `makeFuzzDomain<T>()`.

---

## 3. Multi-Phase Incremental Implementation Plan

`ShadowOracle` v2 is organized in modular headers and tests under `tests/Entity/oracle_v2/` (and `tests/fuzz/integration/`) across **five incremental phases**:

---

### Phase S1: `IdentitySnapshot`, `TombstoneLedger`, & Universal Bucket 0–5 Verifiers (✅ Complete)
* **Behavioral Risk:** 🟢 **Low** (test-only infrastructure; zero production edits).
* **Co-Evolution Alignment:** Ready immediately right after Entity Track A Step 0.1 / Phase 1.

#### Step S1.1 — Implement `IdentitySnapshot`, `SnapshotDiff`, & `TombstoneLedger` (✅ Complete)
* **Work:** Built `tests/Entity/oracle_v2/IdentitySnapshot.hpp/.cpp` and `tests/Entity/oracle_v2/IdentitySnapshot.test.cpp` extracting `ContainerIdentitySnapshot` across all entity-bearing `DataObject`s (`PointData`, `LineData`, `MaskData`, `DigitalEventSeries`, `DigitalIntervalSeries`) plus `AnalogTimeSeries` and `TensorData` counts/versions, `ClockIdentitySnapshot` (`TimeFrame` clocks and registered `TimeEntity` slots), `GroupIdentitySnapshot` (`EntityGroupManager` memberships), flat-vector `diffIdentitySnapshots()`, human-readable diff formatting (`formatSnapshotDiff()`), and a direct-indexed $O(1)$ `TombstoneLedger`.
* **Exit Gate:** Verified via `ctest` (`56/56` passing under ASan): non-mutating idempotent capture across all `DataObject` types (zero observer fires), `PureMint` / `MonotonicTombstone` / `PartitionTransfer` / `InPlaceValueMutation` delta verification, `TombstoneLedger` resurrection detection, and 1,000-element multi-container snapshot + diff latency gate.

#### Step S1.2 — Implement Universal Bucket 0–5 Transition Verifiers (✅ Complete)
* **Work:** Built `tests/Entity/oracle_v2/IdentityContractVerifier.hpp/.cpp` and `tests/Entity/oracle_v2/IdentityContractVerifier.test.cpp` (plus direct-indexed interned `RegistrySlotSnapshot` capture in `IdentitySnapshot`) implementing `IdentityContract` (`Buckets 0–6`), `ContractTargetScope` factory helpers, `verifyContractTransition()` (set-algebraic pre/post verification and `TombstoneLedger` progression), and `verifyLiveContractTransition()` (`verifyContractTransition` + `validateEntityInvariants(dm)`).
* **Exit Gate:** Verified via `ctest` (`62/62` passing under ASan, `0` `clang-tidy` warnings): unit tests feeding live valid and synthetically corrupted transitions across Buckets `0–6` confirm 100% detection of duplicate mints, missing tombstones, resurrected IDs, leaked owners, conservation drops, and mutated bystanders/upstream inputs.

#### Step S1.3 — Parity Validation & `[!shouldfail]` Regression Consolidation (✅ Complete)
* **Work:** Verified that `captureIdentitySnapshot(dm)` + `verifyContractTransition(...)` (plus live `(owner_key, kind, time_value, local_index)` primary-tuple collision detection in `IdentityContractVerifier`) catches all 6 live v1 entity/storage bug classes (**Bugs A, B, C, D, F, and G** across `PointData`, `LineData`, `MaskData`, `DigitalEventSeries`, and `DigitalIntervalSeries`) with zero method-specific shadow state. Retired the 1,370-line bespoke `ShadowOracle` v1 file and consolidated Bugs A–G into final-form Catch2 `[!shouldfail]` regression tests in `tests/Entity/oracle_v2/KnownBugsRegression.test.cpp`.
* **Exit Gate:** All `[!shouldfail]` known-bug regressions (`Bugs A–G`) and `ShadowOracle` v2 unit/contract suites pass `ctest` under ASan with `0` `clang-tidy` warnings.

---

### Phase S2: Declarative `DataObjectMethodTable<T>` & CoW View Isolation (`Law A3`)
* **Behavioral Risk:** 🟢 **Low** (test-only).
* **Co-Evolution Alignment:** Runs alongside Entity Track A Phases 1–3 (`EntityRegistry` flat arena, owning-storage sync, `ContainerIdentity`, and lazy `_entity_to_index`).

#### Step S2.1 — Templated `DataObjectMethodTable<T>` Covering All `DataObject` C++ Mutators & Queries
* **Work:** Create a ~100-line declarative table binding every public C++ method on `RaggedTimeSeries<T>` (`PointData`, `LineData`, `MaskData`), `DigitalEventSeries`, `DigitalIntervalSeries`, `AnalogTimeSeries`, and `TensorData` (including `mergeOverwriteTo`, `setEventAtTime`, `createView`, `createFullView`, `viewInRange`, `getMutableData`) to its `IdentityContract` bucket.
* **Exit Gate:** 1,000-seed randomized method-bucket fuzzer executes 50,000+ operations across all `DataObject` types in `< 1.5 s` under ASan.

#### Step S2.2 — Frozen Copy-on-Write View Isolation (`Law A3`) & Multi-Clock `TimeEntity` Invariants
* **Work:** Maintain a rolling pool of live `createView()` / `createFullView()` snapshots captured mid-trace and assert bit-for-bit invariance across all subsequent Bucket 1–5 mutations on their owning parent containers.
* **Exit Gate:** Any CoW detach regression or shared-buffer mutation immediately fails `Law A3` with the exact offending seed and step index.

---

### Phase S3: Registry `IdentityContract` Tags, `ParameterSchema` Synthesizer, & Auto-Fuzzed `ICommand`s
* **Behavioral Risk:** 🟢 **Low** (additive metadata fields on `CommandInfo` and `ParameterFieldDescriptor`).
* **Co-Evolution Alignment:** Pairs directly with Entity Track A Step 2.3 (`RenameData`, `RenameTimeFrame`, `DeleteData`, `SetTimeFrame`, `MoveByEntityIds`, `DeleteByEntityIds`).

#### Step S3.1 — Add `IdentityContract` to `CommandInfo` & `SchemaFieldSemantic` to `ParameterFieldDescriptor`
* **Work:** Add `IdentityContract identity_contract` to `commands::CommandInfo` (`src/Commands/Core/CommandInfo.hpp`), add `SchemaFieldSemantic` to `ParameterFieldDescriptor` (`src/ParameterSchema/ParameterSchema.hpp`), annotate core commands in `CommandUIHints.hpp` / `register_core_commands.cpp`, and add a **Registry Completeness Test** asserting every registered command declares an `IdentityContract`.
* **Exit Gate:** 100% of registered commands in `CommandRegistry` carry valid `IdentityContract` and `ParameterSchema` field-role annotations.

#### Step S3.2 — Build Generic `SchemaParamSynthesizer` & Auto-Fuzz All Registered `ICommand`s (`Law A1` & `Law A2`)
* **Work:** Implement `SchemaParamSynthesizer` generating valid random JSON arguments directly from `ParameterSchema` + current `DataManager` keys/clocks/groups. Randomly invoke commands from `CommandRegistry`, verify their declared `IdentityContract`, test `execute() + undo()` round-trips (`Law A1`) on every undoable command, and test `RenameData` / `RenameTimeFrame` commutativity (`Law A2`).
* **Exit Gate:** Adding a new `ICommand` to `CommandRegistry` automatically enrolls it in 1,000-seed fuzzing + `undo()` verification with **zero** edits to the test harness.

#### Step S3.3 — Optional Debug-Build `CommandContractGuard` in `SequenceExecution`
* **Work:** Add an opt-in debug check in `commands::executeSequence()` verifying `CommandInfo::identity_contract` + `validateEntityInvariants(dm)` during debug test runs and interactive GUI sessions.
* **Exit Gate:** Existing `Commands` unit/integration tests pass with `CommandContractGuard` enabled.

---

### Phase S4: Registry-Driven `TransformsV2` Auto-Fuzzer & Metamorphic Counterfactual Lineage Oracle
* **Behavioral Risk:** 🟢 **Low** (additive metadata field on `TransformMetadata` / `ContainerTransformMetadata`; zero changes to transform math functions).
* **Co-Evolution Alignment:** Pairs directly with Lineage Track B Phases 4–5 (`BitmaskSurvivor1To1`, `CouplingStencil`, multi-in/out `OpNode` DAG, and automatic `TransformsV2` recording).

#### Step S4.1 — Auto-Discover & Fuzz All `ElementRegistry` and `ContainerRegistry` Transforms (`Bucket 6` & `Bucket 1` Mode 2 In-Place)
* **Work:** Add `IdentityContract` (defaulting to `DerivedTransformMapping` out-of-place and `InPlaceValueMutation` / `MonotonicTombstone` for Mode 2 in-place revisions) to `TransformMetadata` and `ContainerTransformMetadata`. Use `SchemaParamSynthesizer` to build and execute random 1-to-4 step `TransformPipeline`s across all deterministic registered transforms.
* **Exit Gate:** All deterministic `TransformsV2` algorithms execute cleanly under random schema-valid parameters and pass `Bucket 6` / `Bucket 1` contracts + `validateEntityInvariants(dm)`.

#### Step S4.2 — Implement Metamorphic Counterfactual Lineage Checker (`Law M1` Non-Ancestor Invariance & `Law M2` Localized Sensitivity)
* **Work:** After executing each synthesized multi-step pipeline $Y = P(X)$ (including pipelines with element drops, reductions, and windowed filters), sample output elements $y_j$, resolve claimed root ancestors `resolveToRoot(Y, y_j)` / `resolveInfluenceWindow(Y, [t_j, t_j])`, and run counterfactual perturbed replays $P(X')$ and $P(X'')$ verifying `Law M1` and `Law M2`.
* **Exit Gate:** Deliberately injecting a 1-bit shift in `BitmaskSurvivor1To1` or shrinking a `WindowStencil` radius by 1 sample is immediately caught by `Law M2` / `Law M1` without any transform-specific oracle code.

---

### Phase S5: Coverage-Guided Google `FuzzTest` Integration, Trace Shrinking, & $N = 200{,}000$ Big-O Gate
* **Behavioral Risk:** 🟢 **Low** (fuzz & benchmark targets under `tests/fuzz/` and `tests/Entity/`).
* **Co-Evolution Alignment:** Final hardening gate across completed Track A + Track B.

#### Step S5.1 — Coverage-Guided `FUZZ_TEST` Target With Automatic Counterexample Shrinking
* **Work:** Wrap the `ShadowOracle` v2 action-stream interpreter in a structured Google `FuzzTest` target (`tests/fuzz/integration/fuzz_shadow_oracle_v2.cpp`) accepting `std::vector<FuzzActionDescriptor>`. When a 60-step failure occurs, `FuzzTest` automatically shrinks the action vector down to a minimal 2–4 step C++ reproducer and prints the exact human-readable command/method trace.
* **Exit Gate:** Runs cleanly in both unit-test mode (`ctest`) and continuous coverage-guided fuzzing mode.

#### Step S5.2 — Empirical $O(M)$ Scaling & Memory Budget Gate at $N = 200{,}000$
* **Work:** Construct $N = 200{,}000$ source entities, run random chains of $M \in \{1, 8, 32\}$ steps (mixing 10%-drop `MaskToLine`, windowed filters, `MoveByEntityIds`, `RenameData`, and reductions), and assert:
  - Single-element `resolveToRoot` latency at $N = 200{,}000$ is within $\le 2\times$ of $N = 1{,}000$ ($O(1)$ in $N$).
  - Latency scales linearly in step depth $M$ ($\le O(M)$).
  - Peak lineage arena overhead for a 200k-element 10%-drop step stays within the compact bitmask budget (`< 64 KB` vs. `> 15 MB` in v1 `EntityMappedLineage`).

---

## 4. Co-Evolution Matrix (`ShadowOracle` v2 $\leftrightarrow$ Entity & Lineage v2)

| `ShadowOracle` v2 Phase | Unlocks Verification For | Behavioral Risk | Net Test-Code Scaling |
| :--- | :--- | :---: | :--- |
| **Phase S1 (Done)** (`IdentitySnapshot` + Buckets 0–6 + `[!shouldfail]` Regressions) | Entity Track A Phase 1 (`EntityRegistry` flat arena & owning-storage liveness/`local_index` sync; `ShadowOracle` v1 retired) | 🟢 Low | Universal verifier + `KnownBugsRegression.test.cpp` (`0` method-specific shadow state) |
| **Phase S2** (`DataObjectMethodTable` + `Law A3` CoW) | Entity Track A Phases 2–3 (`ContainerIdentity`, `getData(EntityId)`, lazy `_entity_to_index`) | 🟢 Low | ~100 lines templated table covers all 8 `DataObject`s |
| **Phase S3** (`CommandRegistry` + `SchemaParamSynthesizer` + `Undo`) | Entity Track A Step 2.3 (`RenameData`, `SetTimeFrame`, `MoveByEntityIds`, `DeleteData`) & all future `ICommand`s | 🟢 Low | **$0$ lines per new `ICommand`** |
| **Phase S4** (`TransformsV2` + Metamorphic `Laws M1/M2`) | Lineage Track B Phases 4–6 (`BitmaskSurvivor1To1`, `CouplingStencil`, `OpNode` DAG, `TensorData` summaries) | 🟢 Low | **$0$ lines per new `TransformsV2` algorithm** |
| **Phase S5** (`FUZZ_TEST` Shrinking + 200k Big-O Gate) | Continuous regression fuzzing, minimal counterexample shrinking, & $O(M)$ latency/memory SLA | 🟢 Low | ~120 lines `FUZZ_TEST` adapter |

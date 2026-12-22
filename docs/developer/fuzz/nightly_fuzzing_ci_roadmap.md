# Nightly Stateful & Coverage-Guided Fuzzing CI Roadmap

> **Status:** Active (`Phases N1–N7a` complete — see [Completed Phases Archive](nightly_fuzzing_ci_completed.md); `Phases N7b–N8` proposed).  
> **Scope:** Completes WhiskerToolbox's unified nightly fuzzing pipeline (`ShadowOracle` v2 + `25` Google `FuzzTest` binaries / `135` `FUZZ_TEST`s, now with plateau early stopping, universal corpus replay, corpus minimization, and deduped multi-failure `ShadowOracle` collection) with **ledger `NEW`/`KNOWN`/`REGRESSION` tagging & trace shrinking** (`Phase N7b`) and **stateful fixture reuse for low-`exec/s` GUI harnesses** (`Phase N8`) — with zero `src/` production edits.  
> **Related Docs:** [Completed Phases (N1–N7a)](nightly_fuzzing_ci_completed.md) · [Fuzz Bug Ledger](fuzz_bug_ledger.md) · [Fuzz Testing Overview](fuzzing.qmd) · [Workspace & EditorState Fuzz Roadmap](WORKSPACE_FUZZ_TESTING_ROADMAP.md) · [Entity Invariant Checker Reference](../DataManager/Entity/EntityInvariantChecker.qmd)

---

## 1. Completed Foundation & Active Architectural Invariants

The core campaign, plateau-stopping, and corpus-maintenance pipeline (**Phases N1–N6**, archived in [nightly_fuzzing_ci_completed.md](nightly_fuzzing_ci_completed.md)) is live and verified locally (`zero src/ edits`):
- **Phase N1 (`FuzzCampaignEnv`):** `WT_FUZZ_*` campaign scaling, UTC date-rotating `base_seed`, and `< 0.5 s` single-seed pinpoint replay across `RegistryCommandFuzzer`, `DataObjectMethodTable`, and `CowViewIsolationVerifier`.
- **Phase N2 (`SwarmSubsetSampler`):** Deterministic per-seed Swarm Testing verb-subset selection and destructive-verb suppression (`DeleteData`, `DeleteByEntityIds`, `ClearLineDataAtTime`, `MonotonicTombstone` methods).
- **Phase N3 (`linux-clang-fuzz`, `fuzz_all`, `tools/ci/run_nightly_fuzz.py`):** SanitizerCoverage preset (`ENABLE_ORTOOLS=OFF`), fuzz-only CMake meta-target, dynamic `ctest -L fuzz` binary discovery, parallel execution, and persistent coverage/crash directories.
- **Phase N4 (`.github/workflows/nightly_fuzz.yml`):** Daily `06:00 UTC` + manual `workflow_dispatch` (`ubuntu-latest` or `self-hosted`) with two parallel jobs (`shadow-oracle-swarm` and `fuzztest-coverage-corpus`), corpus caching, and crash artifact upload.
- **Phase N5 (Plateau Early Stopping & Shared Budget Pool):** Per-`FUZZ_TEST` `--list_fuzz_tests` round-robin scheduling, bounded-batch live `Edges covered` streaming, graceful `SIGTERM` saturation stops, and shared stage wall-clock budget reallocation (`burn` / `nightly` default).
- **Phase N6 (Universal Corpus Replay & Weekly/Threshold Minimization):** Parallel `--replay_corpus_for=inf` regression pass across all `25` binaries (`--replay-all` / `--replay-only`), atomic `FUZZTEST_MINIMIZE_TESTSUITE_DIR` minimization (`--minimize-corpus`, `--minimize-threshold-files 500`), and zero-state `day_of_year % N` queue rotation. *(Churn-based path mapping and `telemetry.json` bandit scheduling were intentionally deferred unless the suite grows past `~100+` binaries.)*
- **Phase N7a (Deduped Multi-Failure Collection & Mechanical Fingerprinting):** `WT_FUZZ_MAX_FAILURES` (`1` in smoke, `10` in `burn`/`nightly`), thread-safe `DeduplicatedSeedFailure` collection in `RegistryCommandFuzzer` & `MethodTableFuzzer`, mechanical `normalizeFailureDedupKey()`, and multi-failure reporting in `tools/ci/run_nightly_fuzz.py`.

**Invariants preserved by all remaining phases (`N7b–N8`):**
1. **Test / Production Firewall:** Zero files under `src/` depend on fuzzing schedulers, telemetry schemas, or `WT_FUZZ_*` environment variables.
2. **Zero-Config Target Enrollment:** Newly added `add_fuzz_test(...)` targets enroll automatically via `ctest -L fuzz -N -V` without editing Python scripts or YAML workflows.
3. **vcpkg Abseil ASan Safety:** All FuzzTest invocations preserve `ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0:allow_user_poisoning=0` and `QT_QPA_PLATFORM=offscreen`.

---

## 2. Phase N7b — Bug Ledger Matching (`NEW` / `KNOWN` / `REGRESSION`) & On-Demand Trace Shrinking

*(Phase N7a — in-process `WT_FUZZ_MAX_FAILURES` deduplication and mechanical key normalization — is complete; see [nightly_fuzzing_ci_completed.md](nightly_fuzzing_ci_completed.md).)*

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tier:**
  * **`tests/fuzz/bug_ledger.json` & `docs/developer/fuzz/fuzz_bug_ledger.md` (`Test / Docs`):** Version-controlled registry of all fuzz-discovered bugs (`FUZZ-NNN`), trigger conditions, fingerprints, and links to permanent seed-independent regression artifacts (lowest-layer colocated Catch2 unit tests for API/contract bugs, committed `tests/fuzz/corpus/<binary>/<Suite.Test>/regression/` inputs for malformed byte/numeric FuzzTest findings, or subsystem integration tests / serialized `CommandSequenceDescriptor` JSON for irreducible multi-command sequences). Seeded with `FUZZ-001`.
  * **`tests/Entity/oracle_v2/` & `tests/shared/stochastic/` (`Test`):**
    1. **Deduped multi-failure collection (`WT_FUZZ_MAX_FAILURES`):** Defaults to `1` in PR `smoke` and `WT_FUZZ_SINGLE_SEED` replay (stop on first failure for fast feedback), and `10` in `burn` / `nightly` so a frequent open bug like `FUZZ-001` does not abort a `50k–300k`-seed campaign and shadow rarer bugs hiding deeper in the seed space.
    2. **Mechanical fingerprint normalization (zero pre-defined bug enums):** Normalizes each failure purely from structural coordinates (`verb`, `exec|undo`, `contract/checker`, normalized assertion message) with volatile tokens (`'...'` → `'<key>'`, numbers/hex → `<N>`) stripped—plus optional `std::source_location::current()` at `addViolation()` for zero-regex in-process bucketing.
    3. **On-demand trace shrinking (`WT_FUZZ_SHRINK=1`):** Delta-debugging (`ddmin`) over a failing seed's step sequence to emit a minimal `2–4`-step reproducer trace alongside the raw trace.
  * **`tools/ci/run_nightly_fuzz.py` (`Tooling / CI`):** Parses all unique failures reported by `ShadowOracle` and `FuzzTest`/ASan, computes stable cross-commit fingerprints, matches them against `tests/fuzz/bug_ledger.json`, and classifies every failure in the JSON/Markdown report as `NEW`, `KNOWN (FUZZ-NNN)`, or `REGRESSION (FUZZ-NNN)`.
* **Non-Goals / Forbidden Knowledge:**
  * **Zero** `src/` edits, pre-defined bug-type enums, or test-ledger dependencies inside production libraries.
  * Process-killing OS/ASan crashes (`SIGSEGV`, heap-buffer-overflow, `abort`) still terminate immediately (only in-process contract/invariant violations continue across seeds up to `WT_FUZZ_MAX_FAILURES`).
  * Raw seeds are never treated as long-term regression suites: every `fixed` ledger entry must link a seed-independent regression artifact (colocated unit test, `FuzzTest` `regression/` corpus seed, or subsystem integration test—avoiding a monolithic `KnownBugsRegression.test.cpp` catch-all).

### 2. Layering & Build-Graph Delta Table (LLVM)

| File / Target | Tier | Public Surface / Contract Delta | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*` | `Tier 0–3` | `None` | `None` | **Zero** production rebuild |
| `tests/fuzz/bug_ledger.json` | `Test` | Machine-readable bug ledger schema (seeded with `FUZZ-001`) | `None` | `None` |
| `test_entity_state_machine` | `Test` | Add `max_unique_failures` (`WT_FUZZ_MAX_FAILURES`) and `shrink_on_failure` (`WT_FUZZ_SHRINK`) in `FuzzCampaignEnv`; `FailingSeedRecord` + `unique_failures` in `RegistryCommandFuzzer` / `MethodTableFuzzer`; mechanical failure-key normalizer + `ddmin` shrinker | `None` | Single leaf test binary |
| `tools/ci/run_nightly_fuzz.py` | `Tooling` | Pass `WT_FUZZ_MAX_FAILURES=10` in `burn`/`nightly`; add `--ledger`, multi-failure parser, `compute_failure_fingerprint()` (`NEW` / `KNOWN` / `REGRESSION`), and `--fail-on-known` toggle | `None` | `None` |
| `.github/workflows/nightly_fuzz.yml` | `CI` | Pass `--ledger tests/fuzz/bug_ledger.json`; optional GitHub Issue creation/comment only when `NEW` or `REGRESSION` fingerprints appear | `None` | `None` |

### 3. Mechanical Fingerprinting & Literal Interface Sketches (Google)

**How Failure Fingerprints Are Derived Without Pre-Defining Bug Types:**
- **`ShadowOracle` cross-commit key:** `<suite> | <verb> | <exec|undo> | <contract_or_checker> | <normalized_first_violation>`
  - Mechanical normalizer strips volatile instance data: single-quoted keys `'...'` → `'<key>'`, decimal/hex literals → `<N>`, and raw JSON payloads removed.
  - Example (`FUZZ-001` across two different seeds on `pipe_out_5`/`EntityId=50` vs. `pipe_out_4`/`EntityId=47` both normalize identically):
    ```text
    RegistryCommandFuzzer | MoveByEntityIds | exec | PartitionTransfer | PartitionTransfer('<key>' -> '<key>') left <N> EntityId(s) in both containers (first=<N>)
    ```
  - Two different commands hitting the same check (`MoveByTimeRange` vs. `MoveByEntityIds`) or `undo()` vs. `execute()` stay in **separate** buckets; repeat hits of the same bug across seeds collapse into **one** bucket with `duplicate_hits` incremented.
- **Google `FuzzTest` / ASan cross-commit key:** `<binary> | <Suite.Test> | <sanitizer_error_kind> | <top_3_src_function_names>`
  - Uses function names under `src/` (not hex addresses or line offsets) so fingerprints remain stable across ASLR runs and minor refactors.

```cpp
// MODIFY: tests/shared/stochastic/FuzzCampaignEnv.hpp
struct FuzzCampaignEnv {
    // ... existing fields ...
    /// Cap on distinct failure fingerprints collected before halting a campaign
    /// (`WT_FUZZ_MAX_FAILURES`; default 1 in smoke/single-seed, 10 in burn/nightly).
    std::optional<std::size_t> max_unique_failures;
    /// When true (`WT_FUZZ_SHRINK=1`), run delta-debugging on a failing seed's step
    /// sequence to emit a minimal reproducer trace alongside the raw failing trace.
    bool shrink_on_failure = false;
};

// MODIFY: tests/Entity/oracle_v2/RegistryCommandFuzzer.hpp (and analogous in MethodTableFuzzer.hpp)
struct FailingSeedRecord {
    std::string dedup_key;           // Mechanical (verb | exec/undo | contract | normalized_violation)
    std::uint64_t first_seed = 0;
    std::size_t failing_step = 0;
    std::size_t duplicate_hits = 1;  // Total seeds matching `dedup_key` across the campaign
    std::string failure_report;
    std::vector<std::string> failing_seed_swarm_commands;
    std::vector<std::string> failing_seed_trace;
    std::vector<std::string> minimized_trace; // Populated when `shrink_on_failure == true`
};

struct CommandFuzzConfig {
    // ... existing fields ...
    /// Stop once this many distinct `dedup_key` buckets have been recorded (1 = stop on first failure).
    std::size_t max_unique_failures = 1;
    bool shrink_on_failure = false;
};

struct CommandFuzzReport {
    // ... existing fields (first failure kept populated for backwards compatibility) ...
    std::vector<FailingSeedRecord> unique_failures;
};
```

```python
# MODIFY: tools/ci/run_nightly_fuzz.py
@dataclasses.dataclass(frozen=True)
class LedgerMatch:
    classification: str        # "NEW" | "KNOWN" | "REGRESSION"
    fingerprint: str           # Stable mechanical dedup key
    bug_id: str | None = None  # e.g. "FUZZ-001" when matched in tests/fuzz/bug_ledger.json
    duplicate_hits: int = 1


def compute_failure_fingerprint(
    stage: str,
    target_name: str,
    failure_text: str,
) -> str:
    """Derive a seed- and address-independent dedup key without pre-defined bug enums.

    - ShadowOracle: "<suite> | <verb> | <exec|undo> | <contract_or_checker> | <normalized_violation>"
    - FuzzTest/ASan: "<binary> | <Suite.Test> | <sanitizer_kind> | <top_3_src_functions>"
    """
    ...
```

### 4. Alternatives Considered & Exit Gate (`Phase N7`)
* **Alternatives Considered:**
  * *Selected:* In-process mechanical dedup bucketing (`WT_FUZZ_MAX_FAILURES`, default `1` in smoke / `10` in burn & nightly) + git-tracked `tests/fuzz/bug_ledger.json` + Markdown companion (`docs/developer/fuzz/fuzz_bug_ledger.md`) consumed directly by `run_nightly_fuzz.py`, paired with lowest-layer colocated Catch2 tests and `tests/fuzz/corpus/.../regression/` seeds. Eliminates bug shadowing in long `ShadowOracle` runs without log spam or pre-defined bug enums.
  * *Rejected:* Stopping unconditionally on the first failing seed in `burn`/`nightly` (observed locally: `FUZZ-001` aborted `RegistryCommandFuzzer` at `22 s`, preventing the remaining seeds from executing).
  * *Rejected:* Printing every failing seed without deduplication (floods logs with dozens of identical 64-step traces for one frequent bug).
  * *Rejected:* Hosting a full ClusterFuzz + GCS + Datastore stack (disproportionate operational overhead for a single-repo library).
* **Exit Gate (`Phase N7`):**
  1. Running `RegistryCommandFuzzer` with `WT_FUZZ_SEEDS=20000 WT_FUZZ_STEPS=64 WT_FUZZ_MAX_FAILURES=10` (with `FUZZ-001` still open, or under a synthetic injected fault) completes all `20,000` seeds, collapses repeat hits of the same normalized key into **one** `FailingSeedRecord` with `duplicate_hits > 1`, and surfaces any distinct second failure in the same run.
  2. Replaying `FUZZ-001` through `run_nightly_fuzz.py --ledger tests/fuzz/bug_ledger.json` computes the normalized fingerprint automatically and tags the failure as `KNOWN (FUZZ-001)` in `fuzz_summary.md` instead of `NEW`.
  3. Temporarily marking `FUZZ-001` as `fixed` in a unit test causes `run_nightly_fuzz.py` to flag `REGRESSION (FUZZ-001)`.
  4. Running `WT_FUZZ_SINGLE_SEED=4979340062091529452 WT_FUZZ_STEPS=48 WT_FUZZ_SWARM_FRACTION=0.70 WT_FUZZ_SHRINK=1` shrinks the 37-step trace to the minimal 2-step sequence (`RunTransformsV2Pipeline` → `MoveByEntityIds`).

---

## 3. Phase N8 (Future / Targeted) — Fixture Reuse for Low-`exec/s` GUI & ADS Harnesses

Once nightly summaries expose per-target `Runs / Wall Time`, the remaining bottleneck on deep targets will be **per-iteration setup cost** rather than budget allocation:
- **Candidates:** `fuzz_workspace_placement` and `fuzz_real_widget_roundtrip` (`tests/fuzz/integration/workspace/FuzzDockingHarness.{hpp,cpp}`), which currently instantiate a fresh `QMainWindow` + ADS `CDockManager` inside every fuzz iteration (`~5–30 exec/s`).
- **Direction:** Reuse a persistent process-scoped `FuzzDockingHarness` across iterations with an explicit `resetWorkspace()` teardown method (closing docks, clearing `EditorRegistry` and `SelectionContext`, resetting zone ratios) verified by a deterministic isolation test. Expected `10×–50×` throughput improvement without changing any `src/` production code.

---

## 4. Recommended Next Implementation Order

1. **`Phase N7` (Bug Ledger Deduplication & Trace Shrinking):** Pairs directly with Phases N5–N6 so nightly runs distinguish `NEW` vs `KNOWN` vs `REGRESSION` findings against `tests/fuzz/bug_ledger.json` and shrink long `ShadowOracle` traces automatically.
2. **`Phase N8` (Stateful Fixture Reuse):** Apply selectively to the slowest GUI/ADS targets (`fuzz_workspace_placement`, `fuzz_real_widget_roundtrip`).

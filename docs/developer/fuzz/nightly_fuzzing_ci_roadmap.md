# Nightly Stateful & Coverage-Guided Fuzzing CI Roadmap

> **Status:** Active (`Phases N1–N4` complete — see [Completed Phases Archive](nightly_fuzzing_ci_completed.md); `Phases N5–N8` proposed).  
> **Scope:** Evolves WhiskerToolbox's unified nightly fuzzing pipeline (`ShadowOracle` v2 + `25` Google `FuzzTest` binaries / `135` `FUZZ_TEST`s) from uniform time-slicing to **coverage-plateau early stopping**, **replay-all + prioritized deep mutation**, **automated corpus minimization**, and **fingerprint-deduplicated bug ledger & trace shrinking** — with zero `src/` production edits.  
> **Related Docs:** [Completed Phases (N1–N4)](nightly_fuzzing_ci_completed.md) · [Fuzz Bug Ledger](fuzz_bug_ledger.md) · [Fuzz Testing Overview](fuzzing.qmd) · [Workspace & EditorState Fuzz Roadmap](WORKSPACE_FUZZ_TESTING_ROADMAP.md) · [Entity Invariant Checker Reference](../DataManager/Entity/EntityInvariantChecker.qmd)

---

## 1. Completed Foundation & Active Architectural Invariants

The baseline pipeline (**Phases N1–N4**, archived in [nightly_fuzzing_ci_completed.md](nightly_fuzzing_ci_completed.md)) is live and verified locally (`28/28` smoke targets passing, zero `src/` edits):
- **Phase N1 (`FuzzCampaignEnv`):** `WT_FUZZ_*` campaign scaling, UTC date-rotating `base_seed`, and `< 0.5 s` single-seed pinpoint replay across `RegistryCommandFuzzer`, `DataObjectMethodTable`, and `CowViewIsolationVerifier`.
- **Phase N2 (`SwarmSubsetSampler`):** Deterministic per-seed Swarm Testing verb-subset selection and destructive-verb suppression (`DeleteData`, `DeleteByEntityIds`, `ClearLineDataAtTime`, `MonotonicTombstone` methods).
- **Phase N3 (`linux-clang-fuzz`, `fuzz_all`, `tools/ci/run_nightly_fuzz.py`):** SanitizerCoverage preset (`ENABLE_ORTOOLS=OFF`), fuzz-only CMake meta-target, dynamic `ctest -L fuzz` binary discovery, parallel execution with `--time_budget_type=total`, and persistent coverage/crash directories.
- **Phase N4 (`.github/workflows/nightly_fuzz.yml`):** Daily `06:00 UTC` + manual `workflow_dispatch` (`ubuntu-latest` or `self-hosted`) with two parallel jobs (`shadow-oracle-swarm` and `fuzztest-coverage-corpus`), corpus caching, and crash artifact upload.

**Invariants preserved by all remaining phases (`N5–N8`):**
1. **Test / Production Firewall:** Zero files under `src/` depend on fuzzing schedulers, telemetry schemas, or `WT_FUZZ_*` environment variables.
2. **Zero-Config Target Enrollment:** Newly added `add_fuzz_test(...)` targets enroll automatically via `ctest -L fuzz -N -V` without editing Python scripts or YAML workflows.
3. **vcpkg Abseil ASan Safety:** All FuzzTest invocations preserve `ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0:allow_user_poisoning=0` and `QT_QPA_PLATFORM=offscreen`.

---

## 2. Why Uniform Time-Slicing Breaks Down at Scale

With `25` FuzzTest binaries (`135` `FUZZ_TEST`s) plus multi-step `ShadowOracle` suites — and more widget/IO/transform targets being added — dividing wall-clock time equally across all targets wastes most of the nightly compute budget:

1. **Rapid saturation of round-trip IO & struct fuzzers:** Pure parsers and round-trip harnesses (`fuzz_csv_*`, `fuzz_state_data`, `fuzz_binary_*`) typically saturate reachable edge coverage within `15–45 s` (`25k–85k+` runs in `3 s` observed locally) and spend the rest of a `480 s` slot mutating dead ends.
2. **4-order-of-magnitude `exec/s` spread:** `fuzz_v2_parameter_io` runs at `~25,000+ exec/s`, while ADS/Qt integration harnesses (`fuzz_workspace_placement`, `fuzz_real_widget_roundtrip`) construct and tear down `QMainWindow` + `CDockManager` every iteration (`~5–30 exec/s`).
3. **Unbounded combinatorial targets need deep continuous sessions:** `ShadowOracle`, `fuzz_transform_pipeline`, `fuzz_workspace_file`, `fuzz_json_pipeline_resolver`, and `fuzz_real_widget_roundtrip` keep discovering new branches and multi-hop state interactions well past `10+` minutes.
4. **Corpus bloat from naive append-only caching:** In a single `3 s` local run, `fuzz_state_data` persisted `1,589` coverage files. Over weeks, unminimized corpora slow startup loading and compete for GitHub Actions' `10 GB` repo cache quota.

### Target Adaptive Execution Model (`Phases N5–N6`)

| Target Category | Examples | Nightly Replay | Nightly Mutation Allocation |
| :--- | :--- | :--- | :--- |
| **Fast-Saturating Round-Trip / Struct Fuzzers** | `fuzz_csv_*`, `fuzz_binary_*`, `fuzz_state_data`, `fuzz_auto_param_widget` | **Every night** (full saved corpus, `< 2 s`/binary) | Runs until **coverage plateau** (`~20–60 s`), then exits early and donates unused time to the shared pool |
| **Deep Combinatorial / Stateful Targets** | `ShadowOracle`, `fuzz_transform_pipeline`, `fuzz_workspace_file`, `fuzz_json_pipeline_resolver`, `fuzz_real_widget_roundtrip` | **Every night** | Absorbs reallocated pool budget (up to `--max-target-sec`) while edge coverage continues climbing |
| **Recently Changed Subsystems (`git diff`)** | Any target whose `src/` dependencies changed in the last `14` days | **Every night** | Priority-boosted to the front of the mutation queue with higher max budget |

---

## 3. Phase N5 — Coverage-Plateau Early Stopping & Shared Budget Pool

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:**
  * **`tools/ci/run_nightly_fuzz.py` (`Tooling / CI`):** Owns live FuzzTest stdout/stderr progress streaming, per-`FUZZ_TEST` plateau detection (`Edges covered` watermark + idle timer), graceful termination on saturation, and a shared stage-level time pool that reallocates unused seconds from saturated IO round-trip fuzzers to deeper targets.
* **Non-Goals / Forbidden Knowledge:**
  * **Zero** changes to `src/`, `tests/fuzz/*.cpp`, CMake presets, or Google FuzzTest internals.
  * Plateau early stopping **never** suppresses or masks a real crash, ASan error, timeout, or non-zero exit code: only an explicit runner-initiated `SIGTERM` after `plateau_window_sec` with `0` failing assertions is recorded as `status="PLATEAU_STOP" (ok=True)`.

### 2. Layering & Build-Graph Delta Table (LLVM)

| File / Target | Tier | Public Surface / Contract Delta | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*`, `tests/*` | `Tier 0–3` / `Test` | `None` | `None` | **Zero** C++ rebuild |
| `tools/ci/run_nightly_fuzz.py` | `Tooling` | Add `PlateauStopConfig`, streaming `Popen` monitor, per-`FUZZ_TEST` `--list_fuzz_tests` / `--fuzz=` runner mode, and shared `--total-fuzz-budget-sec` pool | `None` | `None` |
| `.github/workflows/nightly_fuzz.yml` | `CI` | Pass `--plateau-window-sec` and `--total-fuzz-budget-sec` in Job 2 | `None` | `None` |

### 3. Literal Interface & CLI Sketch (Google)

```python
# MODIFY: tools/ci/run_nightly_fuzz.py
@dataclasses.dataclass(frozen=True)
class PlateauStopConfig:
    """Stop mutating a FUZZ_TEST once edge coverage stops growing."""
    enabled: bool = True
    # Minimum mutation time before plateau detection can trigger (allows corpus warmup).
    min_warmup_sec: float = 15.0
    # Terminate early if Edges covered improves by < min_edge_gain over this idle window.
    plateau_window_sec: float = 60.0
    min_edge_gain: int = 1
    # Hard ceiling per individual FUZZ_TEST or binary regardless of ongoing edge gains.
    max_target_sec: int = 600
    # Shared wall-clock budget across all FuzzTest workers for the entire stage (0 = per-binary mode).
    total_stage_budget_sec: int = 3600


@dataclasses.dataclass
class TargetStopReason:
    # "completed" | "plateau_stop" | "stage_budget_exhausted" | "failed" | "timeout"
    reason: str
    edges_at_start: int
    edges_at_end: int
    time_to_last_edge_sec: float
    saved_budget_sec: float
```

**Multi-`FUZZ_TEST` Binary Subtlety (Handled Explicitly):**
A single binary like `fuzz_real_widget_roundtrip` hosts `13` distinct `FUZZ_TEST`s. In FuzzTest's live status output (`[*] Corpus size: 88 | Edges covered: 1374 | Fuzzing time: ...`), `Edges covered` resets whenever GoogleTest advances from `[ RUN      ] Suite.TestA` to `[ RUN      ] Suite.TestB`. If we sent `SIGTERM` to the whole process on `TestA`'s plateau, `TestB..TestM` would never run!

Therefore, when `--plateau-stop` is active, `run_nightly_fuzz.py` handles binaries cleanly in one of two ways:
1. **Per-`FUZZ_TEST` streaming (preferred):** Enumerate tests inside each binary via `<binary> --list_fuzz_tests` (already verified working without SEGV on Clang+ASan builds) and schedule `(binary, Suite.Test)` work items onto the worker pool with `--fuzz=<Suite.Test> --fuzz_for=<max_target_sec>s`. Each `FUZZ_TEST` gets its own independent warmup, plateau window, and graceful `SIGTERM` stop—so saturated round-trip tests exit in `~20 s` while complex tests in the same binary keep running.
2. **Per-binary fallback:** If `--list_fuzz_tests` fails for any target, fall back to binary-level `--fuzz_for=<sec>s --time_budget_type=total` without `SIGTERM` plateau cutoff.

**Shared Budget Pool Scheduling:**
- All `(binary, Suite.Test)` items enter a priority queue governed by a shared stage deadline (`t_deadline = t_start + total_stage_budget_sec`).
- Fast-saturating IO/struct tests (`fuzz_csv_*`, `fuzz_state_data`) hit `plateau_window_sec` early and finish in `20–45 s` instead of burning `480 s`, leaving the remaining shared budget for deep targets (`fuzz_transform_pipeline`, `fuzz_workspace_file`, `fuzz_real_widget_roundtrip`) to run for `5–15 min` each!
- Markdown summary reports `Stop Reason` (`plateau` vs `budget` vs `complete`), `Time to Last Edge`, and `Budget Saved (s)` per target.

### 4. Alternatives Considered & Exit Gate (`Phase N5`)
* **Alternatives Considered:**
  * *Selected:* Out-of-process stdout stream watcher + per-`FUZZ_TEST` `--fuzz=<Suite.Test>` scheduling in `tools/ci/run_nightly_fuzz.py`. Requires zero changes to Google FuzzTest or C++ targets and directly separates saturated round-trip tests from deep stateful targets within the same binary.
  * *Rejected:* Patching Google FuzzTest's `runtime.cc` to add a `--stop_after_plateau_sec` flag (creates a custom fork of a FetchContent dependency to maintain across upgrades).
  * *Rejected:* Static hand-tuned per-binary timeout tables (rots as new targets are added and cannot adapt when a previously saturated parser gains new code).
* **Exit Gate (`Phase N5`):**
  1. Running `run_nightly_fuzz.py --preset my-clang-release --stage fuzztest --plateau-window-sec 10 --min-warmup-sec 5 --max-target-sec 60 --fuzz-filter "fuzz_csv_point_roundtrip|fuzz_state_data"` terminates saturated targets automatically after `~15–20 s` with `Stop Reason = plateau_stop`, `ok = True`, and persisted corpus files intact.
  2. Injecting a synthetic crash before or after warmup still exits non-zero, writes the reproducer to `crashing/`, and is never misclassified as `plateau_stop`.
  3. Markdown summary displays `Edges`, `Time to Last Edge`, `Stop Reason`, and total `Saved Time` reallocated across the queue.

---

## 4. Phase N6 — Replay-All + Churn/Telemetry-Prioritized Mutation & Corpus Minimization

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:**
  * **`tools/ci/run_nightly_fuzz.py` (`Tooling / CI`):** Owns the two-pass nightly pipeline (Pass 1: universal corpus regression replay across 100% of binaries; Pass 2: prioritized mutation queue), the persistent telemetry ledger (`<corpus_dir>/telemetry.json`), `git log` churn-to-target mapping, and periodic corpus minimization via `FUZZTEST_MINIMIZE_TESTSUITE_DIR`.
* **Non-Goals / Forbidden Knowledge:**
  * Zero `src/` or `tests/` edits.
  * Telemetry is strictly advisory: deleting `telemetry.json` cleanly resets to uniform priority with zero failures.

### 2. Layering & Build-Graph Delta Table (LLVM)

| File / Target | Tier | Public Surface / Contract Delta | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `tools/ci/run_nightly_fuzz.py` | `Tooling` | Add `--replay-all`, `--telemetry-file`, `--churn-days`, `--minimize-corpus`, and UCB-style target priority ranker | `None` | `None` |
| `.github/workflows/nightly_fuzz.yml` | `CI` | Enable `--replay-all` every night and `--minimize-corpus` on Sundays (`github.event.schedule` / UTC weekday `== 6`) | `None` | `None` |

### 3. Literal Telemetry & Priority Scoring Sketch (Google)

```python
# PERSISTED: tests/fuzz/corpus/telemetry.json (cached alongside coverage corpora)
@dataclasses.dataclass
class FuzzTargetTelemetry:
    target_id: str                 # "<binary_name>::<Suite.Test>"
    last_mutated_utc: str          # ISO-8601 UTC timestamp
    total_mutations_sec: float
    edges_covered: int
    total_edges: int
    last_edge_gain: int            # Delta edges discovered in most recent mutation session
    consecutive_zero_gain_runs: int
    avg_execs_per_sec: float
    corpus_file_count: int


def compute_mutation_priority(
    telem: FuzzTargetTelemetry | None,
    *,
    git_churn_hit: bool,
    days_since_mutated: float,
    is_weekday_shard: bool,
) -> float:
    """Rank targets for Pass 2 deep mutation (higher = scheduled first & longer cap)."""
    if telem is None:
        return 100.0  # Brand-new target always gets first-night discovery budget
    churn_score = 40.0 if git_churn_hit else 0.0
    velocity_score = min(30.0, float(telem.last_edge_gain) * 1.5)
    staleness_score = min(25.0, days_since_mutated * 3.0)
    shard_score = 15.0 if is_weekday_shard else 0.0
    saturation_penalty = min(20.0, telem.consecutive_zero_gain_runs * 5.0)
    return churn_score + velocity_score + staleness_score + shard_score - saturation_penalty
```

**Three Capabilities Added in Phase N6:**
1. **Pass 1 — Universal Corpus Regression Replay (`--replay-all`):** Before mutating, run every discovered binary against its persisted `coverage/` and `regression/` corpora (`FUZZTEST_REPLAY=<coverage_dir>` / `--replay_corpus_for=inf`). Completes across all `25` binaries in `< 30 s` total and guarantees regression coverage even for targets that do not receive mutation time that night.
2. **Pass 2 — Priority-Ordered Mutation Queue (Churn + Velocity + Anti-Starvation):**
   - Inspects `git log --since="<churn_days> days ago" --name-only` and maps changed `src/` directories (via lightweight path-prefix rules or CMake link metadata) to affected fuzz binaries.
   - Scores every target with `compute_mutation_priority(...)`, then runs the queue top-down under Phase N5's **plateau early-stopping** and `--total-fuzz-budget-sec` shared pool.
   - Updates `telemetry.json` after each run so targets that keep discovering edges stay hot while saturated targets cool down gracefully to weekly rotation (`is_weekday_shard`).
3. **Periodic Corpus Minimization (`--minimize-corpus`):**
   - Uses FuzzTest's built-in `FUZZTEST_MINIMIZE_TESTSUITE_DIR` environment variable to collapse accumulated `coverage/` inputs (e.g., `1,589` raw inputs → `~80–150` minimal covering inputs) into a staging directory, atomically swaps it in if minimization succeeds with `rc == 0`, and preserves `crashing/` untouched.
   - Triggered automatically on Sundays in `.github/workflows/nightly_fuzz.yml` or whenever a binary exceeds `--minimize-threshold-files` (default `500`).

### 4. Exit Gate (`Phase N6`)
1. `--replay-all` replays persisted coverage inputs across all `25` binaries in `< 45 s` and fails immediately if any previously passing corpus input triggers a regression.
2. Modifying a file under `src/TransformsV2/` elevates `fuzz_v2_parameter_io` and `fuzz_transform_pipeline` to the top of the Pass 2 queue in `--dry-run-schedule` output.
3. `--minimize-corpus` reduces `fuzz_state_data`'s `1,589`-file corpus by `> 75%` while maintaining identical `Edges covered` on replay.

---

## 5. Phase N7 — Bug Ledger Deduplication, Fingerprinting, & On-Demand Trace Shrinking

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tier:**
  * **`tests/fuzz/bug_ledger.json` & `docs/developer/fuzz/fuzz_bug_ledger.md` (`Test / Docs`):** Version-controlled registry of all fuzz-discovered bugs (`FUZZ-NNN`), trigger conditions, fingerprints, and links to permanent seed-independent regression artifacts (lowest-layer colocated Catch2 unit tests for API/contract bugs, committed `tests/fuzz/corpus/<binary>/<Suite.Test>/regression/` inputs for malformed byte/numeric FuzzTest findings, or subsystem integration tests / serialized `CommandSequenceDescriptor` JSON for irreducible multi-command sequences). Seeded with `FUZZ-001`.
  * **`tools/ci/run_nightly_fuzz.py` (`Tooling / CI`):** Computes stable failure fingerprints from `ShadowOracle` contract violations and `FuzzTest`/ASan stack traces, compares against `tests/fuzz/bug_ledger.json`, and classifies every failure in the JSON/Markdown report as `NEW`, `KNOWN (FUZZ-NNN)`, or `REGRESSION (FUZZ-NNN)`.
  * **`tests/Entity/oracle_v2/` (`Test`):** Optional on-demand delta-debugging (`ddmin`) trace shrinker (`WT_FUZZ_SHRINK=1`) that reduces a failing `32–80`-step `ShadowOracle` trace to a minimal `2–4`-step command/method sequence before printing the reproducer.
* **Non-Goals / Forbidden Knowledge:**
  * **Zero** `src/` edits or test-ledger dependencies inside production libraries.
  * Raw seeds are never treated as long-term regression suites: every `fixed` ledger entry must link a seed-independent regression artifact (colocated unit test, `FuzzTest` `regression/` corpus seed, or subsystem integration test—avoiding a monolithic `KnownBugsRegression.test.cpp` catch-all).

### 2. Layering & Build-Graph Delta Table (LLVM)

| File / Target | Tier | Public Surface / Contract Delta | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*` | `Tier 0–3` | `None` | `None` | **Zero** production rebuild |
| `tests/fuzz/bug_ledger.json` | `Test` | Machine-readable bug ledger schema (seeded with `FUZZ-001`) | `None` | `None` |
| `tools/ci/run_nightly_fuzz.py` | `Tooling` | Add `--ledger`, failure fingerprinter (`NEW` / `KNOWN` / `REGRESSION`), and `--fail-on-known` toggle | `None` | `None` |
| `test_entity_state_machine` | `Test` | Add `WT_FUZZ_SHRINK` flag in `FuzzCampaignEnv` + `ddmin` step shrinker on failing seeds | `None` | Single leaf test binary |
| `.github/workflows/nightly_fuzz.yml` | `CI` | Optional GitHub Issue creation/comment when `NEW` or `REGRESSION` fingerprints appear | `None` | `None` |

### 3. Literal Fingerprint & Shrinker Interface Sketch (Google)

```python
# MODIFY: tools/ci/run_nightly_fuzz.py
@dataclasses.dataclass(frozen=True)
class LedgerMatch:
    classification: str        # "NEW" | "KNOWN" | "REGRESSION"
    fingerprint: str           # Stable normalized dedup key
    bug_id: str | None = None  # e.g. "FUZZ-001" when matched in tests/fuzz/bug_ledger.json


def compute_failure_fingerprint(result: SuiteResult) -> str:
    """Derive a seed- and address-independent dedup key from a failing SuiteResult.

    - ShadowOracle: "<suite>::<verb>::<contract_bucket>::<normalized_violation>"
    - FuzzTest/ASan: "<binary>::<Suite.Test>::<sanitizer_kind>::<top_3_src_frames>"
    """
    ...
```

```cpp
// MODIFY: tests/shared/stochastic/FuzzCampaignEnv.hpp
struct FuzzCampaignEnv {
    // ... existing fields ...
    /// When true (`WT_FUZZ_SHRINK=1`), run delta-debugging on a failing seed's step
    /// sequence to emit a minimal reproducer trace alongside the raw failing trace.
    bool shrink_on_failure = false;
};
```

### 4. Alternatives Considered & Exit Gate (`Phase N7`)
* **Alternatives Considered:**
  * *Selected:* Lightweight git-tracked `tests/fuzz/bug_ledger.json` + Markdown companion (`docs/developer/fuzz/fuzz_bug_ledger.md`) consumed directly by `run_nightly_fuzz.py`, paired with lowest-layer colocated Catch2 tests (for cross-platform API/contract bugs) and `tests/fuzz/corpus/.../regression/` seeds (for malformed binary/parser FuzzTest inputs). Zero external infrastructure, directly readable by developers and AI agents, and immune to 30-day CI artifact expiry.
  * *Rejected:* Hosting a full ClusterFuzz + GCS + Datastore stack (massive operational overhead for a single-repo research/analysis library).
* **Exit Gate (`Phase N7`):**
  1. Replaying `FUZZ-001` through `run_nightly_fuzz.py --ledger tests/fuzz/bug_ledger.json` tags the failure as `KNOWN (FUZZ-001)` in `fuzz_summary.md` instead of `NEW`.
  2. Temporarily marking `FUZZ-001` as `fixed` in a unit test causes `run_nightly_fuzz.py` to flag `REGRESSION (FUZZ-001)`.
  3. Running `WT_FUZZ_SINGLE_SEED=4979340062091529452 WT_FUZZ_STEPS=48 WT_FUZZ_SWARM_FRACTION=0.70 WT_FUZZ_SHRINK=1` shrinks the 37-step trace to the minimal 2-step sequence (`RunTransformsV2Pipeline` → `MoveByEntityIds`).

---

## 6. Phase N8 (Future / Targeted) — Fixture Reuse for Low-`exec/s` GUI & ADS Harnesses

Once Phases N5–N6 expose per-target `avg_execs_per_sec` in `telemetry.json`, the remaining bottleneck on deep targets will be **per-iteration setup cost** rather than budget allocation:
- **Candidates:** `fuzz_workspace_placement` and `fuzz_real_widget_roundtrip` (`tests/fuzz/integration/workspace/FuzzDockingHarness.{hpp,cpp}`), which currently instantiate a fresh `QMainWindow` + ADS `CDockManager` inside every fuzz iteration (`~5–30 exec/s`).
- **Direction:** Reuse a persistent process-scoped `FuzzDockingHarness` across iterations with an explicit `resetWorkspace()` teardown method (closing docks, clearing `EditorRegistry` and `SelectionContext`, resetting zone ratios) verified by a deterministic isolation test. Expected `10×–50×` throughput improvement without changing any `src/` production code.

---

## 7. Recommended Next Implementation Order

1. **`Phase N5` (Plateau Early Stopping + Shared Budget Pool):** Immediate highest ROI — cleanly distinguishes fast-saturating IO/struct round-trip fuzzers from deep combinatorial targets (`fuzz_transform_pipeline`, `fuzz_workspace_file`, `fuzz_real_widget_roundtrip`) with zero manual tier maintenance.
2. **`Phase N7` (Bug Ledger Deduplication & Trace Shrinking):** Pairs naturally with N5 so nightly runs distinguish `NEW` vs `KNOWN` vs `REGRESSION` findings and shrink long `ShadowOracle` traces automatically.
3. **`Phase N6` (Replay-All + Churn/Telemetry Priority + Weekly Minimization):** Ensures 100% nightly regression coverage as the suite grows past `50+` binaries while keeping GitHub Actions' corpus cache compact and focused on recently changed code.
4. **`Phase N8` (Stateful Fixture Reuse):** Apply selectively to the slowest GUI/ADS targets identified by Phase N6's `avg_execs_per_sec` telemetry.

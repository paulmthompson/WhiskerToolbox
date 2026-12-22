# Nightly Stateful & Coverage-Guided Fuzzing CI Roadmap

> **Status:** Active (`Phases N1–N5` complete — see [Completed Phases Archive](nightly_fuzzing_ci_completed.md); `Phases N6–N8` proposed).  
> **Scope:** Evolves WhiskerToolbox's unified nightly fuzzing pipeline (`ShadowOracle` v2 + `25` Google `FuzzTest` binaries / `135` `FUZZ_TEST`s, now with coverage-plateau early stopping) to add **universal corpus regression replay**, **weekly/threshold corpus minimization**, and **fingerprint-deduplicated bug ledger & trace shrinking** — with zero `src/` production edits.  
> **Related Docs:** [Completed Phases (N1–N5)](nightly_fuzzing_ci_completed.md) · [Fuzz Bug Ledger](fuzz_bug_ledger.md) · [Fuzz Testing Overview](fuzzing.qmd) · [Workspace & EditorState Fuzz Roadmap](WORKSPACE_FUZZ_TESTING_ROADMAP.md) · [Entity Invariant Checker Reference](../DataManager/Entity/EntityInvariantChecker.qmd)

---

## 1. Completed Foundation & Active Architectural Invariants

The baseline and plateau-stopping pipeline (**Phases N1–N5**, archived in [nightly_fuzzing_ci_completed.md](nightly_fuzzing_ci_completed.md)) is live and verified locally (`zero src/ edits`):
- **Phase N1 (`FuzzCampaignEnv`):** `WT_FUZZ_*` campaign scaling, UTC date-rotating `base_seed`, and `< 0.5 s` single-seed pinpoint replay across `RegistryCommandFuzzer`, `DataObjectMethodTable`, and `CowViewIsolationVerifier`.
- **Phase N2 (`SwarmSubsetSampler`):** Deterministic per-seed Swarm Testing verb-subset selection and destructive-verb suppression (`DeleteData`, `DeleteByEntityIds`, `ClearLineDataAtTime`, `MonotonicTombstone` methods).
- **Phase N3 (`linux-clang-fuzz`, `fuzz_all`, `tools/ci/run_nightly_fuzz.py`):** SanitizerCoverage preset (`ENABLE_ORTOOLS=OFF`), fuzz-only CMake meta-target, dynamic `ctest -L fuzz` binary discovery, parallel execution, and persistent coverage/crash directories.
- **Phase N4 (`.github/workflows/nightly_fuzz.yml`):** Daily `06:00 UTC` + manual `workflow_dispatch` (`ubuntu-latest` or `self-hosted`) with two parallel jobs (`shadow-oracle-swarm` and `fuzztest-coverage-corpus`), corpus caching, and crash artifact upload.
- **Phase N5 (Plateau Early Stopping & Shared Budget Pool):** Per-`FUZZ_TEST` `--list_fuzz_tests` round-robin scheduling, bounded-batch live `Edges covered` streaming, graceful `SIGTERM` saturation stops, and shared stage wall-clock budget reallocation (`burn` / `nightly` default).

**Invariants preserved by all remaining phases (`N6–N8`):**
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

| Target Category | Examples | Nightly Replay (`Phase N6`) | Nightly Mutation Allocation (`Phase N5` + Daily Rotation) |
| :--- | :--- | :--- | :--- |
| **Fast-Saturating Round-Trip / Struct Fuzzers** | `fuzz_csv_*`, `fuzz_binary_*`, `fuzz_state_data`, `fuzz_auto_param_widget` | **Every night** (minimized saved corpus, `< 2 s`/binary) | Runs until **coverage plateau** (`~7–45 s`), then exits early and donates unused time to the shared pool |
| **Deep Combinatorial / Stateful Targets** | `ShadowOracle`, `fuzz_transform_pipeline`, `fuzz_workspace_file`, `fuzz_json_pipeline_resolver`, `fuzz_real_widget_roundtrip` | **Every night** | Absorbs reallocated pool budget (up to `--max-target-sec`) while edge coverage continues climbing; daily queue offset (`day_of_year % N`) prevents tail starvation on shorter `burn` runs |

---

## 3. Phase N6 — Universal Corpus Regression Replay & Weekly Corpus Minimization

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:**
  * **`tools/ci/run_nightly_fuzz.py` (`Tooling / CI`):** Owns the two-pass FuzzTest lifecycle:
    1. **Pass 1 — Universal Corpus Regression Replay (`--replay-all` / `--replay-only`):** Replays every persisted `coverage/` + `regression/` corpus across 100% of discovered fuzz binaries via `--replay_corpus_for=inf --corpus_database=<corpus_dir>`.
    2. **Pass 2 — Weekly / Threshold-Triggered Corpus Minimization (`--minimize-corpus`):** Uses FuzzTest's built-in `FUZZTEST_MINIMIZE_TESTSUITE_DIR` into a staging directory with atomic swap to collapse redundant coverage files into a minimal edge-preserving corpus.
    3. **Zero-State Daily Rotation:** Shifts the round-robin binary queue starting offset by `day_of_year % len(binaries)` so shorter shared-pool runs (`--profile burn`) cover all binaries fairly across the week with zero persisted scheduler state.
* **Non-Goals / Forbidden Knowledge:**
  * Zero `src/` or `tests/` edits.
  * **Explicitly out of scope at current scale (`25` binaries):** `git log` churn-to-target path-mapping heuristics and persisted `telemetry.json` multi-armed bandit schedulers. Phase N5's plateau early stopping already reallocates compute automatically from fast-saturating IO fuzzers to deep targets without maintaining brittle path-to-target tables or scheduler state.

### 2. Layering & Build-Graph Delta Table (LLVM)

| File / Target | Tier | Public Surface / Contract Delta | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*`, `tests/*` | `Tier 0–3` / `Test` | `None` | `None` | **Zero** C++ rebuild |
| `tools/ci/run_nightly_fuzz.py` | `Tooling` | Add `--replay-all`, `--replay-only`, `--minimize-corpus`, `--minimize-threshold-files`, atomic corpus-swap helper, and `day_of_year % N` queue offset | `None` | `None` |
| `.github/workflows/nightly_fuzz.yml` | `CI` | Enable `--replay-all` every night and `--minimize-corpus` automatically on Sundays (UTC weekday `== 6`) | `None` | `None` |

### 3. Literal Interface & CLI Sketch (Google)

```python
# MODIFY: tools/ci/run_nightly_fuzz.py
@dataclasses.dataclass(frozen=True)
class CorpusMaintenanceConfig:
    replay_before_mutate: bool = False      # --replay-all: Pass 1 regression replay across all binaries
    replay_only: bool = False               # --replay-only: fast standalone regression sweep (no mutation)
    minimize_corpus: bool = False           # --minimize-corpus: run FUZZTEST_MINIMIZE_TESTSUITE_DIR pass
    minimize_threshold_files: int = 500     # Auto-minimize any test whose coverage/ exceeds this file count
    rotate_queue_by_day: bool = True        # Offset round-robin binary order by utc_day_of_year % len(binaries)


def run_corpus_replay_pass(
    specs: list[FuzzBinarySpec],
    *,
    corpus_dir: pathlib.Path,
    jobs: int,
    fail_fast: bool,
) -> list[SuiteResult]:
    """Replay persisted coverage + regression corpora across 100% of binaries in parallel.

    Invokes `<binary> --replay_corpus_for=inf --corpus_database=<corpus_dir>` (one process
    per binary, reading Phase N5's native `<corpus>/<binary>/<Suite.Test>/{coverage,regression}`
    layout). Fails immediately if any historical corpus input triggers a regression.
    """
    ...


def minimize_test_coverage_corpus(
    item: FuzzWorkItem,
    *,
    corpus_dir: pathlib.Path,
) -> tuple[int, int]:
    """Collapse `<corpus>/<binary>/<Suite.Test>/coverage` via FUZZTEST_MINIMIZE_TESTSUITE_DIR.

    Writes minimized inputs into a temporary sibling staging directory (`FUZZTEST_TESTSUITE_OUT_DIR`),
    then atomically swaps it over `coverage/` only when exit code == 0 and staging is non-empty.
    Never touches `crashing/` or `regression/`. Returns `(files_before, files_after)`.
    """
    ...
```

### 4. Alternatives Considered & Exit Gate (`Phase N6`)
* **Alternatives Considered:**
  * *Selected:* Replay-all (`--replay_corpus_for=inf`) + weekly/threshold `FUZZTEST_MINIMIZE_TESTSUITE_DIR` minimization + 1-line `day_of_year % N` queue rotation. Zero external state files, zero path-mapping maintenance, directly solves corpus bloat (`1,589` files in `3 s` on `fuzz_state_data`) and guarantees 100% nightly regression replay.
  * *Deferred / Rejected for current scale:* `git diff` churn-to-target priority mapping and `telemetry.json` UCB bandit scheduling (hand-maintained path rules drift as libraries move, low-level headers fan out broadly, and Phase N5's plateau early stopping already lets all `25` binaries fit inside a single `60 min` nightly window). Revisit only if the fuzz suite grows past `~100+` binaries.
* **Exit Gate (`Phase N6`):**
  1. `run_nightly_fuzz.py --preset my-clang-release --stage fuzztest --replay-only --corpus-dir <dir>` replays persisted corpora across all `25` binaries in `< 45 s` and exits non-zero if any previously passing corpus input triggers a regression.
  2. `--minimize-corpus` reduces a bloated `fuzz_state_data` coverage directory (`> 500` files) by `> 75%` while preserving identical `Edges covered` on subsequent replay and leaving `crashing/` and `regression/` untouched.
  3. On a failed or interrupted minimization subprocess, the original `coverage/` directory remains completely intact (atomic swap safety).

---

## 4. Phase N7 — Bug Ledger Deduplication, Fingerprinting, & On-Demand Trace Shrinking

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

## 5. Phase N8 (Future / Targeted) — Fixture Reuse for Low-`exec/s` GUI & ADS Harnesses

Once nightly summaries expose per-target `Runs / Wall Time`, the remaining bottleneck on deep targets will be **per-iteration setup cost** rather than budget allocation:
- **Candidates:** `fuzz_workspace_placement` and `fuzz_real_widget_roundtrip` (`tests/fuzz/integration/workspace/FuzzDockingHarness.{hpp,cpp}`), which currently instantiate a fresh `QMainWindow` + ADS `CDockManager` inside every fuzz iteration (`~5–30 exec/s`).
- **Direction:** Reuse a persistent process-scoped `FuzzDockingHarness` across iterations with an explicit `resetWorkspace()` teardown method (closing docks, clearing `EditorRegistry` and `SelectionContext`, resetting zone ratios) verified by a deterministic isolation test. Expected `10×–50×` throughput improvement without changing any `src/` production code.

---

## 6. Recommended Next Implementation Order

1. **`Phase N6` (Universal Replay-All + Weekly/Threshold Corpus Minimization):** Immediately locks in 100% nightly corpus regression coverage and prevents corpus bloat from saturating GitHub Actions' `10 GB` cache quota.
2. **`Phase N7` (Bug Ledger Deduplication & Trace Shrinking):** Pairs directly with Phases N5–N6 so nightly runs distinguish `NEW` vs `KNOWN` vs `REGRESSION` findings against `tests/fuzz/bug_ledger.json` and shrink long `ShadowOracle` traces automatically.
3. **`Phase N8` (Stateful Fixture Reuse):** Apply selectively to the slowest GUI/ADS targets (`fuzz_workspace_placement`, `fuzz_real_widget_roundtrip`).

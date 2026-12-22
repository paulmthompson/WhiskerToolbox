# Nightly Stateful & Coverage-Guided Fuzzing CI Roadmap

> **Status:** Active (`Phases N1–N6` complete — see [Completed Phases Archive](nightly_fuzzing_ci_completed.md); `Phases N7–N8` proposed).  
> **Scope:** Completes WhiskerToolbox's unified nightly fuzzing pipeline (`ShadowOracle` v2 + `25` Google `FuzzTest` binaries / `135` `FUZZ_TEST`s, now with plateau early stopping, universal corpus replay, and automated corpus minimization) with **fingerprint-deduplicated bug ledger & trace shrinking** (`Phase N7`) and **stateful fixture reuse for low-`exec/s` GUI harnesses** (`Phase N8`) — with zero `src/` production edits.  
> **Related Docs:** [Completed Phases (N1–N6)](nightly_fuzzing_ci_completed.md) · [Fuzz Bug Ledger](fuzz_bug_ledger.md) · [Fuzz Testing Overview](fuzzing.qmd) · [Workspace & EditorState Fuzz Roadmap](WORKSPACE_FUZZ_TESTING_ROADMAP.md) · [Entity Invariant Checker Reference](../DataManager/Entity/EntityInvariantChecker.qmd)

---

## 1. Completed Foundation & Active Architectural Invariants

The core campaign, plateau-stopping, and corpus-maintenance pipeline (**Phases N1–N6**, archived in [nightly_fuzzing_ci_completed.md](nightly_fuzzing_ci_completed.md)) is live and verified locally (`zero src/ edits`):
- **Phase N1 (`FuzzCampaignEnv`):** `WT_FUZZ_*` campaign scaling, UTC date-rotating `base_seed`, and `< 0.5 s` single-seed pinpoint replay across `RegistryCommandFuzzer`, `DataObjectMethodTable`, and `CowViewIsolationVerifier`.
- **Phase N2 (`SwarmSubsetSampler`):** Deterministic per-seed Swarm Testing verb-subset selection and destructive-verb suppression (`DeleteData`, `DeleteByEntityIds`, `ClearLineDataAtTime`, `MonotonicTombstone` methods).
- **Phase N3 (`linux-clang-fuzz`, `fuzz_all`, `tools/ci/run_nightly_fuzz.py`):** SanitizerCoverage preset (`ENABLE_ORTOOLS=OFF`), fuzz-only CMake meta-target, dynamic `ctest -L fuzz` binary discovery, parallel execution, and persistent coverage/crash directories.
- **Phase N4 (`.github/workflows/nightly_fuzz.yml`):** Daily `06:00 UTC` + manual `workflow_dispatch` (`ubuntu-latest` or `self-hosted`) with two parallel jobs (`shadow-oracle-swarm` and `fuzztest-coverage-corpus`), corpus caching, and crash artifact upload.
- **Phase N5 (Plateau Early Stopping & Shared Budget Pool):** Per-`FUZZ_TEST` `--list_fuzz_tests` round-robin scheduling, bounded-batch live `Edges covered` streaming, graceful `SIGTERM` saturation stops, and shared stage wall-clock budget reallocation (`burn` / `nightly` default).
- **Phase N6 (Universal Corpus Replay & Weekly/Threshold Minimization):** Parallel `--replay_corpus_for=inf` regression pass across all `25` binaries (`--replay-all` / `--replay-only`), atomic `FUZZTEST_MINIMIZE_TESTSUITE_DIR` minimization (`--minimize-corpus`, `--minimize-threshold-files 500`), and zero-state `day_of_year % N` queue rotation. *(Churn-based path mapping and `telemetry.json` bandit scheduling were intentionally deferred unless the suite grows past `~100+` binaries.)*

**Invariants preserved by all remaining phases (`N7–N8`):**
1. **Test / Production Firewall:** Zero files under `src/` depend on fuzzing schedulers, telemetry schemas, or `WT_FUZZ_*` environment variables.
2. **Zero-Config Target Enrollment:** Newly added `add_fuzz_test(...)` targets enroll automatically via `ctest -L fuzz -N -V` without editing Python scripts or YAML workflows.
3. **vcpkg Abseil ASan Safety:** All FuzzTest invocations preserve `ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0:allow_user_poisoning=0` and `QT_QPA_PLATFORM=offscreen`.

---

## 2. Phase N7 — Bug Ledger Deduplication, Fingerprinting, & On-Demand Trace Shrinking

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

## 3. Phase N8 (Future / Targeted) — Fixture Reuse for Low-`exec/s` GUI & ADS Harnesses

Once nightly summaries expose per-target `Runs / Wall Time`, the remaining bottleneck on deep targets will be **per-iteration setup cost** rather than budget allocation:
- **Candidates:** `fuzz_workspace_placement` and `fuzz_real_widget_roundtrip` (`tests/fuzz/integration/workspace/FuzzDockingHarness.{hpp,cpp}`), which currently instantiate a fresh `QMainWindow` + ADS `CDockManager` inside every fuzz iteration (`~5–30 exec/s`).
- **Direction:** Reuse a persistent process-scoped `FuzzDockingHarness` across iterations with an explicit `resetWorkspace()` teardown method (closing docks, clearing `EditorRegistry` and `SelectionContext`, resetting zone ratios) verified by a deterministic isolation test. Expected `10×–50×` throughput improvement without changing any `src/` production code.

---

## 4. Recommended Next Implementation Order

1. **`Phase N7` (Bug Ledger Deduplication & Trace Shrinking):** Pairs directly with Phases N5–N6 so nightly runs distinguish `NEW` vs `KNOWN` vs `REGRESSION` findings against `tests/fuzz/bug_ledger.json` and shrink long `ShadowOracle` traces automatically.
2. **`Phase N8` (Stateful Fixture Reuse):** Apply selectively to the slowest GUI/ADS targets (`fuzz_workspace_placement`, `fuzz_real_widget_roundtrip`).

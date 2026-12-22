# Nightly Stateful & Coverage-Guided Fuzzing CI — Completed Phases (N1–N7a)

> **Status:** Completed (`2026-12-22`).  
> **Active Roadmap (Remaining Phases N7b–N8):** [Nightly Stateful & Coverage-Guided Fuzzing CI Roadmap](nightly_fuzzing_ci_roadmap.md)  
> **Related Docs:** [Fuzz Bug Ledger](fuzz_bug_ledger.md) · [Fuzz Testing Overview](fuzzing.qmd) · [Workspace & EditorState Fuzz Roadmap](WORKSPACE_FUZZ_TESTING_ROADMAP.md) · [Entity Invariant Checker Reference](../DataManager/Entity/EntityInvariantChecker.qmd)

This document archives the completed design, implementation inventory, verification receipts, and initial bug discoveries for **Phases N1–N7a** of the nightly fuzzing CI pipeline. All completed phases were delivered with **zero `src/` production edits**, preserving WhiskerToolbox's Test/Production Firewall and 4-tier library layering.

---

## 1. Completed Phase Summary

| Phase | Scope | Key Files Delivered | Verification Status |
| :--- | :--- | :--- | :---: |
| **Phase N1** | `WT_FUZZ_*` campaign scaling, UTC date-rotating `base_seed`, & instant `WT_FUZZ_SINGLE_SEED` replay | `tests/shared/stochastic/FuzzCampaignEnv.{hpp,cpp}`, `RegistryCommandFuzzer.test.cpp`, `DataObjectMethodTable.test.cpp`, `CowViewIsolationVerifier.test.cpp`, `MethodTableFuzzer.cpp` | ✅ Verified (`0.36 s` single-seed replay; `22/22` default `ShadowOracle` tests pass) |
| **Phase N2** | Deterministic per-seed Swarm Testing (`SwarmSubsetSampler`) & destructive-verb suppression | `tests/shared/stochastic/SwarmSubsetSampler.{hpp,cpp}`, `CommandFuzzCatalog.{hpp,cpp}`, `RegistryCommandFuzzer.{hpp,cpp}`, `MethodTableFuzzer.{hpp,cpp}`, `tests/Entity/CMakeLists.txt` | ✅ Verified (`0.83 s` / `0.89 s` `< 1.5 s` budgets intact; caught real multi-hop `EntityId` aliasing bug on first 2k-seed run) |
| **Phase N3** | `linux-clang-fuzz` preset, `fuzz_all` meta-target, & unified Python campaign runner | `CMakePresets.json`, `tests/fuzz/CMakeLists.txt`, `tools/ci/run_nightly_fuzz.py`, `.gitignore` (`!tools/ci/`) | ✅ Verified (`28/28` smoke targets pass in `65.6 s`; continuous corpus persistence verified) |
| **Phase N4** | Two-job scheduled & manual GitHub Actions workflow (`ubuntu-latest` + `self-hosted`) | `.github/workflows/nightly_fuzz.yml` | ✅ Verified (YAML/JSON/Python syntax & runner contract validated) |
| **Phase N5** | Coverage-plateau early stopping (`SIGTERM` via FuzzTest `HandleTermination`), per-`FUZZ_TEST` round-robin scheduling, & shared stage budget pool | `tools/ci/run_nightly_fuzz.py`, `.github/workflows/nightly_fuzz.yml` | ✅ Verified (`4/4` live IO/struct targets plateau-stopped in `7.0–7.5 s`, saving `150.6 s` with 0 edge loss; crash & deadline self-tests pass) |
| **Phase N6** | Universal corpus regression replay (`--replay-all` / `--replay-only`), atomic `FUZZTEST_MINIMIZE_TESTSUITE_DIR` minimization, & zero-state daily queue rotation | `tools/ci/run_nightly_fuzz.py`, `.github/workflows/nightly_fuzz.yml` | ✅ Verified (`25/25` binaries replayed `560` inputs in `58.3 s`; minimization shrank `560 -> 91` files (`-83.8%`, `0.49 MB -> 0.09 MB`); atomic-swap safety self-test passed) |
| **Phase N7a** | In-process deduplicated multi-failure collection (`WT_FUZZ_MAX_FAILURES`), mechanical failure-key normalization, & multi-failure Markdown reporting | `tests/shared/stochastic/FuzzCampaignEnv.{hpp,cpp}`, `RegistryCommandFuzzer.{hpp,cpp,test.cpp}`, `MethodTableFuzzer.{hpp,cpp}`, `DataObjectMethodTable.test.cpp`, `CowViewIsolationVerifier.test.cpp`, `tools/ci/run_nightly_fuzz.py` | ✅ Verified (`20,000`-seed `RegistryCommandFuzzer` completed all seeds, collapsing `7` `FUZZ-001` hits into `1` unique bucket; `0` other distinct failures; `0` clang-tidy warnings) |

---

## 2. Implementation Details by Phase

### Phase N1 — Environment-Driven Campaign Scaling & Single-Seed Replay
- **`tests/shared/stochastic/FuzzCampaignEnv.{hpp,cpp}`:** Parses optional `WT_FUZZ_SEEDS`, `WT_FUZZ_STEPS`, `WT_FUZZ_BASE_SEED` (decimal, `0x`-hex, or `"date"` for SplitMix64 UTC `YYYYMMDD` hash mixed with a per-suite salt), `WT_FUZZ_SINGLE_SEED` (forces `num_seeds = 1`, `base_seed = value`, `max_threads = 1`), `WT_FUZZ_SWARM_FRACTION`, and `WT_FUZZ_THREADS`.
- **Auditability banner:** When any override is active, each suite emits a single-line `[WT_FUZZ]` banner with resolved seeds, steps, hex/decimal `base_seed`, swarm fraction, and thread count. Default PR runs with unset environment variables emit no extra output and retain 100% deterministic `1,000`-seed behavior and `< 1.5 s` latency gates.
- **Single-seed determinism fix (`MethodTableFuzzer.cpp`):** Changed initial discrete family selection from `s % kDiscreteFamilies.size()` (loop-offset dependent) to `static_cast<std::size_t>(seed % kDiscreteFamilies.size())` so `WT_FUZZ_SINGLE_SEED=<failing_seed>` reproduces the exact workspace families of a multi-seed failure.

### Phase N2 — Swarm Testing (`SwarmSubsetSampler`)
- **`tests/shared/stochastic/SwarmSubsetSampler.{hpp,cpp}`:** Implements Groce et al. (ISSTA 2012) Swarm Testing seeded deterministically from the per-seed `std::mt19937_64` stream (`selectSwarmVerbIndices`), with `std::span<std::uint8_t const>` and `std::span<bool const>` destructive-mask overloads.
- **Destructive-verb classification (test-only sidecar):**
  - `CommandFuzzCatalog`: added `bool is_destructive = false` to `CommandFuzzSpec`, marking `DeleteData`, `DeleteByEntityIds`, and `ClearLineDataAtTime`.
  - `MethodTableFuzzer`: derives its destructive mask declaratively from `DataObjectMethodEntry::declared_contract == IdentityContract::MonotonicTombstone`.
- **Failure diagnostics:** Both `CommandFuzzReport` and `MethodFuzzRunReport` record `swarm_seeds_executed` and print `Active swarm (K/N ...): [...]` above the failing step trace.

### Phase N3 — `linux-clang-fuzz` Preset, `fuzz_all` Meta-Target, & Unified Runner
- **`CMakePresets.json`:** Added `linux-clang-fuzz` configure/build/test presets inheriting `linux-base` + `clang-release-base` (`binaryDir: out/build/Clang/Fuzz`) with `enableAddressSanitizer=ON`, `ENABLE_FUZZ_TESTING=ON`, `ENABLE_FUZZ_COVERAGE=ON`, and `ENABLE_ORTOOLS=OFF`.
- **`tests/fuzz/CMakeLists.txt`:** Added `add_custom_target(fuzz_all)` wired into `add_fuzz_test()`, allowing CI and local fuzz builds to compile only the `25` FuzzTest binaries without building the GUI application or unrelated Catch2 unit tests.
- **`tools/ci/run_nightly_fuzz.py`** (tracked via `!tools/ci/` in `.gitignore`):
  - **Dynamic discovery:** Discovers all `LABELS=fuzz` targets via `ctest --preset <preset> -L fuzz -N -V` (currently `25` binaries / `135` `FUZZ_TEST`s) so new `add_fuzz_test(...)` targets enroll automatically.
  - **Per-binary total budget + parallel execution:** Invokes FuzzTest binaries in parallel (`--fuzz-jobs`, default `min(cpus, 4)`) with `--fuzz_for=<sec>s --time_budget_type=total --corpus_database=<dir>`.
  - **In-process corpus & crash persistence:** Sets `FUZZTEST_TESTSUITE_IN_DIR`, `FUZZTEST_TESTSUITE_OUT_DIR`, and `FUZZTEST_REPRODUCERS_OUT_DIR` per binary (required by FuzzTest's non-Centipede in-process engine to write coverage inputs and crashing reproducers to disk), plus `QT_QPA_PLATFORM=offscreen` and `ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0:allow_user_poisoning=0` (preserving vcpkg non-ASan Abseil ABI compatibility from `tests/fuzz/fuzz_asan_defaults.cpp`).
  - **Corpus size cap:** `prune_coverage_corpus()` enforces `--max-corpus-mb 256` by removing oldest files under `coverage/` while never touching `crashing/` or `regression/`.
  - **Binary-safe log capture & exact reproducers:** Decodes subprocess output with `encoding="utf-8", errors="replace"` (fuzz targets emit raw non-UTF-8 bytes in logs) and emits copy-pasteable reproducers including `WT_FUZZ_SINGLE_SEED`, `WT_FUZZ_STEPS`, and `WT_FUZZ_SWARM_FRACTION` for `ShadowOracle` or `FUZZTEST_REPLAY=...` for `FuzzTest`.

### Phase N4 — GitHub Actions Nightly Workflow
- **`.github/workflows/nightly_fuzz.yml`:**
  - Triggers daily at `06:00 UTC` (`cron: "0 6 * * *"`) and via `workflow_dispatch` with selectable `profile` (`smoke` / `burn` / `nightly`), `base_seed`, and `runner_label` (`ubuntu-latest` / `self-hosted`).
  - Mirrors `linux_cmake.yml` cache & disk hygiene (`VCPKG_BINARY_SOURCES`, vcpkg `buildtrees`/`downloads`/`packages` cleanup, vcpkg cache save).
  - **Job 1 (`shadow-oracle-swarm`):** Configures with `-DENABLE_FUZZ_TESTING=OFF -DENABLE_FUZZ_COVERAGE=OFF` and builds only `--target test_entity_state_machine` (skipping FuzzTest fetch and SanitizerCoverage instrumentation for maximum `ShadowOracle` throughput).
  - **Job 2 (`fuzztest-coverage-corpus`):** Restores/saves `tests/fuzz/corpus` via `actions/cache`, builds only `--target fuzz_all`, runs `run_nightly_fuzz.py --stage fuzztest --max-corpus-mb 256`, publishes `$GITHUB_STEP_SUMMARY`, and uploads `out/fuzztest_*` + `tests/fuzz/corpus/**/crashing/**` on failure (`retention-days: 30`).

### Phase N5 — Coverage-Plateau Early Stopping & Shared Budget Pool
- **`tools/ci/run_nightly_fuzz.py`:**
  - **Per-`FUZZ_TEST` enumeration & round-robin fairness:** Enumerates individual tests inside each binary via `--list_fuzz_tests` (`[*] Fuzz test: Suite.Test`) and round-robin interleaves work items across binaries so shared stage deadlines never starve binaries at the end of the alphabet (falling back automatically to binary-level `--time_budget_type=total` if enumeration returns nothing).
  - **Native per-test corpus layout:** Stores corpora under `<corpus_dir>/<binary>/<Suite.Test>/{coverage,crashing}` matching FuzzTest's native `--corpus_database` structure so each test only loads inputs matching its own parameter domain.
  - **Bounded-batch streaming monitor + graceful `SIGTERM`:** Streams stdout/stderr in bounded 256-line batches (preventing noisy targets from starving plateau checks) and sends `SIGTERM` after `min_warmup_sec` + `plateau_window_sec` idle without new `Edges covered` (FuzzTest intercepts `SIGTERM` via `HandleTermination` -> `SetTerminationRequested()`, printing final stats and exiting with code `0`).
  - **Crash-safety invariant:** Any crashing file, `[  FAILED  ]`, ASan/UBSan marker, or unexpected non-zero exit is always classified as `ok=False, stop_reason="failed"` and never misclassified as `plateau_stop`.
  - **Shared stage pool & summary metrics:** Added `--plateau-stop` / `--no-plateau-stop`, `--min-warmup-sec`, `--plateau-window-sec`, `--min-edge-gain`, `--max-target-sec`, and `--total-fuzz-budget-sec` (enabled by default in `burn` and `nightly` profiles), reporting `Stop Reason`, `Last Edge`, and `Saved` budget in the Markdown summary.

### Phase N6 — Universal Corpus Regression Replay & Weekly/Threshold Corpus Minimization
- **`tools/ci/run_nightly_fuzz.py`:**
  - Added `CorpusMaintenanceConfig` and CLI controls: `--replay-all`, `--replay-only`, `--minimize-corpus`, `--minimize-threshold-files` (default `500`), and `--no-rotate-queue`.
  - **Pass 1 universal replay (`run_corpus_replay_pass()`):** Invokes `<binary> --replay_corpus_for=inf --corpus_database=<corpus_dir>` across all `25` binaries in parallel (reading Phase N5's native `<corpus>/<binary>/<Suite.Test>/{coverage,regression}` layout), emitting a `Stage 2a — Universal Corpus Regression Replay` table in the Markdown summary.
  - **Atomic corpus minimization (`minimize_test_coverage_corpus()`):** Runs `FUZZTEST_MINIMIZE_TESTSUITE_DIR` into a temporary sibling staging directory and atomically swaps it over `coverage/` only on `rc == 0` with non-empty minimized output, leaving `crashing/` and `regression/` untouched and cleaning up temporary directories on any failure.
  - **Zero-state daily rotation:** Offsets the round-robin binary queue start by `utc_day_of_year % len(binaries)` so shorter shared-pool campaigns rotate fairly across binaries over the week without persisted telemetry files.
- **`.github/workflows/nightly_fuzz.yml`:** Job 2 passes `--replay-all --minimize-threshold-files 500` on every `burn`/`nightly` run and automatically enables `--minimize-corpus` on Sundays (`date -u +%u == 7`).

### Phase N7a — Deduplicated Multi-Failure Collection & Mechanical Fingerprinting
- **`tests/shared/stochastic/FuzzCampaignEnv.{hpp,cpp}`:** Added `WT_FUZZ_MAX_FAILURES` parsing (default `1` in PR `smoke` and `WT_FUZZ_SINGLE_SEED`), `DeduplicatedSeedFailure`, `normalizeFailureDedupKey()` (mechanically stripping quoted keys → `'<key>'` and numbers/hex → `<N>` into `<verb> | <phase> | <contract_or_checker> | <normalized_leaf>`), and `formatDeduplicatedFailures()`.
- **`RegistryCommandFuzzer` & `MethodTableFuzzer`:** Replaced early worker abort with a thread-safe deduplicated collector (`max_unique_failures`, zero lock contention on passing seeds). Repeat hits of an already-seen failure key increment `duplicate_hits` and continue to the next seed, halting early only once `max_unique_failures` distinct keys are collected.
- **`tools/ci/run_nightly_fuzz.py`:** Sets `WT_FUZZ_MAX_FAILURES=10` automatically for `burn` and `nightly` profiles (overridable via `--max-failures`), parses all `=== Unique Failure K/N (hits=H) ===` blocks, and emits per-bucket `DedupKey`, hit count, active swarm, and copy-pasteable `WT_FUZZ_SINGLE_SEED=...` reproducers.

---

## 3. Verification Receipts (`2026-12-22`, `my-clang-release`)

- **Pre-build architecture gate (`arch-reviewer`):** `PASS` (`0` `src/` edits; 4-tier boundary check clean).
- **`clang-format` & `run-clang-tidy`:** `0` warnings / `0` errors across all 13 created/modified C++ files.
- **Default `ShadowOracle` CTest suite:** `22/22` passed in `11.79 s` (`DataObjectMethodTable`: `0.83 s`, `CowViewIsolationVerifier`: `0.89 s`, `RegistryCommandFuzzer`: `2.99 s`).
- **Single-seed pinpoint replay (`WT_FUZZ_SINGLE_SEED=1402995318`):** Passed in `0.36 s` with resolved `[WT_FUZZ]` banner.
- **Full end-to-end smoke campaign (`run_nightly_fuzz.py --preset my-clang-release --profile smoke`):** `28/28` passed (`3` `ShadowOracle` suites + `25` `FuzzTest` binaries) in `65.6 s`.
- **Continuous corpus persistence probe (`--fuzz-for-sec 3` on `fuzz_state_data` & `fuzz_v2_parameter_io`):**
  - `fuzz_state_data`: `25,851` runs, `1,497/35,660` edges covered, `1,589` coverage files persisted.
  - `fuzz_v2_parameter_io`: `84,519` runs, `357/12,800` edges covered, `196` coverage files persisted.
- **Phase N5 plateau early stopping verification (`--plateau-stop --min-warmup-sec 4 --plateau-window-sec 6 --max-target-sec 45 --total-fuzz-budget-sec 120`):**
  - `fuzz_csv_point_roundtrip` (`3` `FUZZ_TEST`s): reached identical edge counts (`171`, `138`, `143` / `7,587`) in `0.4 s` as a full `45.5 s` run, plateau-stopped cleanly in `7.5 s` each (`37.5 s` saved per test).
  - `fuzz_state_data::StateDataCrashResistance.FuzzStateDataFromGarbage`: reached `1,292/35,660` edges in `0.8 s`, plateau-stopped in `7.0 s` (`38.0 s` saved). Total `150.6 s` saved (`4/4` plateau-stopped in `15.9 s` wall time).
  - Synthetic crash-safety and shared stage-deadline unit checks passed (`ok=False, stop_reason="failed"` on crash; `ok=True, stop_reason="stage_budget_exhausted"` on stage deadline).
- **Phase N6 universal replay & corpus minimization verification (`--replay-only --minimize-corpus` across all `25` binaries):**
  - `25/25` binaries passed in `58.3 s` wall time (`560` persisted corpus inputs replayed; `fuzz_csv_point_roundtrip` replayed `526` inputs in `3.8 s`).
  - Minimization shrank `4` target corpora from `560 -> 91` files (`-83.8%`, `0.49 MB -> 0.09 MB`): `fuzz_state_data` (`34 -> 15`) and `fuzz_csv_point_roundtrip` (`162 -> 31`, `178 -> 21`, `186 -> 24`).
  - Synthetic failed-minimizer self-test confirmed atomic-swap safety (original `coverage/`, `crashing/`, `regression/` intact, zero leftover temp dirs).
- **Phase N7a deduped multi-failure verification (`--stage shadow-oracle --profile burn --seeds 20000 --max-failures 10`):**
  - Default `ShadowOracle` suite: `22/22` passed in `12 s` (including `normalizeFailureDedupKey` unit assertions).
  - `20,000`-seed × `64`-step burn (`1.28M` command ops): `RegistryCommandFuzzer` ran through all `20,000` seeds in `173.8 s`, collapsing all `7` hits of `FUZZ-001` into `1` unique failure bucket (`MoveByEntityIds | exec | PartitionTransfer | PartitionTransfer('<key>' -> '<key>') left <N> EntityId(s) in both containers (first=<N>)`), confirming `0` other distinct failures; `DataObjectMethodTable` (`17.6 s`) and `CowViewIsolationVerifier` (`17.5 s`) both passed `20,000` seeds cleanly.

---

## 4. Bugs Surfaced During Verification

### 1. Multi-Hop `EntityId` Aliasing Between `RunTransformsV2Pipeline` and `MoveByEntityIds`
Caught immediately during the first `2,000`-seed × `48`-step Swarm Testing verification run (`Active swarm (5/21 commands): [ChangeImageSize, FlipEventAtTime, MoveByEntityIds, RunTransformsV2Pipeline, SetTimeFrame]`):
- **Step 36:** `RunTransformsV2Pipeline` (`ev_b` → `pipe_out_5`) produced a `DigitalEventSeries` containing `EntityId=50` still owned by upstream `ev_b`.
- **Step 37:** `MoveByEntityIds` (`pipe_out_5` → `ev_b`, `entity_ids=[]`) tripped `PartitionTransfer('pipe_out_5' -> 'ev_b') left 1 EntityId(s) in both containers (first=50)`.
- **Deterministic 0.35 s reproducer:**
  ```bash
  WT_FUZZ_SINGLE_SEED=4979340062091529452 WT_FUZZ_STEPS=48 WT_FUZZ_SWARM_FRACTION=0.70 \
      ctest --preset my-clang-release \
      -R "ShadowOracle - 1000-seed randomized RegistryCommandFuzzer" \
      --output-on-failure
  ```

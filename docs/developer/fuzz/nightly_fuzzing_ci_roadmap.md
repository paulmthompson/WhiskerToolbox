# Nightly Stateful & Coverage-Guided Fuzzing CI Roadmap

> **Status:** Proposed (`4` self-contained phases, zero `src/` production edits required).  
> **Scope:** Unifies **`ShadowOracle` v2** (stateful multi-step `Entity` / `DataObject` / `ICommand` / `TransformsV2` algebraic fuzzing with **Swarm Testing** and environment-driven seed scaling) and **Google `FuzzTest`** (`24` SanitizerCoverage-guided parser, schema, IO, and `EditorState` binaries under `tests/fuzz/`) into a reproducible local-workstation and GitHub Actions nightly pipeline.  
> **Status:** Implemented (`Phases N1–N4` complete; zero `src/` production edits required).  
> **Scope:** Unifies **`ShadowOracle` v2** (stateful multi-step `Entity` / `DataObject` / `ICommand` / `TransformsV2` algebraic fuzzing with **Swarm Testing** and environment-driven seed scaling) and **Google `FuzzTest`** (`25` SanitizerCoverage-guided parser, schema, IO, and `EditorState` binaries / `135` `FUZZ_TEST`s under `tests/fuzz/`) into a reproducible local-workstation and GitHub Actions nightly pipeline.  
> **Related Docs:** [Fuzz Testing Overview](fuzzing.qmd) · [Workspace & EditorState Fuzz Roadmap](WORKSPACE_FUZZ_TESTING_ROADMAP.md) · [`ShadowOracle` v2 Roadmap](../Entity/shadow_oracle_v2_roadmap.md) · [Entity Invariant Checker Reference](../DataManager/Entity/EntityInvariantChecker.qmd)

---

## 1. Motivation & Combinatorial Coverage Model

WhiskerToolbox already contains two complementary fuzzing engines, plus dormant CMake sanitizer-coverage hooks (`cmake/enable_sanitizers.cmake`), that are not yet wired into deep or scheduled CI runs:

1. **`ShadowOracle` v2 (`tests/Entity/oracle_v2/`, Catch2 target `test_entity_state_machine`):**
   * Generates valid multi-container, multi-clock `DataManager` workspaces and executes randomized `24–52`-step traces across `77` `DataObject` methods, `21` `ICommand`s (wrapping `60+` `TransformsV2` algorithms, `20` `DataSynthesizer` generators, `7` `IO` saver/loader formats, and `ForEachKey` batches), Copy-on-Write views (`Law A3`), and LIFO `undo()` stacks (`Law A1`).
   * Currently hardcoded to **`1,000` seeds** (`~32k–52k` ops, fixed `base_seed`, uniform verb weights) so pre-merge CTest finishes in `~20 s`.
   * **The 2-hop / 3-hop gap:** In a uniform `1,000`-seed $\times$ `32`-step run, a 2-hop interaction between a specific producer transform (`1 / 60`) and a specific consumer command (`1 / 21`) on the same container key (`1 / 16`) has expected hit count $\mathbb{E}[\text{hits}] \approx 1\text{–}3$. Any **3-hop** interaction (`Transform A -> Clock/Alias Op B -> Consumer Op C`) drops to $\mathbb{E}[\text{hits}] \approx 0.03\text{–}0.15$ (an `85–97%` miss rate per PR run), and destructive commands (`DeleteData`, wholesale overwrites) frequently terminate derived chains before step 3 or 4 when all `21` commands share uniform `1 / 21` probability.
2. **Google `FuzzTest` (`tests/fuzz/`, `24` binaries labeled `LABELS "fuzz"`):**
   * Covers byte- and structure-mutated edge cases (`NaN`/`Inf`, `INT64_MAX`, malformed JSON/CSV/Cap'n Proto/Parquet, ADS headless docking round-trips).
   * Currently **never executed in GitHub Actions**: `.github/workflows/linux_cmake.yml` configures Clang with `-DBUILD_TESTING=OFF -DENABLE_FUZZ_TESTING=OFF`, while `.github/workflows/linux_test_coverage.yml` uses GCC (which skips `tests/fuzz/` because `FuzzTest` + `-fsanitize-coverage` require Clang).

### Target Execution Tiers

| Tier (`--profile`) | Trigger | `ShadowOracle` Budget (`WT_FUZZ_*`) | Google `FuzzTest` Budget (`24` targets) | Total Wall Time (`8–16` cores) | Combinatorial Saturation |
| Tier (`--profile`) | Trigger | `ShadowOracle` Budget (`WT_FUZZ_*`) | Google `FuzzTest` Budget (`25` targets / `135` `FUZZ_TEST`s) | Total Wall Time (`4`–`16` cores) | Combinatorial Saturation |
| :--- | :--- | :--- | :--- | :---: | :--- |
| **`smoke`** *(current CTest)* | Every local / PR build | `1,000` seeds $\times$ `32–52` steps (`fixed` `base_seed`, `50%` swarm) | Default unit/property smoke (`~1 s` / binary) | `~35 s` | ~100% 1-hop, ~90% common 2-hop |
| **`burn`** *(workstation / pre-release)* | Manual CLI or `workflow_dispatch` | `50,000` seeds $\times$ `64` steps (`~3.2M` ops, `70%` swarm) | `--fuzz_for=30s` per binary (`~12 min` total) | `~20–25 min` | ~100% 2-hop ($\mathbb{E}[\text{hits}] > 150$), majority of 3-hop |
| **`nightly`** *(scheduled CI / spare box)* | `cron` (`06:00 UTC`) or dedicated machine | `300,000` seeds $\times$ `80` steps (`~24M` ops, date-rotating `base_seed`, `75%` swarm) | `--fuzz_for=180s` per binary (`~72 min` total) with `-DENABLE_FUZZ_COVERAGE=ON` & cached `--corpus_database` | `~2–2.5 hrs` | Deep 3-to-4-hop state chains + coverage-guided numeric/parser corners |
| **`smoke`** *(current CTest)* | Every local / PR build | `1,000` seeds $\times$ `32–52` steps (`fixed` `base_seed`, `50%` swarm) | Default unit/property smoke (`~1–3 s` / binary in parallel) | `~1 min` | ~100% 1-hop, ~90% common 2-hop |
| **`burn`** *(workstation / pre-release)* | Manual CLI or `workflow_dispatch` | `50,000` seeds $\times$ `64` steps (`~3.2M` ops, `70%` swarm) | `--fuzz_for=90s --time_budget_type=total` per binary in parallel (`4` workers $\approx 10\text{ min}$) | `~15–25 min` | ~100% 2-hop ($\mathbb{E}[\text{hits}] > 150$), majority of 3-hop |
| **`nightly`** *(scheduled CI / spare box)* | `cron` (`06:00 UTC`) or dedicated machine | `300,000` seeds $\times$ `80` steps (`~24M` ops, date-rotating `base_seed`, `75%` swarm) | `--fuzz_for=480s --time_budget_type=total` per binary in parallel (`4` workers $\approx 50\text{ min}$) with `-DENABLE_FUZZ_COVERAGE=ON` & persisted coverage corpus (`--max-corpus-mb 256`) | `~1.5–2 hrs` | Deep 3-to-4-hop state chains + coverage-guided numeric/parser corners |

---

## 2. Phase N1 — Environment-Driven Campaign Scaling & Instant Single-Seed Replay

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tier:**
  * **`tests/shared/stochastic/` (`Test`):** Owns `FuzzCampaignEnv`—the single parser for `WT_FUZZ_*` environment variables, UTC date-derived `base_seed` rotation, and single-seed pinpoint replay (`WT_FUZZ_SINGLE_SEED`).
  * **`tests/Entity/oracle_v2/` (`Test`):** Applies `FuzzCampaignEnv` overrides to `CommandFuzzConfig` (`RegistryCommandFuzzer.test.cpp`) and `MethodFuzzConfig` (`DataObjectMethodTable.test.cpp`, `CowViewIsolationVerifier.test.cpp`), gating the `< 1,500 ms` smoke-runtime assertion so extended multi-thousand-seed campaigns do not trip PR latency budgets.
* **Non-Goals / Forbidden Knowledge:**
  * **Zero** files under `src/` read `WT_FUZZ_*` or link `tests/shared/stochastic/` (Mandatory Stop-Rule #1: Test / Production Firewall).
  * Default `ctest --preset linux-clang-release` behavior with no environment variables set remains **100% deterministic** (`1,000` seeds, fixed `base_seed`, `< 1.5 s` method-table budget).

### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `src/*` (all production targets) | `Tier 0–3` | `None` | `None` | **Zero** production rebuild |
| `test_entity_state_machine` | `Test` | `tests/shared/stochastic/FuzzCampaignEnv.hpp` | `None` | Single leaf test binary |

### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: tests/shared/stochastic/FuzzCampaignEnv.hpp
// Shared test-only environment override reader for tiered ShadowOracle campaigns.
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Environment-variable overrides for scaling or replaying stochastic test suites.
 *
 * Supported environment variables (all optional; unset = deterministic PR smoke defaults):
 * - `WT_FUZZ_SEEDS`          : `std::size_t` seed count (e.g. `50000`, `300000`).
 * - `WT_FUZZ_STEPS`          : `std::size_t` operations per seed (e.g. `64`, `80`).
 * - `WT_FUZZ_BASE_SEED`      : hex/decimal `std::uint64_t`, or `"date"` (UTC `YYYYMMDD` hash).
 * - `WT_FUZZ_SINGLE_SEED`    : hex/decimal `std::uint64_t`; forces `num_seeds = 1`,
 *                              `base_seed = value`, `max_threads = 1` for `< 20 ms` repro.
 * - `WT_FUZZ_SWARM_FRACTION` : `double` in `[0.0, 1.0]` controlling swarm-enabled seed share.
 * - `WT_FUZZ_THREADS`        : `std::size_t` worker thread cap (`0` = hardware concurrency).
 */
struct FuzzCampaignEnv {
    std::optional<std::size_t> num_seeds;
    std::optional<std::size_t> steps_per_seed;
    std::optional<std::uint64_t> base_seed;
    std::optional<std::uint64_t> single_seed;
    std::optional<double> swarm_fraction;
    std::optional<std::size_t> max_threads;

    /// Read and validate `WT_FUZZ_*` from `std::getenv` (logs active overrides once to stdout).
    [[nodiscard]] static FuzzCampaignEnv fromEnvironment();

    /// True when seed count, step count, or single-seed replay overrides PR smoke defaults
    /// (used to skip hardcoded `< 1500 ms` smoke wall-clock assertions and coverage-floor checks).
    [[nodiscard]] bool isExtendedOrSingleSeedRun(
            std::size_t default_num_seeds,
            std::size_t default_steps_per_seed) const noexcept;

    /// Deterministic 64-bit SplitMix64 hash of UTC `YYYYMMDD` mixed with @p suite_salt.
    [[nodiscard]] static std::uint64_t utcDateBaseSeed(std::uint64_t suite_salt) noexcept;
};

} // namespace Neuralyzer::TestStochastic

#endif // NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP
```

### 4. Alternatives Considered & Exit Gate
* **Alternatives Considered:**
  * *Selected:* Environment variables (`WT_FUZZ_*`) consumed inside existing `test_entity_state_machine` Catch2 test cases. Works seamlessly through `ctest -R "^ShadowOracle"` without duplicating CMake targets or fighting Catch2 CLI argument forwarding.
  * *Rejected:* Building separate `test_entity_state_machine_nightly` CMake executables (doubles link time with `--whole-archive TransformsV2 DataSynthesizer`).
* **Exit Gate (`Phase N1`):**
  1. Unset environment runs `1,000` deterministic seeds identically to today (`< 1.5 s` method-table check still enforced).
  2. `WT_FUZZ_SINGLE_SEED=1402995318 ctest --preset my-clang-release -R "1000-seed randomized RegistryCommandFuzzer" --output-on-failure` replays a single seed sequentially (`max_threads = 1`) in `< 50 ms` and skips `1,000`-seed aggregate count floors (`succeeded_exec_count > 10000`).
  3. `WT_FUZZ_SEEDS=5000 WT_FUZZ_STEPS=64 WT_FUZZ_BASE_SEED=date` scales all three `ShadowOracle` fuzzers cleanly and prints the resolved `base_seed` in the test banner for auditability.

---

## 3. Phase N2 — Swarm Testing (`SwarmSubsetSampler`) for Multi-Hop Interaction Density

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tier:**
  * **`tests/shared/stochastic/SwarmSubsetSampler.hpp` (`Test`):** Owns deterministic per-seed verb-subset selection ("Swarm Testing", Groce et al., ISSTA 2012) derived purely from the seed's `std::mt19937_64` stream so **no external swarm configuration file is needed to replay a failing seed**.
  * **`RegistryCommandFuzzer` & `MethodTableFuzzer` (`Test` — `tests/Entity/oracle_v2/`):** Draw an active command/method subset per seed when the seed falls in the swarm partition (`swarm_seed_fraction`, default `0.50` in smoke, `0.75` in nightly), boosting 3-hop and 4-hop density among selected commands by $(21 / 6)^3 \approx 43\times$ and periodically suppressing destructive container killers (`DeleteData`) so multi-step derived chains survive `4–6` hops.
* **Non-Goals / Forbidden Knowledge:**
  * `CommandRegistry`, `ElementRegistry`, and `ContainerRegistry` in `src/` remain completely unaware of swarm weights, subsets, or destructive-command classification.

### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `test_entity_state_machine` | `Test` | `tests/shared/stochastic/SwarmSubsetSampler.hpp`; `SwarmPolicy` fields on `CommandFuzzConfig` (`RegistryCommandFuzzer.hpp`) & `MethodFuzzConfig` (`MethodTableFuzzer.hpp`) | `None` | Single leaf test binary |

### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: tests/shared/stochastic/SwarmSubsetSampler.hpp
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_SWARM_SUBSET_SAMPLER_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_SWARM_SUBSET_SAMPLER_HPP

#include <cstddef>
#include <random>
#include <span>
#include <vector>

namespace Neuralyzer::TestStochastic {

struct SwarmPolicy {
    /// Fraction `[0, 1]` of seeds using a restricted verb subset (`0.0` = pure uniform;
    /// `0.50` = half uniform + half swarm so PR runs preserve 100% global command coverage).
    double swarm_seed_fraction = 0.50;
    /// Inclusive bounds `[min_subset_size, max_subset_size]` on active verbs per swarm seed.
    std::size_t min_subset_size = 5;
    std::size_t max_subset_size = 8;
    /// Probability `[0, 1]` within a swarm seed of excluding `is_destructive` verbs
    /// (e.g. `DeleteData`, `clear`) so derived chains survive 4+ hops without early eviction.
    double suppress_destructive_probability = 0.50;
};

/**
 * @brief Draw the active index subset `[0, total_verbs)` for a single seed.
 *
 * Deterministically seeded from @p seed_rng as the very first draw of the seed so
 * `WT_FUZZ_SINGLE_SEED=<seed>` reconstructs the identical active subset in O(total_verbs).
 */
[[nodiscard]] std::vector<std::size_t> selectSwarmVerbIndices(
        std::size_t total_verbs,
        std::span<bool const> is_destructive_mask,
        SwarmPolicy const & policy,
        std::mt19937_64 & seed_rng);

} // namespace Neuralyzer::TestStochastic

#endif // NEURALYZER_TESTS_SHARED_STOCHASTIC_SWARM_SUBSET_SAMPLER_HPP

// MODIFY: tests/Entity/oracle_v2/RegistryCommandFuzzer.hpp
namespace Neuralyzer::Entity::OracleV2 {
struct CommandFuzzConfig {
    // ... existing num_seeds, steps_per_seed, base_seed, probabilities ...
    TestStochastic::SwarmPolicy swarm_policy{
            .swarm_seed_fraction = 0.50,
            .min_subset_size = 5,
            .max_subset_size = 8,
            .suppress_destructive_probability = 0.50};
};

struct CommandFuzzReport {
    // ... existing counters & failing_seed_trace ...
    std::size_t swarm_seeds_executed = 0;
    /// Populated on failure with the active command subset for `failing_seed` (empty if full catalog).
    std::vector<std::string> failing_seed_swarm_commands;
};
} // namespace Neuralyzer::Entity::OracleV2

// MODIFY: tests/Entity/oracle_v2/MethodTableFuzzer.hpp
namespace Neuralyzer::Entity::OracleV2 {
struct MethodFuzzConfig {
    // ... existing start_seed, num_seeds, steps_per_seed, CoW & multi-clock strides ...
    TestStochastic::SwarmPolicy swarm_policy{
            .swarm_seed_fraction = 0.50,
            .min_subset_size = 14,
            .max_subset_size = 28,
            .suppress_destructive_probability = 0.40};
};
} // namespace Neuralyzer::Entity::OracleV2
```

### 4. Exit Gate (`Phase N2`)
1. `CommandFuzzCatalog` marks container-destroying entries (`DeleteData`, `DeleteByEntityIds`, `ClearLineDataAtTime`) in the test-side destructive mask (`0` `src/` edits).
2. On any failure in a swarm seed, `UNSCOPED_INFO` prints `Active swarm (6/21 commands): [ForEachKey, RenameTimeFrame, RunTransformsV2Pipeline, RunTransformsV2PipelineAtTime, SaveData, SetTimeFrame]` above the step trace.
3. In a `1,000`-seed PR run (`swarm_seed_fraction = 0.50`), all `21 / 21` commands and all `77 / 77` `DataObject` methods still execute across the uniform half, while 3-hop pipeline $\to$ transform/command chains execute `>10×` more frequently than pure uniform sampling.

---

## 4. Phase N3 — Unified Runner (`tools/ci/run_nightly_fuzz.py`) & Coverage-Guided `FuzzTest` Corpus Mode

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module:** **`tools/ci/run_nightly_fuzz.py` (`Tooling / CI`):** Single CLI entry point usable identically on a developer's spare Linux workstation and in GitHub Actions:
  * Resolves `--profile {smoke,burn,nightly}` (or explicit `--seeds`, `--steps`, `--fuzz-for-sec`, `--corpus-dir`).
  * Runs **Stage 1 (`ShadowOracle` Stateful Campaign)** via `ctest` with `WT_FUZZ_*` overrides (`test_entity_state_machine`, including `Phase S4` `TransformsV2` metamorphic lineage fuzzing once landed).
  * Discovers all `24` `LABELS=fuzz` binaries via `ctest --preset <preset> -L fuzz -N` and runs **Stage 2 (Google `FuzzTest` SanitizerCoverage Campaign)** with `--fuzz_for=<sec>s` and `--corpus_database=<corpus_dir>` (with `QT_QPA_PLATFORM=offscreen` and `ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0`).
  * Emits a structured `fuzz_campaign_report.json` + Markdown summary (`--summary-md`) containing exact one-command local reproducers for every failed target or seed.
* **CMake Preset Addition (`CMakePresets.json`):** Adds `linux-clang-fuzz` inheriting `linux-clang-release` with `enableAddressSanitizer=ON`, `ENABLE_FUZZ_TESTING=ON`, and `ENABLE_FUZZ_COVERAGE=ON` (activating the existing `inline-8bit-counters` + `trace-cmp` instrumentation across `src/` in `cmake/enable_sanitizers.cmake`).

### 2. Layering & Build-Graph Delta Table (LLVM)

| File / Target | Tier | Change Summary | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `CMakePresets.json` | `Build` | Add `linux-clang-fuzz` configure/build/test presets (`enableAddressSanitizer=ON`, `ENABLE_FUZZ_TESTING=ON`, `ENABLE_FUZZ_COVERAGE=ON`) | `None` | Opt-in preset (`out/build/Clang/Fuzz`); `0` impact on existing presets |
| `tools/ci/run_nightly_fuzz.py` | `Tooling` | New Python 3 stdlib-only runner orchestrating Stage 1 (`ShadowOracle`) + Stage 2 (`FuzzTest` `--fuzz_for` + `--corpus_database`) + Markdown/JSON reporting | `None` | `None` |

### 3. CLI Contract & Preset Sketch (Google)

```json
// MODIFY: CMakePresets.json (append opt-in preset using existing cmake/enable_sanitizers.cmake flags)
{
  "name": "linux-clang-fuzz",
  "inherits": ["linux-base", "clang-release-base"],
  "binaryDir": "${sourceDir}/out/build/Clang/Fuzz",
  "cacheVariables": {
    "enableAddressSanitizer": { "type": "BOOL", "value": "ON" },
    "ENABLE_FUZZ_TESTING":    { "type": "BOOL", "value": "ON" },
    "ENABLE_FUZZ_COVERAGE":   { "type": "BOOL", "value": "ON" }
  }
}
```

```bash
# Local workstation burn (20 min, 50k swarm seeds + 30s/target coverage-guided FuzzTest):
cmake --preset linux-clang-fuzz > config_log.txt 2>&1
cmake --build --preset linux-clang-fuzz > build_log.txt 2>&1
python3 tools/ci/run_nightly_fuzz.py \
    --preset linux-clang-fuzz \
    --profile burn \
    --corpus-dir tests/fuzz/corpus \
    --report-json out/fuzz_report.json \
    --summary-md out/fuzz_summary.md
```

### 4. Exit Gate (`Phase N3`)
1. `python3 tools/ci/run_nightly_fuzz.py --preset linux-clang-fuzz --profile smoke` discovers `test_entity_state_machine` + all `24` `LABELS=fuzz` binaries automatically via `ctest -N` (so newly added `add_fuzz_test(...)` targets enroll in nightly runs with **zero edits** to the script or workflow).
2. Injecting a synthetic crash or contract failure produces a copy-pasteable one-liner (`WT_FUZZ_SINGLE_SEED=0x... ctest ...` or `./out/build/Clang/Fuzz/bin/fuzz_... --fuzz=...`) in `fuzz_summary.md` and exits non-zero after completing remaining independent targets (`--keep-going` default in nightly mode so one night surfaces *all* distinct bugs rather than stopping at bug #1).

---

## 5. Phase N4 — GitHub Actions Nightly Workflow, Persistent Corpus Cache, & Crash Artifacts

### 1. Workflow Architecture (`.github/workflows/nightly_fuzz.yml`)
* **Triggers:**
  1. `schedule`: `cron: "0 6 * * *"` (`06:00 UTC` / `01:00 EST` daily).
  2. `workflow_dispatch`: manual trigger with selectable inputs:
     * `profile`: `burn` (`~25 min`, safe on standard GitHub-hosted `ubuntu-latest`) or `nightly` (`~2.5 hrs`, suited for `ubuntu-latest` within the `6 hr` job limit or a `self-hosted` lab runner).
     * `base_seed`: `"date"` (default) or explicit seed string for CI verification.
     * `runner_label`: `"ubuntu-latest"` (default) or `"self-hosted"` when a spare lab Linux machine is registered.
* **Two Parallel Jobs (Halves Wall-Clock Time & Isolates Artifacts):**
  * **Job 1 (`shadow-oracle-swarm`):** Builds only `test_entity_state_machine` (`cmake --build --preset linux-clang-fuzz --target test_entity_state_machine` — skips building Qt/ADS UI targets!) and runs Stage 1 (`300,000` swarm seeds $\times$ `80` steps across all cores).
  * **Job 2 (`fuzztest-coverage-corpus`):** Restores the evolving FuzzTest `--corpus_database` from `actions/cache` (`key: fuzz-corpus-linux-clang-${{ github.run_id }}` with `restore-keys: fuzz-corpus-linux-clang-`), builds all `fuzz_*` targets with `-DENABLE_FUZZ_COVERAGE=ON`, runs Stage 2 (`--fuzz_for=180s` per target with `QT_QPA_PLATFORM=offscreen`), and saves the expanded corpus back to cache even when a target finds a crash (`if: always()`).
* **Actionable Failure Triage:**
  * Appends `out/fuzz_summary.md` directly to `$GITHUB_STEP_SUMMARY` (showing resolved `base_seed`, seeds/sec throughput, active swarm subset, and exact 1-line local reproducer).
  * Uploads `out/fuzz_report.json`, full failure logs, and any FuzzTest crash-reproducer files under `tests/fuzz/corpus/**/crashing/` via `actions/upload-artifact@v4` (`if: failure()`, `retention-days: 30`).

### 2. Workflow Sketch (`.github/workflows/nightly_fuzz.yml`)

```yaml
# NEW: .github/workflows/nightly_fuzz.yml
name: Nightly Swarm & Coverage Fuzzing

on:
  schedule:
    - cron: "0 6 * * *"
  workflow_dispatch:
    inputs:
      profile:
        description: "Fuzzing depth profile (burn = ~25m, nightly = ~2.5h)"
        required: false
        default: "nightly"
        type: choice
        options: ["smoke", "burn", "nightly"]
      base_seed:
        description: "ShadowOracle WT_FUZZ_BASE_SEED ('date' or explicit uint64)"
        required: false
        default: "date"
        type: string

jobs:
  shadow-oracle-swarm:
    runs-on: ubuntu-latest
    timeout-minutes: 180
    steps:
      - uses: actions/checkout@v4
      - uses: ./.github/actions/linux-setup
        with:
          buildfolder: out/build/Clang/Fuzz
          compiler: clang
      - name: Configure Clang + ASan
        run: cmake --preset linux-clang-fuzz -DENABLE_ORTOOLS=OFF
      - name: Build ShadowOracle target only
        run: cmake --build --preset linux-clang-fuzz --target test_entity_state_machine
      - name: Run ShadowOracle Swarm Campaign
        run: |
          python3 tools/ci/run_nightly_fuzz.py \
            --preset linux-clang-fuzz \
            --stage shadow-oracle \
            --profile "${{ inputs.profile || 'nightly' }}" \
            --base-seed "${{ inputs.base_seed || 'date' }}" \
            --report-json out/shadow_oracle_report.json \
            --summary-md out/shadow_oracle_summary.md
      - name: Publish Step Summary
        if: always()
        run: cat out/shadow_oracle_summary.md >> "$GITHUB_STEP_SUMMARY"
      - name: Upload Failure Reproducer Bundle
        if: failure()
        uses: actions/upload-artifact@v4
        with:
          name: shadow-oracle-failure-${{ github.run_id }}
          path: out/shadow_oracle_*
          retention-days: 30

  fuzztest-coverage-corpus:
    runs-on: ubuntu-latest
    timeout-minutes: 240
    steps:
      - uses: actions/checkout@v4
      - uses: ./.github/actions/linux-setup
        with:
          buildfolder: out/build/Clang/Fuzz
          compiler: clang
      - name: Restore Persistent FuzzTest Corpus
        uses: actions/cache/restore@v4
        with:
          path: tests/fuzz/corpus
          key: fuzz-corpus-${{ github.run_id }}
          restore-keys: fuzz-corpus-
      - name: Configure Clang + ASan + SanitizerCoverage
        run: cmake --preset linux-clang-fuzz -DENABLE_ORTOOLS=OFF
      - name: Build FuzzTest Binaries
        run: cmake --build --preset linux-clang-fuzz
      - name: Run Coverage-Guided FuzzTest Campaign
        env:
          QT_QPA_PLATFORM: offscreen
        run: |
          python3 tools/ci/run_nightly_fuzz.py \
            --preset linux-clang-fuzz \
            --stage fuzztest \
            --profile "${{ inputs.profile || 'nightly' }}" \
            --corpus-dir tests/fuzz/corpus \
            --report-json out/fuzztest_report.json \
            --summary-md out/fuzztest_summary.md
      - name: Save Expanded FuzzTest Corpus
        if: always()
        uses: actions/cache/save@v4
        with:
          path: tests/fuzz/corpus
          key: fuzz-corpus-${{ github.run_id }}
      - name: Publish Step Summary
        if: always()
        run: cat out/fuzztest_summary.md >> "$GITHUB_STEP_SUMMARY"
      - name: Upload Crashing Inputs & Logs
        if: failure()
        uses: actions/upload-artifact@v4
        with:
          name: fuzztest-crashes-${{ github.run_id }}
          path: |
            out/fuzztest_*
            tests/fuzz/corpus/**/crashing/**
          retention-days: 30
```

### 3. Recommended Rollout Order
1. **`Phase N1 + N2` (~150 LOC in `tests/`):** Immediate local payoff—lets you run a 15-minute `50,000`-seed swarm burn on any workstation right away (`WT_FUZZ_SEEDS=50000 WT_FUZZ_STEPS=64 WT_FUZZ_BASE_SEED=date ctest -R "^ShadowOracle"`).
2. **`Phase N3` (`CMakePresets.json` + `tools/ci/run_nightly_fuzz.py`):** Unifies `ShadowOracle` and all `24` SanitizerCoverage `FuzzTest` targets behind one command (`--profile burn` / `--profile nightly`) with persistent corpus growth.
3. **`Phase N4` (`.github/workflows/nightly_fuzz.yml`):** Automates daily `06:00 UTC` execution (and optional `self-hosted` spare-workstation execution) with zero impact on PR merge latency.
### 3. Implementation Status & Verification Notes
* **Phase N1 (`FuzzCampaignEnv`):** Implemented in `tests/shared/stochastic/FuzzCampaignEnv.{hpp,cpp}` and wired into `RegistryCommandFuzzer.test.cpp`, `DataObjectMethodTable.test.cpp`, and `CowViewIsolationVerifier.test.cpp` (with deterministic single-seed replay fix `seed % kDiscreteFamilies.size()` in `MethodTableFuzzer.cpp`).
* **Phase N2 (`SwarmSubsetSampler`):** Implemented in `tests/shared/stochastic/SwarmSubsetSampler.{hpp,cpp}`, destructive command flags in `CommandFuzzCatalog.{hpp,cpp}`, and swarm verb selection in `RegistryCommandFuzzer.{hpp,cpp}` and `MethodTableFuzzer.{hpp,cpp}`.
* **Phase N3 (`linux-clang-fuzz`, `fuzz_all`, `tools/ci/run_nightly_fuzz.py`):** Added `linux-clang-fuzz` (with `ENABLE_ORTOOLS=OFF`, `enableAddressSanitizer=ON`, `ENABLE_FUZZ_TESTING=ON`, `ENABLE_FUZZ_COVERAGE=ON`) in `CMakePresets.json`, `fuzz_all` meta-target in `tests/fuzz/CMakeLists.txt`, and parallel per-binary budgeted runner in `tools/ci/run_nightly_fuzz.py` (using `--time_budget_type=total`, `FUZZTEST_TESTSUITE_{IN,OUT}_DIR`, `FUZZTEST_REPRODUCERS_OUT_DIR`, `allow_user_poisoning=0`, and `--max-corpus-mb 256` pruning).
* **Phase N4 (`.github/workflows/nightly_fuzz.yml`):** Added two-job scheduled (`06:00 UTC`) + `workflow_dispatch` workflow supporting `profile`, `base_seed`, and `runner_label` (`ubuntu-latest` or `self-hosted`), `VCPKG_BINARY_SOURCES` + vcpkg disk cleanup, `--target test_entity_state_machine` / `--target fuzz_all` targeted builds, and persistent corpus caching + crash artifact upload.

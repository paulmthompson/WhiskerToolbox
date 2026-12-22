# Fuzzing Bug Ledger & Triage Protocol

> **Machine-Readable Backing File:** [`tests/fuzz/bug_ledger.json`](../../../tests/fuzz/bug_ledger.json)  
> **Related Docs:** [Nightly Fuzzing CI Roadmap](nightly_fuzzing_ci_roadmap.md) · [Completed Phases (N1–N4)](nightly_fuzzing_ci_completed.md) · [Fuzz Testing Overview](fuzzing.qmd)

---

## 1. Triage & Lifecycle Protocol

Every failure reported by `ShadowOracle` or Google `FuzzTest` follows a 5-stage lifecycle so bugs are never lost in expiring CI logs, never re-triaged across consecutive nights, and never silently regress after a fix:

1. **Fingerprint & Deduplicate:** Normalize the failure to a stable `fingerprint` (`suite::verb::contract::violation` for `ShadowOracle`; `binary::Suite.Test::sanitizer_error::top_src_frames` for `FuzzTest`). Compare against `tests/fuzz/bug_ledger.json`:
   - `NEW`: Not present in the ledger — investigate and log a new `FUZZ-NNN` entry.
   - `KNOWN`: Matches an `open` / `in_progress` entry — increment `hit_count` and update `last_seen`.
   - `REGRESSION`: Matches a `fixed` entry — treat as a high-priority regression.
2. **Minimize:** Shrink noisy triggers before diagnosing or writing a regression test:
   - `FuzzTest`: Run `FUZZTEST_MINIMIZE_REPRODUCER=<crashing_file>` to obtain the minimal failing input.
   - `ShadowOracle`: Isolate the minimal 2–3 step command/method sequence from the failing seed trace (`WT_FUZZ_SINGLE_SEED=...`).
3. **Classify Root Cause:** Label each entry `production_bug`, `oracle_spec_bug` (harness/catalog contract mismatch), or `third_party` (e.g., upstream ADS / parser library).
4. **Fix & Promote to a Seed-Independent Regression Artifact:** Raw PRNG seeds decay whenever commands, transforms, or seeders change. Choose the regression artifact by bug shape (never dump unrelated bugs into a single monolithic catch-all file, and keep Catch2 `TEST_CASE` names timeless and contract-focused—the ledger owns the `FUZZ-NNN` ID):

   | Bug Shape | Preferred Regression Artifact | Notes |
   | :--- | :--- | :--- |
   | **API / precondition / logic bug** (e.g., `FUZZ-001` in `MoveByEntityIds`) | **Colocated Catch2 unit test** in the lowest owning `.test.cpp` (e.g. `src/Commands/Identity/IdentityCommands.test.cpp`) | Runs across Linux/macOS/Windows and GCC/Clang/MSVC; asserts exact semantic contract right beside the implementation |
   | **Malformed file / byte stream / numeric corner** caught by Google `FuzzTest` | **Minimized `FuzzTest` `regression/` corpus file** (`tests/fuzz/corpus/<binary>/<Suite.Test>/regression/`) or `.WithSeeds(...)` | Zero C++ boilerplate for ugly binary/JSON/Parquet inputs; note `tests/fuzz/` builds on Linux+Clang only, so pair with a Catch2 test if cross-platform coverage matters |
   | **Irreducible cross-subsystem / multi-command sequence** caught by `ShadowOracle` | **Subsystem integration test** (or serialized `CommandSequenceDescriptor` JSON replayed through `CommandContractGuard`) | Survives PRNG stream drift as new commands and transforms are added |

   *(Optional: while a bug is still unfixed, Catch2's `[!mayfail]` / `[.known_bug]` tag may mark a committed red reproducer; remove it once fixed. A lightweight `[regression]` tag is optional after fixing.)*
5. **Close Ledger Entry:** Set `status: fixed`, record `fixed_in_commit`, and link the chosen `regression_test` (file + `TEST_CASE` title, or committed corpus file path).

---

## 2. Active & Historical Ledger

| ID | Status | Kind | Engine / Target | Suspected Location | Summary | Regression Test |
| :--- | :---: | :---: | :--- | :--- | :--- | :--- |
| **`FUZZ-001`** | 🔴 `open` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `src/Commands/Identity/MoveByEntityIds.cpp#L114-L132` | `MoveByEntityIds::execute()` short-circuits `requested_ids.empty()` / `src_cid == dst_cid` before storage-ownership & cross-clock precondition checks | *(pending fix)* |

---

## 3. Detailed Bug Records

### `FUZZ-001` — `MoveByEntityIds::execute()` bypasses storage-ownership and clock guards on empty/self moves

- **Status:** `open` · **Classification:** `production_bug` · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `RegistryCommandFuzzer`
- **Fingerprint:** `RegistryCommandFuzzer::MoveByEntityIds::PartitionTransfer::shared_entity_id`
- **Active Swarm (`5/21`):** `[ChangeImageSize, FlipEventAtTime, MoveByEntityIds, RunTransformsV2Pipeline, SetTimeFrame]`
- **Diagnosed Location:**
  - `src/Commands/Identity/MoveByEntityIds.cpp` lines `114–132` (early-return shortcut) vs. lines `137` (`clocks_differ && !_params.convert_clock`), `162–166` (`!isStorageContiguous() || isLazy()`), and `211–215` (`isView() || isLazy() || storesRelativeTimes()`).
- **Root Cause & Trigger Condition:**
  1. `RunTransformsV2Pipeline` runs `NormalizeDigitalEventSeries` (`src/TransformsV2/algorithms/Temporal/NormalizeTime.hpp:233`, calling `DigitalEventSeries::createFromRelativeClockTicks(...)`) on `ev_b`, producing a non-owning relative-time `DigitalEventSeries` (`pipe_out_5`) that legitimately borrows upstream `EntityId`s (including `EntityId=50`).
  2. `MoveByEntityIds` is then called with `{"source_key":"pipe_out_5", "destination_key":"ev_b", "convert_clock":false, "entity_ids":[]}`.
  3. Unlike `DeleteByEntityIds.cpp` (lines `146–151`) and `MoveByTimeRange.cpp` (lines `70–92`), which validate storage-ownership preconditions *before* handling empty/no-op moves, `MoveByEntityIds::execute()` returns `CommandResult::ok()` at line `114` as soon as `requested_ids.empty()` (or `src_cid == dst_cid`), validating only the static container type and silently skipping both the `isView() || isLazy() || storesRelativeTimes()` guard and the cross-clock guard.
- **Exact Reproducer (`0.35 s`):**
  ```bash
  WT_FUZZ_SINGLE_SEED=4979340062091529452 WT_FUZZ_STEPS=48 WT_FUZZ_SWARM_FRACTION=0.70 \
      ctest --preset my-clang-release \
      -R "ShadowOracle - 1000-seed randomized RegistryCommandFuzzer" \
      --output-on-failure
  ```
- **Proposed Fix Direction (Not Yet Applied):**
  - Move the storage-ownership precondition checks (`!isStorageContiguous() || isLazy()` for ragged spatial types; `isView() || isLazy() || storesRelativeTimes()` for `DigitalEventSeries`) and the cross-clock check (`clocks_differ && !_params.convert_clock`) *above* the `if (src_cid == dst_cid || requested_ids.empty())` early return in `MoveByEntityIds::execute()`, matching `DeleteByEntityIds.cpp` and `MoveByTimeRange.cpp`.
  - Add a colocated unit test in `src/Commands/Identity/IdentityCommands.test.cpp` verifying that `MoveByEntityIds` rejects relative-time, view, lazy, and mismatched-clock containers even when `entity_ids` is empty or `source_key == destination_key` (keeping the test timeless and recording the link here in `regression_test`).

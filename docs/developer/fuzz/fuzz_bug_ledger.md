# Fuzzing Bug Ledger & Triage Protocol

> **Machine-Readable Backing File:** [`tests/fuzz/bug_ledger.json`](../../../tests/fuzz/bug_ledger.json)  
> **Related Docs:** [Nightly Fuzzing CI Roadmap](nightly_fuzzing_ci_roadmap.md) · [Completed Phases (N1–N4)](nightly_fuzzing_ci_completed.md) · [Fuzz Testing Overview](fuzzing.qmd) · [Entity Invariant Checker & `ShadowOracle` Harness](../DataManager/Entity/EntityInvariantChecker.qmd)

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
| **`FUZZ-001`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `src/Commands/Identity/MoveByEntityIds.cpp#L114-L132` | `MoveByEntityIds::execute()` short-circuited `requested_ids.empty()` / `src_cid == dst_cid` before storage-ownership & cross-clock precondition checks (`9469bf5a91`) | `src/Commands/Identity/IdentityCommands.test.cpp` (`Storage ownership and cross-clock guards run before empty-ID and self-move shortcuts`) |
| **`FUZZ-002`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.cpp#L22-L96`, `PruneOverlappingIntervals.cpp#L23-L111` | `DigitalIntervalSeries` `Disjoint` vector constructors did not coalesce overlapping/contiguous intervals, and `PruneOverlappingIntervals` returned `Disjoint` with adjacent intervals, causing `DeleteByEntityIds::undo()` to coalesce neighbors and tombstone an unrelated `EntityId` (`fe5ca42444`; follow-up binary interval loader fix `8bdf7deb75`) | `Digital_Interval_Series.test.cpp` (`DigitalIntervalSeries - IntervalLayout` construction/`addEvent` equivalence) & `PruneOverlappingIntervals.test.cpp` |
| **`FUZZ-003`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.cpp#L181-L210` | `AnalogTimeSeries::setData(values, times)` stored unsorted `values` as-is while `SparseTimeIndexStorage` sorted `times`, scrambling value-to-timestamp alignment (`4fe8da3b43`) | `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.test.cpp` (`AnalogTimeSeries preserves value-to-timestamp alignment for unsorted inputs`) |
| **`FUZZ-004`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `src/TransformsV2/algorithms/Temporal/NormalizeTime.hpp#L243-L286` | `shiftDigitalEventSeries()` read physical `ClockTicks` from `input.view()` and wrote them directly into `TimeFrameIndex` storage without converting back (`4fe8da3b43`) | `src/TransformsV2/algorithms/Temporal/NormalizeTime.test.cpp` (`ShiftDigitalEventSeries converts shifted ClockTicks back to TimeFrameIndex`) |
| **`FUZZ-005`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `SegmentGapPolicy.hpp`, `SegmentedExecution.hpp`, `AnalogDifference.cpp`, `TensorCentralDifference.cpp`, `TensorTemporalNeighbors.cpp`, `TransformCouplingCatalog.cpp` | Migrated `AnalogDifference`, `TensorCentralDifference`, and `TensorTemporalNeighbors` onto physical `ClockTicks` contiguous segments (`SegmentGapPolicy` + `GapSegmentsTag`) with segment-local `Clamp`, `DerivativeScaling::PerClockTick` default, and gap-policy-aware `TransformCouplingCatalog` stencils (`97060b164b`) | `AnalogDifference.test.cpp`, `TensorCentralDifference.test.cpp`, `TensorTemporalNeighbors.test.cpp`, `test_transform_coupling_catalog.test.cpp`, and `ShadowOracle TransformsV2` |
| **`FUZZ-006`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `TransformCouplingCatalog.cpp`, `AnalogEventThreshold.cpp`, `AnalogIntervalThreshold.cpp` | Updated `TransformCouplingCatalog` (`GlobalMomentCoupling` for `AnalogIntervalThreshold` and for `AnalogEventThreshold` when `lockout_time > 0`), migrated `lockout_time`/`min_duration` to physical `ClockTicks`, and replaced `timestamps[0..2]` heuristic with `GapSegmentsTag` (`954fa5860e`) | `AnalogEventThreshold.test.cpp`, `AnalogIntervalThreshold.test.cpp`, `test_transform_coupling_catalog.test.cpp`, and `ShadowOracle TransformsV2` (`#124` PASS) |
| **`FUZZ-007`** | 🟢 `fixed` | `oracle_spec_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `tests/Entity/oracle_v2/MetamorphicLineageVerifier.cpp#L179-L235` | `cloneWithPerturbedElements()` for `DigitalEventSeries` allowed shifted non-ancestor events to jump across unperturbed ancestors, shifting sorted flat indices while keeping `size()` equal; constrained shifts to `(prev_unperturbed, next_unperturbed)` (`f5b4cd2db1`) | `MetamorphicLineageVerifier.test.cpp` (densely packed `NormalizeDigitalEventSeriesRelative` chain) & `ShadowOracle TransformsV2` (`#125` PASS) |
| **`FUZZ-008`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `TransformPipeline.hpp`, `TransformPipeline.cpp`, `DataManagerIntegration.cpp` | Unmasked by `FUZZ-003` fix: `Ragged -> AnalogTimeSeries` provenance (`AffineBijection1To1` / `TimeGroupedMapping`) recorded unsorted ragged block order instead of chronologically sorted `AnalogTimeSeries` order (`1e769c45c9`) | `tests/TransformsV2/test_transform_lineage_integration.test.cpp` (`Unsorted ragged container to AnalogTimeSeries preserves chronological provenance`) |
| **`FUZZ-009`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `IntervalToEvent.cpp`, `NormalizeTime.hpp` | `IntervalToEvent` (`end`/`center` on `Overlapping` intervals) and `shiftDigitalEventSeries` (boundary/coarse-bin collisions) reordered or deduplicated events in `DigitalEventSeries` without emitting `PiecewiseRunMap` via `ctx.output_mapping` (`5cc47e38f3`) | `IntervalToEvent.test.cpp` & `NormalizeTime.test.cpp` |
| **`FUZZ-010`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `TensorTemporalNeighbors.cpp` | Unbounded `(include_original + num_offsets) * num_cols` column multiplication across multi-step `TensorTemporalNeighbors` chains triggered multi-GB/TB OOM allocations; added overflow-safe output column/element caps + ASan `hard_rss_limit_mb` (`5cc47e38f3`) | `TensorTemporalNeighbors.test.cpp` (`rejects excessive output column expansion cleanly`) |
| **`FUZZ-011`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TransformFuzzCoverage` | `line_resampling.cpp`, `parametric_polynomial_utils.cpp` | `float32` distance accumulation in `resample_line_points` stalled in an infinite loop at `256.0f + 1e-5f == 256.0f` on segments `> 256 px` (plus unguarded `size_t` cast in `generate_smoothed_line`); switched to `double` traversal with bounded per-polyline sample density (`5cc47e38f3`) | `LineResample.test.cpp` (`Fine spacing on long segment terminates with bounded points`) |
| **`FUZZ-012`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `ZScoreNormalizationV2.hpp`, `ParamsValidation.hpp` | Negative/NaN `outlier_threshold` inverted `std::clamp` bounds (`-threshold > +threshold`) in `zScoreNormalizationV2` and aborted under `_GLIBCXX_ASSERTIONS`; added post-parse / post-binding `Params::validate()` boundary hooks (`ParamsValidation.hpp`) + `ZScoreNormalizationParamsV2::validate()` (`69b63a3535`) | `ZScoreNormalizationV2.test.cpp` (`Parameter Validation and Non-Finite Pre-Reduction Bindings`) |
| **`FUZZ-013`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `ElementRegistryRegistration.hpp`, `ParameterBindingRegistration.hpp` | Empty-input `pre_reductions` bound `NaN` into `step.params`, causing `rfl::json::write` in provenance serialization and subsequent `applyBindings` passes to throw uncaught `std::runtime_error("nan or inf number is not allowed")` (`69b63a3535`) | `ZScoreNormalizationV2.test.cpp` (`Parameter Validation and Non-Finite Pre-Reduction Bindings`) |
| **`FUZZ-014`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `TensorPCA.cpp`, `TensorICA.cpp`, `TensorTSNE.cpp`, `TensorRobustPCA.cpp` | Called `input.asArmadilloMatrix()` without `input.toArmadillo()` on non-Armadillo `TensorData` backends (`std::logic_error`) and omitted `BitmaskSurvivor1To1` provenance on `NaNPolicy::Drop` (`49ee14b032`) | `TensorPCA.test.cpp` (`converts non-Armadillo dense storage and emits BitmaskSurvivor1To1 on NaNPolicy::Drop`) |
| **`FUZZ-015`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `TSNEOperation.cpp`, `TensorTSNE.cpp` | Tapkee's hardcoded 2D `tsne::QuadTree` suffered ASan `heap-buffer-overflow` when `n_components == 1` or `theta > 0 && n_components != 2` (plus unguarded non-finite/zero-variance inputs) (`49ee14b032`) | `TensorTSNE.test.cpp` (`rejects 1D or non-2D Barnes-Hut dimensions safely without quadtree overflow`) |
| **`FUZZ-016`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `NormalizeTime.hpp` | `shiftDigitalEventSeries` / `normalizeDigitalEventSeriesRelative` dereferenced null `TimeFrame` via `input.view()` when chained after `SwindaleEventDetection` on ordinal `TensorData` (`SEGV`) (`49ee14b032`) | `NormalizeTime.test.cpp` (`rejects non-empty absolute series lacking a TimeFrame`) |
| **`FUZZ-017`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `SwindaleEventDetection.{hpp,cpp}`, `MultichannelTemplateRealigner.cpp` | Unbounded `window_ms * sampling_rate_hz` sample windows (hang/overflow) and `float32` `v * v` overflow in `V2WeightedCOG` (`Inf/Inf = NaN -> INT64_MIN` underflowing `shifted_center` into ASan `heap-buffer-overflow` at `MultichannelTemplateRealigner.cpp:98`) (`49ee14b032`) | `SwindaleEventDetection.test.cpp` (`validates extreme window parameters and large float amplitudes`) |
| **`FUZZ-018`** | 🟢 `fixed` | `production_bug` | `FuzzTest` / `fuzz_transforms_v2_execution` | `TSNEOperation.cpp` | Identical observations across differing constant features caused `zeroMean` division-by-zero `NaN` corruption and OOB `distances[m + 1]` abort in Tapkee `VpTree` | `TSNEOperation.test.cpp` (`rejects identical observations with distinct constant features`) |
| **`FUZZ-019`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `MetamorphicUncertaintyVerifier` | `GaussianPerturbation.cpp`, `CoordinateShiftPerturbation.cpp` | Counterfactual `PointData` perturbation dropped element `EntityId`s (`EntityId{0}`), degrading `RowType::EntityId` `TensorDesign` rows to `Ordinal` during shadow-DAG replay | `MetamorphicUncertaintyVerifier.test.cpp` (`kp1_entity_rows_td`) |
| **`FUZZ-020`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `RowSourceExtractor.cpp`, `BulkSeriesSampler.cpp` | Out-of-bounds `TimeFrameIndex` in `DigitalEventSeries` / `DigitalIntervalSeries` row extraction fell through `TimeFrame::getTimeAtIndex()` to `ClockTicks{0}`, silently aliasing out-of-range rows to `t=0` | `test_compiled_tensor_design_plan.cpp` (`Out-of-bounds event/interval rows emit unresolved sentinels and ContainerCohort omits bogus 1:1 root mapping`) |
| **`FUZZ-021`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TensorDesignFuzzCoverage` | `CompiledRowSource.cpp`, `MetamorphicLineageVerifier.cpp` | `ContainerCohort` emitted `AffineBijection1To1` over `N` slot-0 containers, fabricating cross-container flat-index pairs in `resolveElementToRoots()` and breaking 2-hop cohort Law M1 verification | `test_compiled_tensor_design_plan.cpp` & `MetamorphicLineageVerifier.test.cpp` (`2-hop ContainerCohort -> TensorImputeShortGaps`) |
| **`FUZZ-022`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `SegmentedExecution.hpp`, `ImputeShortGaps.cpp`, `TensorToAnalog.cpp`, `TensorThreePointAngle.cpp` | `RowType::TimeFrameIndex` transforms preferred container `getTimeFrame()` over authoritative `rows().timeFrame()`, introducing spurious gaps under mismatched `output_time_key` | `TensorTemporalNeighbors.test.cpp` (`prefers RowDescriptor TimeFrame over mismatched container TimeFrame`) |
| **`FUZZ-023`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `TensorDesignFuzzCoverage` | `GatherPipelineExecutor.cpp`, `CompiledColumn.cpp` | Single-row `NullContainerOutput` in `executeGatheredRows()` / `CohortScalarColumn` aborted the entire column, poisoning sibling rows with `NaN` under lazy evaluation | `test_compiled_tensor_design_plan.cpp` (`Out-of-bounds event/interval rows emit unresolved sentinels and ContainerCohort omits bogus 1:1 root mapping`) |
| **`FUZZ-024`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `TensorCAR.cpp` | `tensorCARLibTorch()` checked `excluded_set.size() >= num_cols` before bounds-filtering `exclude_channels`, silently ignoring exclusions when out-of-bounds indices inflated set size (or when all valid channels were excluded), and used lower-median instead of midpoint-median on even channel counts | `TensorCAR.test.cpp` (`out-of-bounds exclude_channels, all-excluded rejection, and even-channel Median match across backends`) |
| **`FUZZ-025`** | 🟢 `fixed` | `production_bug` | `ShadowOracle` / `RegistryCommandFuzzer` | `RowDescriptor.{hpp,cpp}`, `TensorData.{hpp,cpp}`, `DataManager.cpp` | `TensorData::setTimeFrame()` left `rows().timeFrame()` pointing at the stale, unbound `TimeFrame` after `DataManager::setTime(..., overwrite=true)` or `setTimeKey()`, causing downstream `TensorDesign` row extraction to read replaced clock ticks while shadow-DAG replay read the new clock | `TensorData.test.cpp` & `test_data_manager.cpp` (`DataManager::setTime overwrite repoints TensorData RowDescriptor TimeFrame and invalidates lazy caches`) |

---

## 3. Detailed Bug Records

### `FUZZ-001` — `MoveByEntityIds::execute()` bypasses storage-ownership and clock guards on empty/self moves

- **Status:** `fixed` (`9469bf5a916eca021e7eb34fda34407fb77daa64`) · **Classification:** `production_bug` · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `RegistryCommandFuzzer`
- **Fingerprint:** `RegistryCommandFuzzer::MoveByEntityIds::PartitionTransfer::shared_entity_id`
- **Active Swarm (`5/21`):** `[ChangeImageSize, FlipEventAtTime, MoveByEntityIds, RunTransformsV2Pipeline, SetTimeFrame]`
- **Diagnosed Location:**
  - `src/Commands/Identity/MoveByEntityIds.cpp` lines `114–132` (early-return shortcut) vs. lines `137` (`clocks_differ && !_params.convert_clock`), `162–166` (`!isStorageContiguous() || isLazy()`), and `211–215` (`isView() || isLazy() || storesRelativeTimes()`).
- **Root Cause & Trigger Condition:**
  1. `RunTransformsV2Pipeline` runs `NormalizeDigitalEventSeries` (`src/TransformsV2/algorithms/Temporal/NormalizeTime.hpp:233`, calling `DigitalEventSeries::createFromRelativeClockTicks(...)`) on `ev_b`, producing a non-owning relative-time `DigitalEventSeries` (`pipe_out_5`) that legitimately borrows upstream `EntityId`s (including `EntityId=50`).
  2. `MoveByEntityIds` is then called with `{"source_key":"pipe_out_5", "destination_key":"ev_b", "convert_clock":false, "entity_ids":[]}`.
  3. Unlike `DeleteByEntityIds.cpp` and `MoveByTimeRange.cpp`, which validate storage-ownership preconditions *before* handling empty/no-op moves, `MoveByEntityIds::execute()` returned `CommandResult::ok()` as soon as `requested_ids.empty()` (or `src_cid == dst_cid`), silently skipping both the `isView() || isLazy() || storesRelativeTimes()` guard and the cross-clock guard.
- **Original Reproducer:**
  ```bash
  WT_FUZZ_SINGLE_SEED=4979340062091529452 WT_FUZZ_STEPS=48 WT_FUZZ_SWARM_FRACTION=0.70 \
      ctest --preset my-clang-release \
      -R "ShadowOracle - 1000-seed randomized RegistryCommandFuzzer" \
      --output-on-failure
  ```
- **Resolution & Regression Test:**
  - Fixed in commit `9469bf5a916eca021e7eb34fda34407fb77daa64` by moving storage-ownership and cross-clock validation above the `src_cid == dst_cid || requested_ids.empty()` fast path.
  - Regression test: `src/Commands/Identity/IdentityCommands.test.cpp` — `"MoveByEntityIds supports explicit IDs, GroupIds, cross-clock conversion, and exact-timestamp undo"` / `SECTION("Storage ownership and cross-clock guards run before empty-ID and self-move shortcuts")`.

---

### `FUZZ-002` — Contiguous intervals in `IntervalLayout::Disjoint` series cause `DeleteByEntityIds::undo()` to coalesce and tombstone unrelated `EntityId`s

- **Status:** `fixed` (`fe5ca424440ed26a35794fac7e1fa37a444897c4`; follow-up binary interval loader fix `8bdf7deb75`) · **Classification:** `production_bug` · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `RegistryCommandFuzzer`
- **Fingerprint:** `RegistryCommandFuzzer::DeleteByEntityIds::PureMint::decreased_element_count`
- **Active Swarm (`7/27`):** `[CopyByEntityIds, DeleteByEntityIds, DeleteData, RunTransformsV2Pipeline, RunTransformsV2PipelineAtTime, SetDigitalEventAtTime, SetImageSize]`
- **Diagnosed Locations:**
  - `src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.cpp#L22-L96` (vector constructors defaulted to `IntervalLayout::Disjoint` without enforcing non-contiguity/non-overlap)
  - `src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.cpp#L171-L197` (`_addEventInternal` coalesces `is_overlapping || is_contiguous`)
  - `src/TransformsV2/algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.cpp#L23-L111` (`current_start > last_kept_end` preserved contiguous intervals `[a, b], [b+1, c]` inside a `Disjoint` series)
  - `src/WhiskerToolbox/Plots/Common/PlotAlignmentWindowPreparation.hpp#L360-L368` (owning-copy fallback dropped `Overlapping` layout)
- **Root Cause & Trigger Condition:**
  1. Step 7 executed `RunTransformsV2Pipeline` with a 1-step `PruneOverlappingIntervals` pipeline on `iv_ovl_a -> iv_ovl_a` (`WholesaleReplacement`). Because `PruneOverlappingIntervals` kept adjacent non-overlapping intervals (`current_start > last_kept_end`), three adjacent intervals (`[a, b]`, `[b+1, c]` = `EntityId{75}`, `[c+1, d]` = `EntityId{76}`) were wrapped in an `IntervalLayout::Disjoint` series via the vector constructor.
  2. Step 22 ran `DeleteByEntityIds({"data_key":"iv_ovl_a","entity_ids":[75],"group_id":1})`, removing the middle interval and leaving 2 intervals (`[a, b]` and `[c+1, d]`).
  3. Step 24 ran `undo(DeleteByEntityIds)`, which called `ptr->addEvent([b+1, c])`. Because `iv_ovl_a` was `IntervalLayout::Disjoint`, `_addEventInternal()` bridged all three intervals into `[a, d]`, shrinking `element_count` from `2 -> 1` and tombstoning pre-existing `EntityId{76}`.
- **Original Reproducer:**
  ```bash
  WT_FUZZ_SINGLE_SEED=4979340062091531729 WT_FUZZ_STEPS=64 WT_FUZZ_SWARM_FRACTION=0.70 \
      ctest --preset my-clang-release \
      -R "ShadowOracle - 1000-seed randomized RegistryCommandFuzzer" \
      --output-on-failure
  ```
- **Resolution & Regression Tests:**
  - Enforced the `IntervalLayout::Disjoint` coalescing invariant (`is_overlapping || is_contiguous`, overflow-safe) directly inside both `DigitalIntervalSeries` vector constructors so construction produces the exact same canonical intervals as incremental `addEvent()` (and updated Doxygen to document `createOverlapping()` for non-coalescing series).
  - Updated `PruneOverlappingIntervals` to return `DigitalIntervalSeries::createOverlapping(...)` (non-coalescing) so adjacent non-overlapping trial windows remain distinct, and updated `PlotAlignmentWindowPreparation::createFilteredIntervalSeries()` to preserve `Overlapping` layout on its owning-copy fallback.
  - Updated existing tests that intentionally construct overlapping or tiled/contiguous epochs (`[0, 4], [5, 9]`, etc.) to use `createOverlapping` / `buildOverlapping`.
  - Regression tests: `src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.test.cpp` (`"DigitalIntervalSeries - IntervalLayout"` — explicit + 200-trial randomized construction/`addEvent()` equivalence for both `Disjoint` and `Overlapping`) and `src/TransformsV2/algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.test.cpp` (adjacent non-overlapping preservation + remove/re-add).

---

### `FUZZ-003` — `AnalogTimeSeries::setData(values, times)` scrambles value-to-timestamp alignment on unsorted inputs

- **Status:** `fixed` (`4fe8da3b43`) · **Classification:** `production_bug` (critical silent data corruption) · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `TransformFuzzCoverage`
- **Fingerprint:** `TransformFuzzCoverage::AnalogTimeSeries::MetamorphicLineage::unsorted_setData_value_time_scramble`
- **Diagnosed Locations:**
  - `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.cpp#L181-L210`
  - `src/TimeFrame/TimeIndexStorage.cpp#L206-L210`
  - `src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/storage/OwningRaggedStorage.hpp#L391-L403`
  - `src/TransformsV2/algorithms/PointCoordinateReduction/PointCoordinateReduction.cpp#L94-L125`
  - `src/TransformsV2/detail/PipelineOutputBuilder.hpp#L128-L137`
- **Root Cause & Trigger Condition:**
  - `OwningRaggedStorage::_insertEntry()` appends out-of-order timestamp blocks at the back (`_blocks_chronological = false`), so `RaggedTimeSeries::elements()` iterates in insertion-block order (e.g., `[t=7, t=2]`).
  - `PointCoordinateReduction` and `PipelineOutputBuilder<AnalogTimeSeries, float>::finalize()` pass those unsorted `(values, times)` vectors to `AnalogTimeSeries::setData(analog_vector, time_vector)`. `setData()` previously stored `analog_vector` unchanged while `SparseTimeIndexStorage` silently sorted `_time_indices`, swapping frame `7`'s value onto frame `2` and vice versa.
- **Resolution & Regression Test:**
  - Added an $O(N)$ `std::ranges::is_sorted(time_vector)` fast path in `AnalogTimeSeries::setData(analog_vector, time_vector)` that stably co-sorts `(time_vector, analog_vector)` via index permutation whenever `time_vector` is unsorted (covering both `setData` and the `(values, times)` constructor).
  - Regression test: `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.test.cpp` — `"AnalogTimeSeries preserves value-to-timestamp alignment for unsorted inputs"`.
  - *(Note: fixing value-to-timestamp sorting unmasked a separate lineage-mapping permutation bug in `TransformsV2`, now tracked as **`FUZZ-008`**.)*

---

### `FUZZ-004` — `shiftDigitalEventSeries()` writes physical `ClockTicks` directly into `TimeFrameIndex` storage

- **Status:** `fixed` (`4fe8da3b43`) · **Classification:** `production_bug` (critical unit/scale corruption) · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `TransformFuzzCoverage`
- **Fingerprint:** `TransformFuzzCoverage::ShiftDigitalEventSeries::MetamorphicLineage::clock_ticks_written_as_timeframe_index`
- **Diagnosed Location:**
  - `src/TransformsV2/algorithms/Temporal/NormalizeTime.hpp#L243-L286`
- **Root Cause & Trigger Condition:**
  - `shiftDigitalEventSeries()` iterated `input.view()` (which converts stored `TimeFrameIndex` values into physical `ClockTicks`, e.g., `frame 7 -> tick 70` on a 10-tick clock), added `params.offset`, and previously constructed `TimeFrameIndex(shifted_event.getValue())` on the original `TimeFrame` without converting `ClockTicks` back to `TimeFrameIndex`, scaling indices by the clock stride and triggering `Index ... out of range for time frame of size 40` warnings.
- **Resolution & Regression Test:**
  - Updated `shiftDigitalEventSeries()` to map shifted physical `ClockTicks` back to `TimeFrameIndex` via `time_frame->getIndexAtTime(shifted_event)` whenever an absolute-time series has a populated `TimeFrame` (preserving relative `ClockTicks` storage unchanged for relative-time inputs).
  - Regression test: `src/TransformsV2/algorithms/Temporal/NormalizeTime.test.cpp` — `"ShiftDigitalEventSeries converts shifted ClockTicks back to TimeFrameIndex"`.

---

### `FUZZ-005` — Sample-index neighbor transforms vs. frame-unit `WindowStencil` on sparse/gapped containers

- **Status:** `fixed` (`97060b164b7ae35d5e4e8500f2f7660bb5f74d39`) · **Classification:** `production_bug` (lineage stencil mismatch) · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `TransformFuzzCoverage`
- **Fingerprint:** `TransformFuzzCoverage::NeighborWindowStencil::MetamorphicLineage::sample_index_vs_frame_unit_stencil`
- **Diagnosed Locations:**
  - `src/TransformsV2/core/TransformCouplingCatalog.cpp#L102-L159`
  - `src/TransformsV2/algorithms/AnalogDifference/AnalogDifference.cpp`
  - `src/TransformsV2/algorithms/TensorCentralDifference/TensorCentralDifference.cpp#L130-L143`
  - `src/TransformsV2/algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.cpp`
- **Root Cause & Trigger Condition:**
  - `AnalogDifference`, `TensorCentralDifference`, and `TensorTemporalNeighbors` read adjacent **storage array rows** (`src_r ± w`) regardless of `TimeFrameIndex` gaps, while `TransformCouplingCatalog` models them with `WindowStencil{.in_clock_ticks = false}` in **`TimeFrameIndex` frame units** (exact on dense unit-stride containers, under-approximated across gaps).
  - Fails Laws M1/M2 on `TensorCentralDifference` over gapped `ten_time` (`t = {2, 10, 20}`), `AnalogDifference` over `ana_sparse` (`t = {1, 4, 9, 15, 22, 29}`), and `SumReduction -> AnalogDifference`.
- **Resolution & Regression Tests:**
  - Added shared Tier-2 `SegmentGapPolicy` (`DerivativeScaling::PerClockTick` default + `PerSample` opt-in) and `detail/SegmentedExecution.hpp` (`GapSegmentsTag`-cached contiguous segmentation + `ShortChunkPolicy` chunk gating).
  - Migrated `AnalogDifference`, `TensorCentralDifference`, and `TensorTemporalNeighbors` to operate strictly within contiguous `ClockTicks` segments with segment-local `Clamp`, and updated `TransformCouplingCatalog` (`GlobalMomentCoupling` when `!respect_gaps`, `ClockTicks` `WindowStencil` when `max_gap_ticks` is set, and `floor(cadence_multiplier)` frame scaling otherwise).
  - Regression tests: `AnalogDifference.test.cpp`, `TensorCentralDifference.test.cpp`, `TensorTemporalNeighbors.test.cpp`, `test_transform_coupling_catalog.test.cpp`, and `ShadowOracle TransformsV2` (zero `FUZZ-005` failures).

---

### `FUZZ-006` — `AnalogIntervalThreshold` / `AnalogEventThreshold` local `WindowStencil` vs. greedy lockout and run-merging cascades

- **Status:** `fixed` (`954fa5860e5fe66e66d627a60385a622ac11c25a`) · **Classification:** `production_bug` (lineage stencil mismatch) · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `TransformFuzzCoverage`
- **Fingerprint:** `TransformFuzzCoverage::AnalogIntervalThreshold::MetamorphicLineage::local_stencil_vs_greedy_run_cascade`
- **Diagnosed Locations:**
  - `src/TransformsV2/core/TransformCouplingCatalog.cpp`
  - `src/TransformsV2/algorithms/AnalogEventThreshold/AnalogEventThreshold.cpp`
  - `src/TransformsV2/algorithms/AnalogIntervalThreshold/AnalogIntervalThreshold.cpp`
- **Root Cause & Trigger Condition:**
  - `TransformCouplingCatalog` declares a local `WindowStencil(lockout_time, min_duration)` for downstream diagnostics, whereas greedy lockout / contiguous threshold-run merging can shift, split, or merge intervals across arbitrarily long runs when non-ancestor samples cross threshold.
  - Fails Law M1 on `AnalogIntervalThreshold`, `AnalogIntervalThreshold -> IntervalToEvent`, and `AnalogIntervalThreshold -> IntervalToEvent -> NormalizeDigitalEventSeriesRelative -> ShiftDigitalEventSeries`.
- **Resolution & Regression Tests:**
  - Updated `TransformCouplingCatalog` to emit `GlobalMomentCoupling` for `AnalogIntervalThreshold` (always) and for `AnalogEventThreshold` whenever `lockout_time > 0` (`PointwiseCoupling` preserved when `lockout_time == 0`).
  - Migrated `AnalogEventThreshold::lockout_time` and `AnalogIntervalThreshold::{lockout_time, min_duration}` to physical `ClockTicks` and replaced `AnalogIntervalThreshold`'s `timestamps[0..2]` step heuristic with `SegmentGapPolicy` + `GapSegmentsTag` (using `DigitalIntervalSeries::createOverlapping` when dense hardware dropouts split adjacent frame indices).
  - Regression tests: `AnalogEventThreshold.test.cpp`, `AnalogIntervalThreshold.test.cpp`, `test_transform_coupling_catalog.test.cpp`, and `ShadowOracle TransformsV2` (`#124` exhaustive single-transform coverage 100% PASS; zero `FUZZ-006` failures in `#125`).

---

### `FUZZ-007` — `DigitalEventSeries` perturbation index crossing in `MetamorphicLineageVerifier` (`NormalizeDigitalEventSeriesRelative`)

- **Status:** `fixed` (`f5b4cd2db10fd908a7c1861f24ee2bc295b9c368`) · **Classification:** `oracle_spec_bug` · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `TransformFuzzCoverage`
- **Fingerprint:** `TransformFuzzCoverage::NormalizeDigitalEventSeriesRelative::MetamorphicLineage::chained_law_m1_index_shift`
- **Diagnosed Location:**
  - `tests/Entity/oracle_v2/MetamorphicLineageVerifier.cpp#L179-L235`
- **Root Cause & Trigger Condition:**
  - `cloneWithPerturbedElements()` perturbed `DigitalEventSeries` events via `delta ∈ {1, -1, 2, -2, 3, -3}` without restricting shifted candidates to remain strictly between adjacent unperturbed events. When a non-ancestor jumped past an unperturbed ancestor in sorted timestamp order, the ancestor's flat index shifted while `size()` stayed unchanged, causing `digestPreserved()` to report a false-positive Law M1 violation on `NormalizeDigitalEventSeriesRelative -> NormalizeDigitalEventSeriesRelative`.
- **Resolution & Regression Tests:**
  - Bounded each perturbed `DigitalEventSeries` candidate in `cloneWithPerturbedElements()` by `prev_unperturbed[i] < cand < next_unperturbed[i]` (falling back to dropping the event when no order-preserving shift exists).
  - Regression tests: `tests/Entity/oracle_v2/MetamorphicLineageVerifier.test.cpp` (densely packed `DigitalEventSeries` through chained `NormalizeDigitalEventSeriesRelative`) and `ShadowOracle TransformsV2` (`31 / 31` `ShadowOracle` tests PASS).

---

### `FUZZ-008` — Unsorted `RaggedTimeSeries -> AnalogTimeSeries` lineage permutation mismatch in `TransformPipeline` / `DataManagerIntegration`

- **Status:** `fixed` (`1e769c45c9b97228464b42108aca6d9ea6e4e25a`) · **Classification:** `production_bug` (lineage mapping permutation) · **First Seen:** `2026-12-22`
- **Engine / Target:** `ShadowOracle` / `TransformFuzzCoverage`
- **Fingerprint:** `TransformFuzzCoverage::RaggedToAnalogLineage::MetamorphicLineage::unsorted_block_order_vs_sorted_analog_mapping`
- **Diagnosed Locations:**
  - `src/TransformsV2/core/TransformPipeline.hpp` (`TransformPipeline::executeImpl`)
  - `src/TransformsV2/core/TransformPipeline.cpp` (`executePipelineInternal`, `deriveContainerTransformMapping`, `composeSequentialMappings`)
  - `src/TransformsV2/core/DataManagerIntegration.cpp` (`executeContainerTransform`)
- **Root Cause & Trigger Condition:**
  - Unmasked after fixing `FUZZ-003`: `OwningRaggedStorage` and `OwningRaggedAnalogStorage` store out-of-order timestamp blocks in insertion order (e.g., `[t=12, t=3, t=25, t=8, t=2]`), while `AnalogTimeSeries::setData` co-sorts `(times, values)` into chronological order (`[t=2, t=3, t=8, t=12, t=25]`).
  - `TransformPipeline::executeImpl` emitted `TimeGroupedMapping` RLE in unsorted block order, container-transform dispatch in `TransformPipeline.cpp` and `DataManagerIntegration.cpp` assumed `in_count == out_count` implied identity `AffineBijection1To1`, and `composeSequentialMappings` lacked `PiecewiseRunMap` composition.
  - Failed Laws M1 and M2 on `PointCoordinateReduction`, `PointCoordinate -> SumReduction`, and `ExtractLine* / CalculateMaskAreaWithContext -> SumReduction`.
- **Resolution & Regression Test:**
  - Updated `TransformPipeline::executeImpl` to track per-frame `(time, src_flat_start, src_count)`, monotonicity, and dropped frames: keeps the compact `TimeGroupedMapping` RLE fast path when strictly sorted with no dropped frames, and stably sorts by `TimeFrameIndex` (for `AnalogTimeSeries`) and emits `PiecewiseRunMap::fromIndexPairs(...)` otherwise.
  - Added `deriveContainerTransformMapping(input, output)` shared by `TransformPipeline.cpp` and `DataManagerIntegration.cpp` to emit exact `PiecewiseRunMap` (unsorted), `AffineBijection1To1` (sorted 1-per-frame), or `TimeGroupedMapping` RLE (sorted multi-per-frame) for ragged-to-`AnalogTimeSeries` reductions, and extended `composeSequentialMappings` to delegate `PiecewiseRunMap` compositions to `composeFlatIndexMappings` (plus preserve `TimeGroupedMapping` RLE across trailing identity `AffineBijection1To1`).
  - Regression test: `tests/TransformsV2/test_transform_lineage_integration.test.cpp` — `"TransformsV2 Lineage - Unsorted ragged container to AnalogTimeSeries preserves chronological provenance"`.

---

### `FUZZ-009`..`FUZZ-011` — Stage 1 `TransformFuzzCoverage` Burn Findings (`5cc47e38f3`)

- **`FUZZ-009` (`IntervalToEvent.cpp`, `NormalizeTime.hpp`):** Populated `*ctx.output_mapping` with exact `PiecewiseRunMap` provenance whenever `IntervalToEvent` (`end`/`center` on `Overlapping` intervals) or `shiftDigitalEventSeries` (boundary clamping / coarse clock bins) reorders or deduplicates output events.
- **`FUZZ-010` (`TensorTemporalNeighbors.cpp`):** Added overflow-safe output column (`4096`) and total element (`16,777,216`) bounds in `TensorTemporalNeighbors` plus `hard_rss_limit_mb=2048` in `fuzz_asan_defaults.cpp` to prevent exponential `O(K^M)` OOM allocations across chained steps.
- **`FUZZ-011` (`line_resampling.cpp`, `parametric_polynomial_utils.cpp`):** Replaced `float32` distance accumulation in `resample_line_points` with `double` traversal and bounded per-polyline sample density so fine `target_spacing` (`1e-5f`) on segments `> 256 px` cannot stall on float32 ULP rounding.

---

### `FUZZ-012`..`FUZZ-017` — Stage 2 Coverage-Guided `fuzz_transforms_v2_execution` Bring-Up Findings (`69b63a3535`, `49ee14b032`)

- **`FUZZ-012` (`ZScoreNormalizationV2.hpp`, `ParamsValidation.hpp`):** Negative or `NaN` `outlier_threshold` inverted `std::clamp(z, -threshold, +threshold)` bounds and aborted under `-D_GLIBCXX_ASSERTIONS`. Added STL-only `Params::validate()` post-parse, post-binding (`PipelineValueStore`), and pre-batch executor hooks in `ParamsValidation.hpp` alongside `ZScoreNormalizationParamsV2::validate() const`, keeping the per-sample inner loop free of parameter clamping.
- **`FUZZ-013` (`ElementRegistryRegistration.hpp`, `ParameterBindingRegistration.hpp`):** Empty-input `pre_reductions` (`MeanValueRaw`, `StdValueRaw`) bound `NaN` into float fields of `step.params`; subsequent `ElementRegistry::serializeParameters` (provenance emission) and `applyBindings` calls invoked `rfl::json::write` without `YYJSON_WRITE_INF_AND_NAN_AS_NULL`, throwing uncaught `std::runtime_error`. Enabled `YYJSON_WRITE_INF_AND_NAN_AS_NULL` / non-finite scrubbing at both serialization seams.
- **`FUZZ-014` (`TensorPCA.cpp`, `TensorICA.cpp`, `TensorTSNE.cpp`, `TensorRobustPCA.cpp`):** Converted non-Armadillo `TensorData` inputs (`DenseTensorStorage`, `LazyColumnTensorStorage`) via `input.toArmadillo()` prior to `asArmadilloMatrix()`, and emitted `BitmaskSurvivor1To1` provenance on `ctx.output_mapping` under `NaNPolicy::Drop`.
- **`FUZZ-015` (`TSNEOperation.cpp`, `TensorTSNE.cpp`):** Tapkee's Barnes-Hut t-SNE hardcodes a 2D `tsne::QuadTree`, causing an ASan `heap-buffer-overflow` when `n_components == 1` or `(theta > 0.0 && n_components != 2)`. Enforced `n_components >= 2`, `(theta == 0.0 || n_components == 2)`, finite `perplexity >= 1.0`, `theta in [0.0, 1.0)`, finite features, and non-zero variance.
- **`FUZZ-016` (`NormalizeTime.hpp`):** Guarded `shiftDigitalEventSeries` and `normalizeDigitalEventSeriesRelative` against non-empty absolute-time `DigitalEventSeries` lacking an attached `TimeFrame` (produced when `SwindaleEventDetection` runs on an ordinal `TensorData`), preventing a null `TimeFrame` dereference inside `input.view()`.
- **`FUZZ-017` (`SwindaleEventDetection.{hpp,cpp}`, `MultichannelTemplateRealigner.cpp`):** Added `SwindaleEventDetectionParams::validate() const` capping `window_ms * sampling_rate_hz` discrete sample windows, filtered non-finite samples before `std::nth_element` in `computeChannelMAD`, promoted `V2WeightedCOG` energy accumulation to `double` with `[t_start, t_end]` clamping (fixing `v * v -> +Inf -> Inf/Inf = NaN -> INT64_MIN` signed underflow into `MultichannelTemplateRealigner::computeCrossCorrelation`), and hardened `MultichannelTemplateRealigner` against `int64_t` shift wraparound and `int` window-length overflow.
- **`FUZZ-018` (`TSNEOperation.cpp`):** Rejected matrices whose observations are identical across rows across differing constant feature columns (preventing `zeroMean` division-by-zero `NaN` corruption in Tapkee's `VpTree::search` / `computeGaussianPerplexity`).

---

### `FUZZ-019` — Counterfactual `PointData` perturbation dropping element `EntityId`s during `CompiledShadowDag` `TensorDesign` replay

- **Status:** `fixed` · **Classification:** `production_bug` (counterfactual identity loss) · **First Seen:** `2026-12-31`
- **Engine / Target:** `ShadowOracle` / `MetamorphicUncertaintyVerifier`
- **Fingerprint:** `MetamorphicUncertaintyVerifier::LawU2::PointDataEntityIdDroppedOnPerturbation::EntityTimestamp_input_type_mismatch`
- **Diagnosed Locations:**
  - `src/Diagnostics/Perturbations/GaussianPerturbation.cpp` (`perturbPointDataIsotropicGaussian`)
  - `src/Diagnostics/Perturbations/CoordinateShiftPerturbation.cpp` (`shiftPointDataAxis`)
- **Root Cause & Trigger Condition:**
  - Both perturbation functions rebuilt counterfactual `PointData` instances from `std::vector<std::pair<TimeFrameIndex, Point2D<float>>>`, zeroing element `EntityId`s to `EntityId{0}` on non-zero-noise draws/shifts. Replaying a `TensorDesign` with `RowSourceKind::DataContainer` over that `PointData` degraded `RowType::EntityId` rows to `RowType::Ordinal` and failed `EntityTimestamp` column steps.
- **Resolution & Regression Test:**
  - Migrated `perturbPointDataIsotropicGaussian` and `shiftPointDataAxis` to `PointData::builder()` + `appendWithEntityId(elem.time(), p, elem.id())`, preserving 1:1 element `EntityId`s on detached overlay payloads with zero `EntityRegistry` allocations.
  - Regression test: `tests/Entity/oracle_v2/MetamorphicUncertaintyVerifier.test.cpp` (`kp1_entity_rows_td`).

---

### `FUZZ-020`..`FUZZ-023` — Stage 1 `TensorDesign` & `RegistryCommandFuzzer` Burn Findings

- **`FUZZ-020` (`RowSourceExtractor.cpp`, `BulkSeriesSampler.cpp`):** Bounds-checked bound-clock `TimeFrameIndex` extraction for `DigitalEventSeries`, `DigitalIntervalSeries`, and `TimeIndexStorage` row sources so out-of-range indices after clock truncation emit `kUnresolvedSentinelTick` (`INT64_MIN`) / canonical inverted intervals (`{1, 0}`) instead of silently aliasing to `ClockTicks{0}`, and guarded `INT64_MIN` in `BulkSeriesSampler` when `series_tf == nullptr`.
- **`FUZZ-021` (`CompiledRowSource.cpp`, `MetamorphicLineageVerifier.cpp`):** Changed `ContainerCohort` row provenance from `AffineBijection1To1` to empty `PiecewiseRunMap{}` (preventing fabricated cross-container `(member_k, j)` root mappings) and added multi-hop `ContainerCohort` resolution in `MetamorphicLineageVerifier`.
- **`FUZZ-022` (`SegmentedExecution.hpp`, `ImputeShortGaps.cpp`, `TensorToAnalog.cpp`, `TensorThreePointAngle.cpp`):** Preferred `input.rows().timeFrame()` over `input.getTimeFrame()` for `RowType::TimeFrameIndex` tensors so a mismatched container `output_time_key` cannot inject spurious temporal gaps.
- **`FUZZ-023` (`GatherPipelineExecutor.cpp`, `CompiledColumn.cpp`):** Degraded per-row `NullContainerOutput` in `executeGatheredRows()` and `CohortScalarColumn` to `quiet_NaN` instead of aborting the whole column and poisoning sibling rows.
- **`FUZZ-024` (`TensorCAR.cpp`):** Built `included_indices` before checking `empty()` / `all_included` in `tensorCARLibTorch()` (matching Armadillo's bounds-filtered exclusion and all-excluded `nullptr` contract) and computed NaN-propagating midpoint medians on even channel counts so LibTorch and Armadillo backends agree numerically.
- **`FUZZ-025` (`RowDescriptor.{hpp,cpp}`, `TensorData.{hpp,cpp}`, `DataManager.cpp`):** Added `RowDescriptor::setTimeFrame()` and `TensorData::replaceRowTimeFrame()` (with lazy-column cache invalidation), populated null `TimeFrameIndex`/`Interval` row clocks in `TensorData::setTimeFrame()`, and updated `DataManager::setTime(..., overwrite=true)` and `DataManager::setTimeKey()` to repoint matching `TensorData` row-descriptor clocks (including cross-clock tensors whose `rows().timeFrame()` referenced an overwritten clock) and notify observers safely after the loop.

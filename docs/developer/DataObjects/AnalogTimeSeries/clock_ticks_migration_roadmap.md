# `AnalogTimeSeries` — `ClockTicks` Query & View Migration Roadmap

> **Scope:** `AnalogTimeSeries` (`src/DataObjects/AnalogTimeSeries/Analog_Time_Series.hpp/.cpp`) and its 9 production consumer files (including unifying `GatherResult` and `DataManagerTemporalSubset` on `ClockTicksViewableDataType`).  
> **Goal:** Bring `AnalogTimeSeries` to parity with the completed [`RaggedTimeSeries`](../RaggedTimeSeries/clock_ticks_migration_roadmap.md) and [`DigitalTimeSeries`](../DigitalTimeSeries/clock_ticks_migration_roadmap.md) `ClockTicks` migrations: add concise physical `ClockTicks` / `ClockTicksInterval` query and `createView` APIs (with `ClockTicksValuePoint` elements for `viewInRange`), migrate all 9 production files and ~16 test/benchmark files, delete the legacy 3-arg `(..., TimeFrame const * / &)` overloads, and privatize all naked `TimeFrameIndex` query/`createView` overloads.  
> **Related Docs:** [`RaggedTimeSeries` `ClockTicks` Roadmap (Completed)](../RaggedTimeSeries/clock_ticks_migration_roadmap.md) · [`DigitalTimeSeries` `ClockTicks` Roadmap (Completed)](../DigitalTimeSeries/clock_ticks_migration_roadmap.md) · [Temporal Gap Semantics (`ClockTicks` Architecture)](../../TimeFrame/temporal_gap_semantics.qmd)

---

## 1. Current State & Locked-In Design Decisions

Unlike `RaggedTimeSeries` and `DigitalTimeSeries`, `AnalogTimeSeries` is **strictly immutable after construction** (`setData(...)` is already `private`; all construction goes through bulk vector/map/range constructors or `createMemoryMapped` / `createFromView` / `createFromStorage`). It currently has **zero** `ClockTicks` / `ClockTicksInterval` query or view overloads:

- **Point lookup:** `getAtTime(TimeFrameIndex)` — 3 production files (4 calls).
- **Range queries:** Three verbose, overlapping families (`getDataInTimeFrameIndexRange`, `getTimeValueRangeInTimeFrameIndexRange`, `getTimeValueSpanInTimeFrameIndexRange`), each duplicated with a 2-arg naked `TimeFrameIndex` overload and a 3-arg `(..., TimeFrame const * / &)` cross-clock overload — 6 production files (10 calls).
- **CoW view factory:** `createView(source, TimeFrameIndex, TimeFrameIndex)` — the **last** container keeping legacy `ViewableDataType` alive in `GatherResult.hpp` and a special-case branch in `DataManagerTemporalSubset.cpp`.
- *(Note: `RaggedAnalogTimeSeries` inherits `RaggedTimeSeries<float, false>` and was already migrated in the `RaggedTimeSeries` roadmap.)*

### Locked-In Design Decisions

1. **Concise `ClockTicks` / `ClockTicksInterval` method names (replacing verbose `...InTimeFrameIndexRange`):**
   - `getAtTime(ClockTicks, ClockLookupMode = ClockLookupMode::Nearest)` → `std::optional<float>`
   - `getDataInRange(ClockTicksInterval)` / `getDataInRange(ClockTicks, ClockTicks)` → `std::span<float const>` *(zero-copy sub-span)*
   - `viewInRange(ClockTicksInterval)` / `viewInRange(ClockTicks, ClockTicks)` → lazy range of `ClockTicksValuePoint`
   - `getTimeValueSpanInRange(ClockTicksInterval)` / `getTimeValueSpanInRange(ClockTicks, ClockTicks)` → `TimeValueSpanPair`
   - `createView(source, ClockTicksInterval)` / `createView(source, ClockTicks, ClockTicks)` → zero-copy CoW view
2. **Physical `ClockTicksValuePoint` element type for `viewInRange` (Option B):**
   - `viewInRange(ClockTicksInterval)` yields `AnalogTimeSeries::ClockTicksValuePoint` (`ClockTicks time()`, `float value()`), satisfying `ClockTimeSeriesElement` and `ClockValueElement<ClockTicksValuePoint, float>` in `TimeSeriesConcepts.hpp`.
   - Resolves stored sample indices through `_time_frame` on demand (falling back 1:1 to `ClockTicks{idx.getValue()}` when unbound), allowing `CorePlotting/TimeSeriesMapper.hpp` and `DataViewer_Widget/SceneBuildingHelpers.cpp` to consume `tv_point.time()` directly without calling `physicalTimeAtDataIndex(...)` on every sample.
3. **Consistent temporal resolution rules (matching `RaggedTimeSeries` and `DigitalTimeSeries`):**
   - **Point query (`getAtTime`):** Resolves `ClockTicks` against `_time_frame` via `TimeFrame::resolveIndexAtTime(ticks, mode)` (`ClockLookupMode::Nearest` default, `ClockLookupMode::Exact` opt-in; 1:1 fallback when `_time_frame == nullptr`; `std::nullopt` on 0-frame clock or `Exact` miss), then performs exact lookup in `_time_storage`.
   - **Range queries & `createView` (`getDataInRange`, `viewInRange`, `getTimeValueSpanInRange`, `createView`):** Uses exact inclusive frame-range resolution (`_resolveClockTicksRange(ClockTicksInterval)` — empty result on inverted intervals, 0-frame clock, or out-of-range bounds; 1:1 fallback when `_time_frame == nullptr`).
4. **Index-space construction & persistence seams stay unchanged:**
   - Constructors (`vector<float> + vector<TimeFrameIndex>`, `map<int, float>`, `vector<float> + size_t`, range ctor), `createMemoryMapped`, `createFromView`, `createFromStorage`.
   - Whole-buffer/array-index accessors: `getAnalogTimeSeries()`, `getNumSamples()`, `getTimeStorage()`, `getTimeSeries()`, `viewTimeValueRange(DataArrayIndex, DataArrayIndex)`, `view()`, `viewValues()`, `elements()`, `elementsView()`, `getAllSamples()`.

---

## 2. Architecture Specification (Parnas + LLVM + Google Style)

### 2.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **`AnalogTimeSeries` (`Tier 1` — `src/DataObjects/AnalogTimeSeries/`):**
  - **Owns:** Resolving caller-supplied `ClockTicks` / `ClockTicksInterval` against `_time_frame` into internal `TimeIndexStorage` (`DenseTimeIndexStorage` / `SparseTimeIndexStorage`) and `AnalogDataStorageWrapper` (`Vector`, `View`, `MemoryMapped`, `TensorColumn`, `LazyView`) range/point queries and CoW views.
  - **Hides:** Dense vs. sparse sample indexing, contiguous span slicing, and `TimeFrame` index-to-clock translation behind physical `ClockTicks` boundaries.
  - **Per-Element Memory Cost:** `0 B` on hot sample buffers (`float` contiguous arrays and dense/sparse `TimeIndexStorage` are untouched).
  - **Non-Goals / Forbidden Knowledge:** Never depends on `DataManager`, `TimeKey`, `TimePosition`, `TableView`, `CorePlotting`, `TransformsV2`, Qt widgets, or test harnesses. **Zero Tier-0 edits required.**
- **Tier 2 / Tier 3 Callers (`CorePlotting`, `DataManager`, `GatherResult`, `TransformsV2`, `PythonBridge`, `WhiskerToolbox`):**
  - **Own:** Passing physical `ClockTicks` / `ClockTicksInterval` across container boundaries without fetching `analog->getTimeFrame()` or passing `TimeFrame const *` / `TimeFrame const &` into queries.

### 2.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `AnalogTimeSeries` | `1` | `Analog_Time_Series.hpp`: add `ClockTicksValuePoint`, `getAtTime(ClockTicks, ClockLookupMode)`, `getDataInRange`, `viewInRange`, `getTimeValueSpanInRange`, `createView(source, ClockTicksInterval / ClockTicks, ClockTicks)`; delete 3-arg `TimeFrame const * / &` overloads; privatize 2-arg naked `TimeFrameIndex` query/`createView` overloads | `None` (already links `TimeFrame`) | `DataObjects` + downstream consumers |
| `GatherResult` | `2` | `GatherResult.hpp`: route `AnalogTimeSeries` through `ClockTicksViewableDataType`; retire legacy `ViewableDataType` (`TimeFrameIndex`) concept | `None` | `GatherResult` + `TransformsV2` / plots |
| `CorePlotting` | `2` | `TimeSeriesMapper.hpp`, `ResolveFeatureColors.cpp`: use `viewInRange(ClockTicksInterval)` + `tv.time()` and `getAtTime(ClockTicks)` | `None` | `CorePlotting` + plotting widgets |
| `DataManager` / `TransformsV2` / `PythonBridge` | `2` | Migrate `AnalogDataAdapter`, `DataManagerTemporalSubset`, `analog_interval_peak`, `AnalogIntervalPeak`, `TensorColumnBuilders`, `bind_analog.cpp` to `ClockTicks` | `None` | Per-module incremental |
| `WhiskerToolbox` | `3` | `DataViewer_Widget/Rendering/SceneBuildingHelpers.cpp`: use `viewInRange(ClockTicksInterval)` + `point.time()` | `None` | Leaf GUI target |

*Layering check:* Strict downward DAG (`Tier 3 -> Tier 2 -> Tier 1 -> Tier 0`), `0` new CMake dependencies, `0` Tier-0 changes, `0 B` per-element storage overhead, and zero `tests/` vocabulary under `src/`.

### 2.3 Literal C++ Header Sketch (Google Style)

```cpp
// MODIFY: src/DataObjects/AnalogTimeSeries/Analog_Time_Series.hpp
// Target public temporal query & view surface (all live queries and CoW views use ClockTicks).
class AnalogTimeSeries : public ObserverData {
public:
    /// Physical-time sample element satisfying ClockTimeSeriesElement & ClockValueElement<..., float>.
    struct ClockTicksValuePoint {
        ClockTicks clock_ticks{ClockTicks(0)};
        float _value{0.0f};

        constexpr ClockTicksValuePoint() = default;
        constexpr ClockTicksValuePoint(ClockTicks ticks, float val) noexcept
            : clock_ticks(ticks),
              _value(val) {}

        [[nodiscard]] constexpr ClockTicks time() const noexcept { return clock_ticks; }
        [[nodiscard]] constexpr float value() const noexcept { return _value; }
    };

    // --- CoW view factories (physical ClockTicks inclusive bounds) ---
    // @perf_role AnalogTimeSeries::zero_copy_view
    [[nodiscard]] static std::shared_ptr<AnalogTimeSeries> createView(
            std::shared_ptr<AnalogTimeSeries const> const & source,
            ClockTicksInterval const & interval);

    [[nodiscard]] static std::shared_ptr<AnalogTimeSeries> createView(
            std::shared_ptr<AnalogTimeSeries const> const & source,
            ClockTicks start_time,
            ClockTicks end_time);

    // --- Point lookup (Nearest default, Exact opt-in; 1:1 fallback when unbound) ---
    [[nodiscard]] std::optional<float> getAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    // --- Zero-copy contiguous value sub-span in inclusive physical ClockTicks bounds ---
    // @perf_role AnalogTimeSeries::range_query
    [[nodiscard]] std::span<float const> getDataInRange(ClockTicksInterval const & interval) const;
    [[nodiscard]] std::span<float const> getDataInRange(ClockTicks start_time, ClockTicks end_time) const;

    // --- Lazy physical (ClockTicks, float) view in inclusive physical ClockTicks bounds ---
    [[nodiscard]] auto viewInRange(ClockTicksInterval const & interval) const; // yields ClockTicksValuePoint
    [[nodiscard]] auto viewInRange(ClockTicks start_time, ClockTicks end_time) const;

    // --- Paired contiguous value span + storage TimeIndexRange in inclusive ClockTicks bounds ---
    [[nodiscard]] TimeValueSpanPair getTimeValueSpanInRange(ClockTicksInterval const & interval) const;
    [[nodiscard]] TimeValueSpanPair getTimeValueSpanInRange(ClockTicks start_time, ClockTicks end_time) const;

    // DELETE in Pass 2.2:
    //   getDataInTimeFrameIndexRange(TimeFrameIndex, TimeFrameIndex, TimeFrame const *)
    //   getTimeValueRangeInTimeFrameIndexRange(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)
    //   getTimeValueSpanInTimeFrameIndexRange(TimeFrameIndex, TimeFrameIndex, TimeFrame const *)

private:
    [[nodiscard]] std::optional<TimeFrameIndex> _resolveClockTicks(
            ClockTicks time, ClockLookupMode mode = ClockLookupMode::Nearest) const;
    [[nodiscard]] std::optional<TimeFrameInterval> _resolveClockTicksRange(
            ClockTicksInterval const & interval) const;

    // Privatized internal index-space implementations in Pass 2.2:
    [[nodiscard]] std::optional<float> getAtTime(TimeFrameIndex time) const;
    [[nodiscard]] std::span<float const> getDataInTimeFrameIndexRange(
            TimeFrameIndex start_time, TimeFrameIndex end_time) const;
    [[nodiscard]] TimeValueSpanPair getTimeValueSpanInTimeFrameIndexRange(
            TimeFrameIndex start_time, TimeFrameIndex end_time) const;
    [[nodiscard]] static std::shared_ptr<AnalogTimeSeries> createView(
            std::shared_ptr<AnalogTimeSeries const> const & source,
            TimeFrameIndex start_time,
            TimeFrameIndex end_time);
};
```

### 2.4 Alternatives Considered (Tier-1 Modification Justification)

- **External free-function / sidecar clock-conversion adapter (Rejected):** Keeping `(TimeFrameIndex, TimeFrameIndex, TimeFrame const *)` public on `AnalogTimeSeries` and wrapping it externally forces every Tier-2/3 consumer (`CorePlotting`, `DataViewer_Widget`, `TableView`, `TransformsV2`, `GatherResult`) to carry clock-conversion boilerplate while leaving naked `TimeFrameIndex` queries publicly callable, preventing compile-time enforcement of the `ClockTicks` boundary. `AnalogTimeSeries` already owns `_time_frame` and links Tier-0 `TimeFrame`, so resolving `ClockTicks` inside the container matches `RaggedTimeSeries` and `DigitalTimeSeries` with zero new dependencies and zero per-sample storage cost.
- **Returning `TimeValuePoint` (`TimeFrameIndex`) from `viewInRange` instead of `ClockTicksValuePoint` (Rejected):** Forces rendering callers (`TimeSeriesMapper.hpp`, `SceneBuildingHelpers.cpp`) to keep manual `physicalTimeAtDataIndex(series_tf, query_tf, tv_point.time_frame_index)` helpers and diverges from `DigitalEventSeries::viewInRange` / `DigitalIntervalSeries::viewInRange` which already yield physical `ClockTicks` elements.

---

## 3. Repository-Wide Caller Audit

*(Excludes `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.{hpp,cpp}` internals.)*

| Method | Current Input Signature | Prod Files | Prod Calls | Test/Bench Files | Test/Bench Calls | Action |
| :--- | :--- | ---: | ---: | ---: | ---: | :--- |
| `getAtTime` | `(TimeFrameIndex)` | 3 | 4 | ~4 | ~15 | Add `getAtTime(ClockTicks, ClockLookupMode)`, migrate & privatize |
| `getDataInTimeFrameIndexRange` | `(TFI, TFI[, TimeFrame const *])` | 2 | 2 | ~10 | ~50 | Add `getDataInRange(ClockTicksInterval / ClockTicks, ClockTicks)`, delete 3-arg, privatize 2-arg |
| `getTimeValueRangeInTimeFrameIndexRange` | `(TFI, TFI[, TimeFrame const &])` | 2 | 4 | ~3 | ~9 | Add `viewInRange(ClockTicksInterval / ClockTicks, ClockTicks)` yielding `ClockTicksValuePoint`, delete 3-arg & 2-arg |
| `getTimeValueSpanInTimeFrameIndexRange` | `(TFI, TFI[, TimeFrame const *])` | 2 | 4 | ~2 | ~11 | Add `getTimeValueSpanInRange(ClockTicksInterval / ClockTicks, ClockTicks)`, delete 3-arg, privatize 2-arg |
| `createView` | `(source, TFI, TFI)` | 2 | 2 | ~9 | ~39 | Add `createView(source, ClockTicksInterval / ClockTicks, ClockTicks)`, unify `GatherResult` & `DataManagerTemporalSubset`, privatize 3-arg TFI |

---

## 4. Step-by-Step Migration Passes

### Pass 0 — Foundations (Zero Behavior Change)
- [x] **0.1 Add `ClockTicks` / `ClockTicksInterval` interface to `AnalogTimeSeries`:**
  - Add `AnalogTimeSeries::ClockTicksValuePoint` (satisfying `ClockTimeSeriesElement` and `ClockValueElement<ClockTicksValuePoint, float>`).
  - Add private `_resolveClockTicks(ClockTicks, ClockLookupMode)` and `_resolveClockTicksRange(ClockTicksInterval)` (1:1 fallback when `_time_frame == nullptr`; empty/nullopt on inverted intervals, 0-frame clock, or out-of-range bounds).
  - Add public `getAtTime(ClockTicks, ClockLookupMode = Nearest)`, `getDataInRange(ClockTicksInterval)` / `(ClockTicks, ClockTicks)`, `viewInRange(ClockTicksInterval)` / `(ClockTicks, ClockTicks)`, `getTimeValueSpanInRange(ClockTicksInterval)` / `(ClockTicks, ClockTicks)`, and `createView(source, ClockTicksInterval)` / `(source, ClockTicks, ClockTicks)`.
  - Add unit tests in `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.test.cpp` (covering `Nearest`, `Exact`, sparse gaps, unbound 1:1 fallback, empty clock, cross-clock resolution, and `ClockTicksValuePoint` iteration) and `static_assert` concept checks in `tests/DataManager/utils/TimeSeriesConcepts.test.cpp`.

---

### Pass 1 — Migrate All 9 Production Callers
- [x] **1.1 Query & Range Callers (7 files):**
  - `src/CorePlotting/FeatureColor/ResolveFeatureColors.cpp` (line 34): project `point_times[i]` through `point_time_frame` → `ats->getAtTime(ticks)`.
  - `src/CorePlotting/Mappers/TimeSeriesMapper.hpp` (lines 303, 370): project visible range through `query_time_frame` → `series.viewInRange(ticks_range)` and read `tv_point.time()` directly.
  - `src/WhiskerToolbox/DataViewer_Widget/Rendering/SceneBuildingHelpers.cpp` (lines 100, 307): project visible range through `master_time_frame` → `series.viewInRange(ticks_range)` and read `point.time()` directly.
  - `src/DataManager/utils/TableView/adapters/AnalogDataAdapter.cpp` (line 34): project `[start, end]` through `target_timeFrame` → `m_analogData->getDataInRange(ticks_range)`.
  - `src/DataManager/transforms/AnalogTimeSeries/Analog_Interval_Peak/analog_interval_peak.cpp` (lines 101–102) & `src/TransformsV2/algorithms/AnalogIntervalPeak/AnalogIntervalPeak.cpp` (lines 101–102): project search range to `ClockTicksInterval` → `getTimeValueSpanInRange(ticks_range)`.
  - `src/TransformsV2/core/TensorColumnBuilders.cpp` (lines 317, 359): project row/offset index through `src->getTimeFrame()` → `src->getAtTime(ticks, ClockLookupMode::Exact)` (matching the `RaggedAnalogTimeSeries` branch).
- [x] **1.2 `createView` Unification & Python Bindings (3 files):**
  - `src/DataManager/utils/DataManagerTemporalSubset.cpp` (line 57): fold `AnalogTimeSeries` into the unified `ClockTicks` `T::createView` branch.
  - `src/GatherResult/GatherResult.hpp`: route `AnalogTimeSeries` through `ClockTicksViewableDataType` and delete the now-obsolete `ViewableDataType` (`TimeFrameIndex`) concept.
  - `src/python_bindings/bind_analog.cpp` & `bindings.test.cpp`: expose primary `ClockTicks` / `ClockTicksInterval` overloads for `getAtTime` and `getDataInRange`, keeping backwards-compatible `TimeFrameIndex` overloads delegating through `resolveIndexForSelf` → public `ClockTicks` C++ API.

---

### Pass 2 — Test/Benchmark Migration & Final Privatization Gate
- [ ] **2.1 Migrate Tests, Oracle Tables, Contracts, & Benchmarks (~16 files):**
  - `src/DataObjects/AnalogTimeSeries/Analog_Time_Series.test.cpp`, `src/DataObjects/AnalogTimeSeries/utils/statistics.test.cpp`, `src/DataManager/utils/filter/filter.test.cpp`, `src/TransformsV2/algorithms/TensorToAnalog/TensorColumnAnalogStorage.test.cpp`.
  - `tests/DataManager/cow_view_safety.test.cpp`, `tests/Entity/oracle_v2/method_tables/AnalogMethodTable.cpp`, `tests/Entity/oracle_v2/CowViewIsolationVerifier.cpp`, `tests/Entity/oracle_v2/CowViewIsolationVerifier.test.cpp`, `tests/Entity/oracle_v2/IdentitySnapshot.test.cpp`.
  - `benchmark/contracts/CowViewContracts.test.cpp`, `benchmark/contracts/DataObjectsContracts.test.cpp`, `benchmark/scaling/DataObjectsScaling.benchmark.cpp`, and the 6 `benchmark/adhoc/rendering/bm_*.cpp` files.
- [ ] **2.2 Final Lock-In & Privatization Gate:**
  - Delete the three 3-arg `(..., TimeFrame const * / &)` cross-clock overloads and `getTimeValueRangeInTimeFrameIndexRange`.
  - Move `getAtTime(TimeFrameIndex)`, `getDataInTimeFrameIndexRange(TimeFrameIndex, TimeFrameIndex)`, `getTimeValueSpanInTimeFrameIndexRange(TimeFrameIndex, TimeFrameIndex)`, and `createView(source, TimeFrameIndex, TimeFrameIndex)` to `private` (transferring `@perf_role` tags to `getDataInRange` and `createView(ClockTicksInterval)`).
  - Run fresh `arch-reviewer`, full `cmake --build --preset my-clang-release`, full `ctest --preset my-clang-release`, `run-clang-tidy`, and `tools/static_analysis/check_architecture_layers.py`.

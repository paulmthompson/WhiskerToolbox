# `DigitalEventSeries` & `DigitalIntervalSeries` — `ClockTicks` Query Migration & API Consolidation Roadmap

> **Scope:** `DigitalEventSeries` (`src/DataObjects/DigitalTimeSeries/Digital_Event_Series.hpp`) and `DigitalIntervalSeries` (`src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.hpp`), plus retiring the now-dead `TimeIndexAndFrame` struct from Tier-0 `TimeFrame.hpp`.  
> **Goal:** Bring `DigitalEventSeries` and `DigitalIntervalSeries` to parity with the completed [`RaggedTimeSeries` `ClockTicks` migration](../RaggedTimeSeries/clock_ticks_migration_roadmap.md): add physical `ClockTicks` / `ClockTicksInterval` inputs for all queries, views, and mutations; retire the legacy `(TimeFrameIndex, ..., TimeFrame const &)` query overloads and raw `TimeFrame const *` receipt-transfer parameters; remove obsolete/0-prod-caller wrappers; and privatize naked `TimeFrameIndex` / `TimeFrameInterval` mutators once external callers reach zero.  
> **Related Docs:** [DigitalIntervalSeries Reference](Digital_Interval_Series.qmd) · [`RaggedTimeSeries` `ClockTicks` Roadmap (Completed)](../RaggedTimeSeries/clock_ticks_migration_roadmap.md) · [Temporal Gap Semantics (`ClockTicks` Architecture)](../../TimeFrame/temporal_gap_semantics.qmd)

---

## 1. Current State & Open Design Questions

Both `DigitalEventSeries` and `DigitalIntervalSeries` are already **half-migrated**:

- **Output / view side is already `ClockTicks`:** `view()`, `viewInRange()`, `viewTimesInRange()`, `viewIntervalsInRange()`, `getEventByEntityId()`, `getIntervalByEntityId()`, and `getIntervalsByEntityIds()` already return `ClockTicks` / `ClockTicksWithId` / `ClockTicksInterval` / `ClockTicksIntervalWithId`. `DigitalEventSeries` also has `createFromRelativeClockTicks(...)` and `viewInRelativeRange(ClockTicks, ClockTicks)` for trial-relative storage.
- **Input / query / mutation side has zero absolute `ClockTicks` overloads:**
  - Range/point queries still require callers to pass `(TimeFrameIndex, ..., TimeFrame const & source_time_frame)`.
  - Mutators and `createView` still accept naked `TimeFrameIndex` / `TimeFrameInterval` with no clock conversion.
  - `copyByEntityIdsWithReceipt` on both classes still accepts raw `TimeFrame const * src_time_frame, dst_time_frame` parameters (unlike `RaggedTimeSeries`, which now derives clocks from `this->_time_frame` and `target._time_frame`).
- **`TimeIndexAndFrame` is already dead repo-wide:** `0` callers remain in `src/`, `tests/`, or `benchmark/`; only `struct TimeIndexAndFrame` in `src/TimeFrame/TimeFrame.hpp:138-148` remains.

### Locked-In Design Decisions

All three foundational decisions are confirmed:

1. **Inclusive frame-range resolution & `ClockLookupMode` (`Nearest` default, `Exact` opt-in):**
   - **Range queries & views (`viewInRange`, `viewTimesInRange`, `createView`):** Use exact inclusive frame-range resolution (`_resolveClockTicksRange(ClockTicksInterval)`, matching current `convertTimeFrameRange` semantics and `RaggedTimeSeries::_resolveClockTicksRange` with safe empty-clock and out-of-range guards; unbound `_time_frame == nullptr` falls back 1:1).
   - **Point queries & mutations (`hasIntervalAtTime`, `addEvent`, `removeEvent`, `setEventAtTime`, `removeInterval`, `removeIntervals`):** Use `TimeFrame::resolveIndexAtTime(ticks, mode)` with `ClockLookupMode::Nearest` default and `ClockLookupMode::Exact` opt-in (matching `RaggedTimeSeries`; unbound `_time_frame == nullptr` falls back 1:1).
2. **Unbound bulk construction via `std::vector` constructors (no separate `Builder` class):**
   - Keep `DigitalEventSeries(std::vector<TimeFrameIndex>)` and `DigitalIntervalSeries(std::vector<TimeFrameInterval>)` (plus `createOverlapping(...)`), which already serve all `IO/` loaders and `DataSynthesizer/` generators.
   - Add `DigitalEventSeries(std::vector<TimeFrameIndex> event_vector, std::vector<EntityId> entity_ids)` to construct an unbound owning series with aligned pre-existing `EntityId`s (matching `createFromRelativeClockTicks(events, entity_ids)`).
   - Convert all 4 remaining 1-by-1 unbound production sites (`TimeEntityUtils.cpp`, `PredictionWriter.cpp`, `IntervalEdgeExtraction.hpp`, `PlotAlignmentWindowPreparation.hpp`) to bulk vector construction.
3. **Aggressive API consolidation (matching `RaggedTimeSeries` Pass 1):**
   - Delete dead `struct TimeIndexAndFrame` (`TimeFrame.hpp`, 0 callers repo-wide) and `find_closest_preceding_event` (0 callers).
   - Delete 0-prod-caller methods: `setEventsAtTimes` (1 test), `viewIntervalsInRange` (1 test), `getIntervalsByEntityIds` (2 tests), deprecated `getIntervalsInRange` (3 `TableView` prod files), and non-receipt `moveByEntityIds` / `moveByEntityIdsAtTimes` / `copyByEntityIds` / `deleteByEntityIds` (1 prod caller in `OpenGLWidget.cpp:1138`, switched to `deleteByEntityIdsWithReceipt`).

---

## 2. Architecture Specification (Parnas + LLVM + Google Style)

### 2.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **`TimeFrame` (`Tier 0` — `src/TimeFrame/TimeFrame.hpp`):**
  - **Owns:** `ClockTicks`, `ClockTicksInterval`, `ClockLookupMode`, `TimeFrame::resolveIndexAtTime(ClockTicks, ClockLookupMode)`, and `TimeFrame::getIndexAtTime(ClockTicks, bool preceding)`.
  - **Change:** Delete dead `struct TimeIndexAndFrame`. **Zero new Tier-0 symbols required.**
  - **Non-Goals / Forbidden Knowledge:** Strictly Tier-0 (`Zero Qt`, `Zero DataObjects`, `Zero DataManager`).
- **`DigitalTimeSeries` (`Tier 1` — `src/DataObjects/DigitalTimeSeries/`):**
  - **Owns:** Resolving caller-supplied `ClockTicks` and `ClockTicksInterval` against `_time_frame` into internal sorted storage `TimeFrameIndex` / `TimeFrameInterval` lookups, mutations, and CoW views; and deriving source/destination clocks internally during `copyByEntityIdsWithReceipt` / `moveByEntityIdsWithReceipt`.
  - **Hides:** Internal storage coordinate representation (`Owning`, `View`, `Lazy`, `RelativeOwning`, `prefix_max_end` overlapping search, `Disjoint` coalescing) behind physical `ClockTicks` boundaries.
  - **Per-Element Memory Cost:** `0 B` on hot SoA buffers (`_events`, `_intervals`, `_entity_ids` remain compact `TimeFrameIndex` / `TimeFrameInterval` offsets).
  - **Non-Goals / Forbidden Knowledge:** Never depends on `DataManager`, `TimeKey`, `TimePosition`, `TableView`, `Commands`, `MLCore`, Qt widgets, or test harnesses.
- **Tier 2 / Tier 3 Callers (`CorePlotting`, `DataManager`, `GatherResult`, `Commands`, `MLCore`, `PythonBridge`, `WhiskerToolbox`):**
  - **Own:** Passing physical `ClockTicks` / `ClockTicksInterval` across container boundaries without fetching `target->getTimeFrame()` or passing `TimeFrame const &` into queries, and constructing unbound series via `std::vector` constructors.

### 2.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TimeFrame` | `0` | `TimeFrame.hpp`: delete dead `struct TimeIndexAndFrame` | `None` | Wide (Tier-0); one-time cleanup |
| `DigitalTimeSeries` | `1` | `Digital_Event_Series.hpp` & `Digital_Interval_Series.hpp`: add `ClockTicks` / `ClockTicksInterval` overloads (`viewInRange`, `viewTimesInRange`, `hasIntervalAtTime`, `addEvent`, `removeEvent`, `setEventAtTime`, `removeInterval`, `removeIntervals`, `createView`); retire raw `src_time_frame`/`dst_time_frame` on `copyByEntityIdsWithReceipt`; delete 0-prod-caller dead/non-receipt wrappers & `find_closest_preceding_event`; privatize naked `TimeFrameIndex`/`TimeFrameInterval` mutators & 3-arg `TimeFrame const &` queries | `None` (already links `TimeFrame`) | `DataObjects` + downstream consumers |
| `CorePlotting` | `2` | `TimeSeriesMapper.hpp`, `ResolveFeatureColors.cpp`: accept/pass `ClockTicks` / `ClockTicksInterval` | `None` | `CorePlotting` + plotting widgets |
| `GatherResult` | `2` | `GatherResult.hpp`: route `DigitalEventSeries` / `DigitalIntervalSeries` through `ClockTicksViewableDataType` (same `ClockTicks` `createView` path as `RaggedTimeSeries`) | `None` | `GatherResult` + `TransformsV2` / plots |
| `DataManager` / `Commands` / `MLCore` / `PythonBridge` | `2` | Migrate `TableView`, `DataManagerTemporalSubset`, `Commands/DataObjects/DigitalTimeSeries/*`, `CopyByEntityIds`, `MoveByEntityIds`, `DeleteByEntityIds`, `MLCore`, `bind_digital_*.cpp` to `ClockTicks` | `None` | Per-module incremental |
| `WhiskerToolbox` | `3` | Migrate `Media_Window`, `TimeScrollBar/FrameFilter`, `DataViewer_Widget/OpenGLWidget`, `DataInspector_Widget/DigitalIntervalSeriesInspector`, `Export_Video_Widget`, `Plots/Common` | `None` | Leaf GUI targets |

*Layering check:* Strict downward DAG (`Tier 3 -> Tier 2 -> Tier 1 -> Tier 0`), `0` new CMake dependencies, `0 B` per-element overhead, and zero `tests/` vocabulary under `src/`.

### 2.3 Literal C++ Header Sketches (Google Style)

```cpp
// MODIFY: src/TimeFrame/TimeFrame.hpp
// DELETE dead struct TimeIndexAndFrame (0 callers repo-wide).
```

```cpp
// MODIFY: src/DataObjects/DigitalTimeSeries/Digital_Event_Series.hpp
// Target public temporal surface (all live queries, views, and mutations use ClockTicks).
class DigitalEventSeries : public ObserverData {
public:
    // --- Unbound bulk construction (existing + aligned EntityId overload) ---
    DigitalEventSeries();
    explicit DigitalEventSeries(std::vector<TimeFrameIndex> event_vector);
    DigitalEventSeries(std::vector<TimeFrameIndex> event_vector,
                       std::vector<EntityId> entity_ids);
    static std::shared_ptr<DigitalEventSeries> createFromRelativeClockTicks(
            std::vector<ClockTicks> events,
            std::vector<EntityId> entity_ids = {});

    // --- CoW view factories (physical ClockTicks range + EntityId set) ---
    [[nodiscard]] static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            ClockTicks start,
            ClockTicks end);

    [[nodiscard]] static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            ClockTicksInterval const & interval);

    [[nodiscard]] static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            std::unordered_set<EntityId> const & entity_ids);

    // --- Physical ClockTicks range queries (works for absolute-time & relative-time series) ---
    [[nodiscard]] auto viewInRange(ClockTicksInterval const & interval) const;
    [[nodiscard]] auto viewInRange(ClockTicks start, ClockTicks end) const;
    [[nodiscard]] auto viewTimesInRange(ClockTicksInterval const & interval) const;
    [[nodiscard]] auto viewTimesInRange(ClockTicks start, ClockTicks end) const;

    // --- Physical ClockTicks mutations (Nearest default, Exact opt-in) ---
    void addEvent(ClockTicks time, ClockLookupMode mode = ClockLookupMode::Nearest);
    bool removeEvent(ClockTicks time, ClockLookupMode mode = ClockLookupMode::Nearest);

    // --- Receipt-bearing entity transfers (derive clocks from this->_time_frame & target._time_frame) ---
    [[nodiscard]] Neuralyzer::Entity::Lineage::CopyReceipt copyByEntityIdsWithReceipt(
            DigitalEventSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            std::unordered_set<EntityId> * out_minted_dst_ids = nullptr) const;

    [[nodiscard]] Neuralyzer::Entity::Lineage::TransferReceipt moveByEntityIdsWithReceipt(
            DigitalEventSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            std::unordered_set<EntityId> * out_moved_ids = nullptr,
            std::unordered_map<EntityId, TimeFrameIndex> * out_original_src_times = nullptr);

    // --- Explicit storage-coordinate persistence/identity seam (unchanged) ---
    [[nodiscard]] TimeFrameIndex getStoredEvent(size_t index) const;
    [[nodiscard]] std::optional<TimeFrameIndex> findTimeByEntityId(EntityId entity_id) const;
    [[nodiscard]] std::optional<ClockTicks> getEventByEntityId(EntityId entity_id) const;

private:
    [[nodiscard]] std::optional<TimeFrameIndex> _resolveClockTicks(
            ClockTicks time, ClockLookupMode mode) const;
    [[nodiscard]] std::optional<TimeFrameInterval> _resolveClockTicksRange(
            ClockTicksInterval const & interval) const;
    // Privatized internal TimeFrameIndex mutators/helpers once Pass 5 lands:
    void _addEvent(TimeFrameIndex event_time);
    bool _removeEvent(TimeFrameIndex event_time);
};
```

```cpp
// MODIFY: src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.hpp
// Target public temporal surface (all live queries, views, and mutations use ClockTicks / ClockTicksInterval).
class DigitalIntervalSeries : public ObserverData {
public:
    // --- Unbound bulk construction (existing; unchanged) ---
    DigitalIntervalSeries() = default;
    explicit DigitalIntervalSeries(std::vector<TimeFrameInterval> digital_vector);
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createOverlapping(
            std::vector<TimeFrameInterval> intervals,
            std::shared_ptr<TimeFrame> time_frame = nullptr);

    // --- CoW view factories (physical ClockTicks range + EntityId set) ---
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            ClockTicks start,
            ClockTicks end);

    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            ClockTicksInterval const & interval);

    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            std::unordered_set<EntityId> const & entity_ids);

    // --- Physical ClockTicks queries ---
    [[nodiscard]] auto viewInRange(ClockTicksInterval const & interval) const;
    [[nodiscard]] auto viewInRange(ClockTicks start, ClockTicks end) const;

    [[nodiscard]] bool hasIntervalAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    // --- Physical ClockTicks mutations ---
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(
            ClockTicksInterval interval,
            ClockLookupMode mode = ClockLookupMode::Nearest);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(
            ClockTicks start,
            ClockTicks end,
            ClockLookupMode mode = ClockLookupMode::Nearest);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt setEventAtTime(
            ClockTicks time,
            bool event,
            ClockLookupMode mode = ClockLookupMode::Nearest);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt removeInterval(
            ClockTicksInterval const & interval,
            ClockLookupMode mode = ClockLookupMode::Nearest);
    size_t removeIntervals(
            std::vector<ClockTicksInterval> const & intervals,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    // --- Receipt-bearing entity copy (derives clocks from this->_time_frame & target._time_frame) ---
    [[nodiscard]] Neuralyzer::Entity::Lineage::CopyReceipt copyByEntityIdsWithReceipt(
            DigitalIntervalSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            std::unordered_set<EntityId> * out_minted_or_expanded_dst_ids = nullptr,
            std::vector<TimeFrameInterval> * out_absorbed_dst_intervals = nullptr) const;

    // --- Explicit storage-coordinate persistence/identity seam (unchanged) ---
    [[nodiscard]] TimeFrameInterval getStoredInterval(size_t index) const;
    [[nodiscard]] std::pair<size_t, size_t> getStoredOverlappingRange(
            TimeFrameIndex start, TimeFrameIndex end) const;
    [[nodiscard]] std::optional<TimeFrameInterval> findStoredIntervalByEntityId(EntityId entity_id) const;
    [[nodiscard]] std::optional<TimeFrameIndex> findStartTimeByEntityId(EntityId entity_id) const;
    [[nodiscard]] std::optional<ClockTicksInterval> getIntervalByEntityId(EntityId entity_id) const;
};
// DELETE: int find_closest_preceding_event(DigitalIntervalSeries *, TimeFrameIndex);
```

### 2.4 Alternatives Considered (Tier-1 Modification Justification)

- **External free-function / sidecar conversion adapter (Rejected):** Keeping `(TimeFrameIndex, TimeFrame const &)` on `DigitalEventSeries` / `DigitalIntervalSeries` and wrapping them in a Tier-2 helper forces every Tier-2/3 caller to depend on that helper while leaving the unsafe naked `TimeFrameIndex` surface public on Tier-1 containers, defeating compile-time enforcement of the `ClockTicks` temporal boundary. Because `DigitalTimeSeries` already owns `_time_frame` and links Tier-0 `TimeFrame`, resolving `ClockTicks` inside the container itself mirrors `RaggedTimeSeries` with zero new dependencies and zero per-element overhead.
- **Adding `DigitalEventSeriesBuilder` / `DigitalIntervalSeriesBuilder` (Rejected):** Unlike `RaggedTimeSeries`, `IO/` and `DataSynthesizer/` already bulk-construct digital series via `std::vector<TimeFrameIndex>` / `std::vector<TimeFrameInterval>` constructors, which sort/deduplicate/coalesce in one pass. Adding `DigitalEventSeries(std::vector<TimeFrameIndex>, std::vector<EntityId>)` covers the single `EntityId`-preserving fallback copy (`PlotAlignmentWindowPreparation.hpp`) with zero new builder classes.

---

## 3. Repository-Wide Caller Audit

*(Excludes `src/DataObjects/DigitalTimeSeries/` internals; the two own unit test files add 32 calls in `Digital_Event_Series.test.cpp` and 60 calls in `Digital_Interval_Series.test.cpp`.)*

| Method | Current Input Signature | Prod Files | Prod Calls | Test/Bench Files | Test/Bench Calls | Action |
| :--- | :--- | ---: | ---: | ---: | ---: | :--- |
| `addEvent` | Naked `TimeFrameIndex` / `TimeFrameInterval` | 13 | 21 | 74 (+2) | 561 (+~55) | Add `ClockTicks` / `ClockTicksInterval`, migrate callers, privatize |
| `viewInRange` | `(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)` | 7 | 11 | 7 (+2) | 22 | Add `ClockTicks` / `ClockTicksInterval`, delete 3-arg overload |
| `hasIntervalAtTime` | `(TimeFrameIndex, TimeFrame const &)` | 6 | 8 | 4 (+1) | 55 | Add `ClockTicks`, delete 2-arg overload |
| `createView` | `(source, TimeFrameIndex, TimeFrameIndex)` | 3 | 7 | 11 (+2) | 93 | Add `ClockTicks` / `ClockTicksInterval`, migrate & privatize |
| `getIntervalsInRange` *(deprecated)* | `(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)` | 3 | 3 | 9 (+1) | 21 | Migrate 3 `TableView` sites & **delete** |
| `copyByEntityIdsWithReceipt` | Raw `TimeFrame const * src, dst` | 2 | 4 | — | — | Derive clocks from `_time_frame`, drop raw pointers |
| `removeEvent` | Naked `TimeFrameIndex` | 2 | 2 | 7 (+1) | 33 | Add `ClockTicks`, migrate & privatize |
| `removeInterval` | Naked `TimeFrameInterval` | 2 | 2 | 8 (+1) | 27 | Add `ClockTicksInterval`, migrate & privatize |
| `setEventAtTime` | Naked `TimeFrameIndex` | 2 | 2 | 5 (+1) | 22 | Add `ClockTicks`, migrate & privatize |
| `addEventsWithReceipt` | `span<TimeFrameIndex const>` | 2 | 2 | 0 | 0 | Keep internal/undo or pair with `ClockTicks` |
| `moveByEntityIdsAtTimesWithReceipt` | `unordered_map<EntityId, TimeFrameIndex>` | 1 | 2 | 0 | 0 | Keep for exact undo restoration; move cross-clock conversion into `moveByEntityIdsWithReceipt` |
| `viewTimesInRange` | `(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)` | 1 | 1 | 2 | 2 | Add `ClockTicks` / `ClockTicksInterval`, delete 3-arg overload |
| `removeIntervals` | `vector<TimeFrameInterval>` | 1 | 1 | 3 | 4 | Add `vector<ClockTicksInterval>`, migrate & privatize |
| `deleteByEntityIds` *(non-receipt)* | `unordered_set<EntityId>` | 1 | 1 | ~6 | ~15 | Migrate `OpenGLWidget.cpp:1138` to `*WithReceipt` & **delete** |
| `moveByEntityIds` / `copyByEntityIds` / `moveByEntityIdsAtTimes` *(non-receipt)* | `unordered_set<EntityId>` | 0 | 0 | ~8 | ~20 | Migrate tests to `*WithReceipt` & **delete** |
| `viewIntervalsInRange` | `(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)` | 0 | 0 | 1 | 1 | **Delete** (redundant with `viewInRange`) |
| `setEventsAtTimes` | `vector<T>, vector<B>` | 0 | 0 | 1 | 1 | **Delete** |
| `getIntervalsByEntityIds` | `vector<EntityId>` | 0 | 0 | 2 | 2 | **Delete** (0 prod callers) |
| `find_closest_preceding_event` | `(DigitalIntervalSeries *, TimeFrameIndex)` | 0 | 0 | 0 | 0 | **Delete** |
| `TimeIndexAndFrame` (`TimeFrame.hpp`) | Legacy struct | 0 | 0 | 0 | 0 | **Delete** |

---

## 4. Step-by-Step Migration Passes

### Pass 0 — Foundations & Tier-0 Cleanup (Zero Behavior Change)
- [x] **0.1 Delete dead `TimeIndexAndFrame`:** Remove `struct TimeIndexAndFrame` from `src/TimeFrame/TimeFrame.hpp` (lines 138–148) and delete `find_closest_preceding_event` from `Digital_Interval_Series.hpp/.cpp`.
- [x] **0.2 Add `ClockTicks` / `ClockTicksInterval` interface & `(events, entity_ids)` constructor to `DigitalEventSeries`:**
  - Add `DigitalEventSeries(std::vector<TimeFrameIndex> event_vector, std::vector<EntityId> entity_ids)` constructor (sorting/deduplicating while preserving aligned `EntityId`s, matching `createFromRelativeClockTicks`).
  - Add private `_resolveClockTicks(ClockTicks, ClockLookupMode)` and `_resolveClockTicksRange(ClockTicksInterval)` (matching `RaggedTimeSeries` 1:1 unbound fallback).
  - Add public `viewInRange(ClockTicks, ClockTicks)` / `viewInRange(ClockTicksInterval)`, `viewTimesInRange(ClockTicks, ClockTicks)` / `viewTimesInRange(ClockTicksInterval)`, `addEvent(ClockTicks, ClockLookupMode = Nearest)`, `removeEvent(ClockTicks, ClockLookupMode = Nearest)`, and `createView(source, ClockTicks, ClockTicks)` / `createView(source, ClockTicksInterval)`.
  - Add unit tests in `src/DataObjects/DigitalTimeSeries/Digital_Event_Series.test.cpp` covering `Nearest`, `Exact`, unbound 1:1 fallback, empty clock, cross-clock resolution, and `(events, entity_ids)` construction.
- [x] **0.3 Add `ClockTicks` / `ClockTicksInterval` interface to `DigitalIntervalSeries`:**
  - Add public `viewInRange(ClockTicks, ClockTicks)` / `viewInRange(ClockTicksInterval)`, `hasIntervalAtTime(ClockTicks, ClockLookupMode = Nearest)`, `addEvent(ClockTicksInterval, ...)`, `addEvent(ClockTicks, ClockTicks, ...)`, `setEventAtTime(ClockTicks, bool, ...)`, `removeInterval(ClockTicksInterval, ...)`, `removeIntervals(std::vector<ClockTicksInterval>, ...)`, and `createView(source, ClockTicks, ClockTicks)` / `createView(source, ClockTicksInterval)`.
  - Add unit tests in `src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.test.cpp` covering sub-frame overlap semantics, `Nearest`/`Exact`, unbound fallback, empty clock, and cross-clock resolution.

---

### Pass 1 — Retire Obsolete & Non-Receipt Wrappers (API Consolidation)
- [x] **1.1 Delete 0-prod-caller dead methods:** Remove `setEventsAtTimes`, `viewIntervalsInRange`, and `getIntervalsByEntityIds` from `Digital_Interval_Series.hpp/.cpp` (and clean up their 4 test sites).
- [x] **1.2 Retire non-receipt entity bulk wrappers:** Migrate `src/WhiskerToolbox/DataViewer_Widget/Rendering/OpenGLWidget.cpp:1138` to `deleteByEntityIdsWithReceipt`, migrate unit/`ShadowOracle` test callers, and delete non-receipt `moveByEntityIds`, `moveByEntityIdsAtTimes`, `copyByEntityIds`, and `deleteByEntityIds` from both `DigitalEventSeries` and `DigitalIntervalSeries`.
- [x] **1.3 Retire deprecated `getIntervalsInRange`:** Migrate its 3 `TableView` production callers (`IntervalOverlapComputer.cpp:51`, `TimestampInIntervalComputer.cpp:38`, `TablePipeline.cpp:379`) and 9 test files to `viewInRange(ClockTicksInterval)` (plus a clean `ClockTicksInterval`-clipped helper if `RangeMode::CLIP` is still needed), then delete `getIntervalsInRange` and `RangeMode` / `_getIntervalsAsVectorClipped`.

---

### Pass 2 — Wave 1: Migrate All `(TimeFrameIndex, ..., TimeFrame const &)` Query Callers & Lock-In Gate
- [x] **2.1 `CorePlotting`:**
  - `src/CorePlotting/Mappers/TimeSeriesMapper.hpp` (lines 163, 239): migrate event/interval `viewInRange` to `ClockTicksInterval`.
  - `src/CorePlotting/FeatureColor/ResolveFeatureColors.cpp` (line 162): resolve `point_times[i]` via `point_time_frame` to `ClockTicks` and call `dis->hasIntervalAtTime(ticks)`.
- [x] **2.2 `DataManager/utils/TableView/`:**
  - `EventInIntervalComputer.cpp` (lines 85, 135, 197), `IntervalOverlapComputer.h` (lines 169, 226), `IntervalPropertyComputer.h` (line 80), `TablePipeline.cpp` (line 491): project row `TimeFrameInterval` to `ClockTicksInterval` once and call `viewInRange` / `viewTimesInRange`.
- [x] **2.3 `MLCore`:**
  - `src/MLCore/features/LabelAssembler.cpp` (lines 156, 295, 318): project `row_times[i]` / `t` through `source_time_frame` to `ClockTicks` and call `hasIntervalAtTime(ticks)` / `viewInRange(ticks, ticks)`.
- [x] **2.4 Qt6 Widgets (`Media_Widget`, `TimeScrollBar`, `DataViewer_Widget`, `Export_Video_Widget`):**
  - `src/WhiskerToolbox/Media_Widget/Rendering/Media_Window/Media_Window.cpp` (lines 1890, 1933): project `current_position` to `ClockTicks` and call `hasIntervalAtTime(ticks)`.
  - `src/WhiskerToolbox/TimeScrollBar/FrameFilter.cpp` (line 42) & `FrameFilter.hpp`: resolve `index` via `*_time_frame` to `ClockTicks` and call `hasIntervalAtTime(ticks)`.
  - `src/WhiskerToolbox/DataViewer_Widget/Rendering/OpenGLWidget.cpp` (line 1145) & `Export_Video_Widget.cpp` (line 756): pass `ClockTicks` bounds to `viewInRange`.
- [x] **2.5 Pass 2 Lock-In Gate:** Migrate remaining test callers of 2/3-arg `(TimeFrameIndex, ..., TimeFrame const &)` queries, then **delete** `viewInRange(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)`, `viewTimesInRange(TimeFrameIndex, TimeFrameIndex, TimeFrame const &)`, `hasIntervalAtTime(TimeFrameIndex, TimeFrame const &)`, and private `_getTimeRangeIndices` / `_getConvertedTimeRange` / `_getConvertedTime` from both headers.

---

### Pass 3 — Wave 2: `createView`, `Commands`, Mutators, & Python Bindings
- [x] **3.1 `createView` callers:**
  - `src/GatherResult/GatherResult.hpp` (lines 874, 892, 937): route `DigitalEventSeries` and `DigitalIntervalSeries` through `ClockTicksViewableDataType` (same physical `ClockTicks` window path as `RaggedTimeSeries`).
  - `src/DataManager/utils/DataManagerTemporalSubset.cpp` (lines 65, 67): pass `ClockTicks` bounds to `DigitalEventSeries::createView` and `DigitalIntervalSeries::createView`.
- [x] **3.2 `Commands` & Receipt Transfers:**
  - Update `copyByEntityIdsWithReceipt` on both `DigitalEventSeries` and `DigitalIntervalSeries` to derive source/destination clocks from `this->_time_frame` and `target._time_frame` (retiring raw `src_time_frame`/`dst_time_frame` parameters in `CopyByEntityIds.cpp` and `CopyByTimeRange.cpp`).
  - Update `DigitalEventSeries::moveByEntityIdsWithReceipt` to perform cross-clock conversion internally (matching `RaggedTimeSeries` Pass 5.3) and simplify `MoveByEntityIds.cpp`.
  - Migrate leaf mutation commands (`AddInterval.cpp`, `ClearIntervalRange.cpp`, `FlipEventAtTime.cpp`, `SetEventAtTime.cpp`, `SetDigitalEventAtTime.cpp`, `CopyByEntityIds.cpp` undo, `DeleteByEntityIds.cpp` undo) to `ClockTicks` / `ClockTicksInterval` (preserving exact storage-coordinate undo restoration where cross-clock rounding could lose sub-frame precision).
- [x] **3.3 Remaining Production Mutators & Unbound Construction:**
  - `src/WhiskerToolbox/DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` (lines 584, 587) & `DataViewer_Widget/Rendering/OpenGLWidget.cpp` (line 1141): pass `ClockTicks` / `ClockTicksInterval` instead of manual clock conversion.
  - `src/MLCore/entity_utils/TimeEntityUtils.cpp` (lines 116, 122), `src/MLCore/output/PredictionWriter.cpp` (lines 83, 99, 106), `src/WhiskerToolbox/Plots/EventPlotWidget/Core/IntervalEdgeExtraction.hpp` (lines 55, 57): accumulate into `std::vector<TimeFrameInterval>` / `std::vector<TimeFrameIndex>` and construct via the bulk vector constructors.
  - `src/WhiskerToolbox/Plots/Common/PlotAlignmentWindowPreparation.hpp` (lines 301–308): accumulate kept `(TimeFrameIndex, EntityId)` vectors and construct via `DigitalEventSeries(std::move(events), std::move(entity_ids))`.
- [x] **3.4 Python Bindings:**
  - `src/python_bindings/bind_digital_event.cpp` & `bind_digital_interval.cpp`: expose primary `ClockTicks` / `ClockTicksInterval` overloads first, keeping backwards-compatible `TimeFrameIndex` / `int64_t` Python overloads delegating through the public `ClockTicks` C++ API (matching `bind_line/mask/point.cpp`).

---

### Pass 4 — Test & Benchmark Migration
- [x] **4.1** Migrate shared test fixtures (`StochasticDataBuilders.hpp`, `data_manager_test_fixtures.hpp`, `DigitalEventMethodTable.cpp`, `DigitalIntervalMethodTable.cpp`).
- [x] **4.2** Migrate remaining Catch2 / GoogleTest / Fuzz / Benchmark call sites (~85 files across `tests/`, `src/**/*.test.cpp`, and `benchmark/`) from naked `TimeFrameIndex` / `TimeFrameInterval` mutations and `createView` calls to `ClockTicks` / `ClockTicksInterval` (or `std::vector` constructors for unbound setup), populating empty default `TimeFrame` fixtures where needed.

---

### Pass 5 — Final Privatization Gate & Full Verification
- [ ] **5.1** Move remaining naked `TimeFrameIndex` / `TimeFrameInterval` mutators and `createView` overloads on `DigitalEventSeries` and `DigitalIntervalSeries` to `private` (leaving explicit persistence/identity seams `getStoredEvent`, `getStoredInterval`, `getStoredOverlappingRange`, `findTimeByEntityId`, `findStoredIntervalByEntityId`, `findStartTimeByEntityId` public).
- [ ] **5.2** Run full `cmake --build --preset my-clang-release`, full `ctest --preset my-clang-release`, `run-clang-tidy`, and `tools/static_analysis/check_architecture_layers.py` to verify zero remaining external naked `TimeFrameIndex` call sites.

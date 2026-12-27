# `RaggedTimeSeries` Family — `ClockTicks` Query Migration & API Consolidation Roadmap

> **Scope:** `RaggedTimeSeries<TData, WithEntityIds>`, `SpatialRaggedTimeSeries<TData>`, `MaskData`, `LineData`, `PointData`, and `RaggedAnalogTimeSeries`.  
> **Goal:** Migrate callers from naked `TimeFrameIndex`, `TimeIndexAndFrame`, `(TimeFrameIndex, TimeFrame const &)`, and manual `TimePosition::convertTo(...)` calls to physical **`ClockTicks`** queries, migrate unbound 1-by-1 construction to a zero-copy `Builder`, retire obsolete pre-view/pre-unification APIs & non-receipt wrappers, and progressively privatize/remove legacy `TimeFrameIndex` overloads once each method reaches zero external callers.  
> **Related Docs:** [RaggedStorage Architecture](RaggedStorage.qmd) · [Temporal Gap Semantics (`ClockTicks` Architecture)](../../TimeFrame/temporal_gap_semantics.qmd) · [TimeFrame Resampling Roadmap](../../TimeFrame/roadmap.md)

---

## 1. Locked-In Design Decisions

All five foundational decisions are confirmed:

1. **`ClockLookupMode` (`Nearest` default, `Exact` opt-in):**
   - Tier-0 `TimeFrame.hpp` defines `enum class ClockLookupMode { Nearest, Exact };` and `TimeFrame::resolveIndexAtTime(ClockTicks, ClockLookupMode = ClockLookupMode::Nearest) const -> std::optional<TimeFrameIndex>`.
   - `ClockLookupMode::Nearest` (default) preserves current `TimeFrame::getIndexAtTime(ticks)` behavior (nearest index, clamping to `[0, N - 1]` when non-empty; returns `std::nullopt` if the clock is empty).
   - `ClockLookupMode::Exact` returns `std::nullopt` unless `ticks` matches an entry in `_times` exactly (zero exceptions; `RaggedTimeSeries` returns an empty range/span or `false`).
   - When `_time_frame == nullptr` (unbound container), `_resolveClockTicks(ticks, mode)` falls back 1:1 to `TimeFrameIndex{ticks.getValue()}` (matching `TemporalGapSegmentation` and `CouplingStencil`).
2. **`TimePosition` & `TimeIndexAndFrame` Are Both on the Retirement Path:**
   - Do **not** expand `TimePosition`'s surface in Tier-0 `TimeFrame.hpp`. Both `TimeIndexAndFrame` and `TimePosition` arose before `ClockTicks` was strongly typed.
   - During migration, widget call sites project `TimePosition` to `ClockTicks` locally (`pos.time_frame ? pos.time_frame->getTimeAtIndex(pos.index) : ClockTicks{pos.index.getValue()}`), keeping `TimePosition` decoupled from `RaggedTimeSeries` so state/signals can eventually pass `ClockTicks` directly and retire both structs.
3. **Remove `TimeFrameIndex(-1)` Static-Mask Sentinel:**
   - Remove the legacy `mask->getAtTime(TimeFrameIndex(-1))` lookup in `Media_Window.cpp:1500` (users now place masks directly on target frames; no special sentinel API is needed).
4. **Strategy A — Scoped RAII `Builder` for 1-by-1 Unbound Construction:**
   - Introduce `RaggedTimeSeriesBuilder<Derived>` (created via `Derived::builder()`), which writes directly into an `OwningRaggedStorage<TData, WithEntityIds>` and moves it into `std::shared_ptr<Derived>` in **$O(1)$ with zero copies** on `.build()`.
   - This provides **compile-time** enforcement that raw `TimeFrameIndex` ingestion is only possible while constructing a brand-new unbound container — never on a live, clock-bound, `DataManager`-hosted container — while skipping per-element observer checks, registry locks, version bumps, and cache invalidations during IO/synthesis.
5. **Aggressive API Consolidation & Companion Header Split:**
   - **Delete obsolete / redundant 0-production-caller methods outright** instead of carrying them forward:
     - `hasDataAtTime` & `getCountAtTime` (both `TimeFrameIndex` and `ClockTicks` overloads — redundant with `getAtTime(t).empty()` / `.size()` or `getSpanAtTime(t)`).
     - `createFilteredCopy`, `createTimeRangeCopy` (in both `RaggedTimeSeries` & `SpatialRaggedTimeSeries`), `getDataByEntityIds`, `getElementsInRange` (all overloads — superseded by $O(\log T)$ zero-copy `createView` + `elements()`), `setDataAtTime`, `emplaceAtTime`, deprecated `flattened_data()`, and `RaggedAnalogTimeSeries` pre-unification aliases (`getDataAtTime`, `getValuesAtTimeVec`, `getTimeIndices`, `time_slices`).
   - **Standardize entity-set mutations on `*WithReceipt`:** Delete non-receipt `copyByEntityIds`, `moveByEntityIds`, `moveByEntityIdsAtTimes`, and `clearByEntityIds` on `RaggedTimeSeries` (0 production callers; update `ShadowOracle` and unit tests to call the zero-allocation-on-no-op `*WithReceipt` methods directly).
   - **Split companion classes out of `RaggedTimeSeries.hpp`:** Extract `RaggedTimeSeriesView` into `RaggedTimeSeriesView.hpp` and `RaggedTimeSeriesBuilder` into `RaggedTimeSeriesBuilder.hpp` (re-included by `RaggedTimeSeries.hpp` so callers need no new includes). No `.ipp` implementation split at this time.

---

## 2. Architecture Specification (Parnas + LLVM + Google Style)

### 2.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **`TimeFrame` (`Tier 0` — `src/TimeFrame/TimeFrame.hpp`, `TimeFrame.cpp`):**
  - **Owns:** `ClockLookupMode` (`Nearest` / `Exact`) and `TimeFrame::resolveIndexAtTime(ClockTicks, ClockLookupMode)` returning `std::optional<TimeFrameIndex>`.
  - **Hides:** Binary-search, exact-match probing, empty-clock guarding, and boundary clamping behind `TimeFrame`.
  - **Non-Goals / Forbidden Knowledge:** `TimeFrame` remains strictly Tier-0 (`Zero Qt`, `Zero DataObjects`, `Zero DataManager`). `TimePosition` is intentionally **not** expanded.
- **`RaggedTimeSeries` (`Tier 1` — `src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/`) & `RaggedAnalogTimeSeries` (`Tier 1` — `src/DataObjects/AnalogTimeSeries/RaggedAnalogTimeSeries.hpp`):**
  - **Owns:** Resolving caller-supplied `ClockTicks` (and `ClockTicksInterval`) against its own `_time_frame` into internal storage `TimeFrameIndex` lookups, `RaggedTimeSeriesBuilder<Derived>` (in `RaggedTimeSeriesBuilder.hpp`) for zero-copy unbound 1-by-1 construction, and `RaggedTimeSeriesView<TData, WithEntityIds>` (in `RaggedTimeSeriesView.hpp`).
  - **Per-Element Memory Cost:** `0 B` on hot SoA buffers (`_times`, `_data`, `_entity_ids` remain compact `TimeFrameIndex` storage offsets).
  - **Non-Goals / Forbidden Knowledge:** `RaggedTimeSeries` never knows about `DataManager`, `TimeKey`, `TimeController`, `TimePosition`, IO formats, `DataSynthesizer`, UI widgets, or test harnesses.
- **Tier 2 / Tier 3 Callers (`CorePlotting`, `DataManager`, `Commands`, `TransformsV2`, `IO`, `DataSynthesizer`, `WhiskerToolbox` widgets):**
  - **Own:** Passing physical `ClockTicks` (or `ClockTicksInterval`) across live-object boundaries without ever fetching `target->getTimeFrame()` or calling `convert_time_index()` / `TimePosition::convertTo()`, and using `Derived::builder()` for unbound 1-by-1 construction.

### 2.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TimeFrame` | `0` | `TimeFrame.hpp`: add `enum class ClockLookupMode` + `TimeFrame::resolveIndexAtTime(ClockTicks, ClockLookupMode)` (`<optional>` added) *(Done in Pass 0.2)* | `None` | Wide (Tier-0); landed once |
| `RaggedTimeSeries` | `1` | `RaggedTimeSeries.hpp`: add `ClockTicks` / `ClockTicksInterval` overloads (`ClockLookupMode = Nearest`), consolidated `createView<SourceDerived, TimeT>`, `_resolveClockTicks()`; extract `RaggedTimeSeriesView.hpp` & `RaggedTimeSeriesBuilder.hpp`; delete obsolete 0-prod-caller methods, `TimeIndexAndFrame` & 2-arg `TimeFrame` overloads, and non-receipt entity wrappers; move remaining naked `TimeFrameIndex` overloads to `private` | `None` (already links `TimeFrame`) | `DataObjects` + downstream consumers |
| `AnalogTimeSeries` | `1` | `RaggedAnalogTimeSeries.hpp`: expose `builder()` and delete 0-caller wrappers (`getDataAtTime`, `getValuesAtTimeVec`, `getTimeIndices`, `time_slices`) | `None` | `AnalogTimeSeries` + downstream consumers |
| `CorePlotting` | `2` | `SpatialMapper.hpp`, `MaskContourMapper.hpp`, `SpatialMapper_Window.hpp`: migrate point/window parameters from `TimeFrameIndex` to `ClockTicks` | `None` | `CorePlotting` + plotting widgets |
| `DataManager` / `Commands` / `TransformsV2` / `GatherResult` / `IO` / `DataSynthesizer` | `2` | Migrate live queries/mutations to `ClockTicks`, unbound 1-by-1 construction to `Derived::builder()`, and remove dead `createTimeRangeCopy` fallback in `GatherResult.hpp` | `None` | Per-module incremental |
| `WhiskerToolbox` | `3` | Migrate `Media_Widget` (incl. removing `-1` sentinel), `Grabcut_Widget`, `Whisker_Widget`, `3DPlot`, `OnionSkinViewWidget`, `DeepLearning_Widget` | `None` | Leaf GUI targets |

*Layering check:* Strict downward DAG (`Tier 3 -> Tier 2 -> Tier 1 -> Tier 0`), `0` new CMake dependencies, `0 B` per-element overhead, and zero `tests/` vocabulary under `src/`.

### 2.3 Literal C++ Header Sketches (Google Style)

```cpp
// MODIFIED (Pass 0.2): src/TimeFrame/TimeFrame.hpp
// Pure temporal lookup policy; returns std::nullopt on Exact misses or empty clocks (zero exceptions).
enum class ClockLookupMode {
    Nearest, ///< Select closest stored frame (ties prefer preceding; clamps to [0, N - 1]; nullopt if empty)
    Exact,   ///< Require exact ClockTicks match in the clock table (nullopt if absent)
};

class TimeFrame {
public:
    [[nodiscard]] std::optional<TimeFrameIndex> resolveIndexAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;
};
```

```cpp
// NEW (Pass 1 header split): src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeriesBuilder.hpp
// Scoped RAII builder for zero-copy 1-by-1 unbound construction (Strategy A).
template<typename Derived>
class RaggedTimeSeriesBuilder {
public:
    using ElementType = typename Derived::ElementType;
    static constexpr bool has_entity_ids = Derived::has_entity_ids;

    RaggedTimeSeriesBuilder() = default;
    RaggedTimeSeriesBuilder(RaggedTimeSeriesBuilder &&) noexcept = default;
    RaggedTimeSeriesBuilder & operator=(RaggedTimeSeriesBuilder &&) noexcept = default;
    RaggedTimeSeriesBuilder(RaggedTimeSeriesBuilder const &) = delete;
    RaggedTimeSeriesBuilder & operator=(RaggedTimeSeriesBuilder const &) = delete;

    void reserve(std::size_t capacity);
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool empty() const noexcept;

    void append(TimeFrameIndex time, ElementType const & data);
    void append(TimeFrameIndex time, ElementType && data);
    void appendBatch(TimeFrameIndex time, std::span<ElementType const> values);
    void appendBatch(TimeFrameIndex time, std::vector<ElementType> && values);

    /// Move OwningRaggedStorage into a finalized Derived container in O(1) with zero payload copies.
    [[nodiscard]] std::shared_ptr<Derived> build(std::shared_ptr<TimeFrame> time_frame = nullptr) &&;

private:
    OwningRaggedStorage<ElementType, has_entity_ids> _storage;
};

// NEW (Pass 1 header split): src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeriesView.hpp
// Owns RaggedTimeSeriesView<TData, WithEntityIds> and RaggedTimeSeries::view() definition.
```

```cpp
// TARGET PUBLIC SURFACE: src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeries.hpp
// Physical ClockTicks query/mutation/view API; obsolete wrappers & non-receipt duplicates removed.
template<typename TData, bool WithEntityIds = true>
class RaggedTimeSeries : public ObserverData {
    template<typename Derived>
    friend class RaggedTimeSeriesBuilder;

public:
    using ElementType = TData;
    static constexpr bool has_entity_ids = WithEntityIds;

    // --- Scoped unbound builder factory (concrete subclasses expose static Derived::builder()) ---
    template<typename Derived>
        requires std::derived_from<Derived, RaggedTimeSeries<TData, WithEntityIds>> &&
                 std::default_initializable<Derived>
    [[nodiscard]] static RaggedTimeSeriesBuilder<Derived> createBuilder();

    // --- CoW view factories (consolidated 3-arg TimeT template + ClockTicksInterval + EntityId set) ---
    template<typename SourceDerived, typename TimeT>
        requires std::derived_from<std::remove_const_t<SourceDerived>, RaggedTimeSeries<TData, WithEntityIds>> &&
                 std::default_initializable<std::remove_const_t<SourceDerived>> &&
                 (std::same_as<TimeT, TimeFrameIndex> || std::same_as<TimeT, ClockTicks>)
    [[nodiscard]] static std::shared_ptr<std::remove_const_t<SourceDerived>> createView(
            std::shared_ptr<SourceDerived> const & source,
            TimeT start_time,
            TimeT end_time);

    template<typename SourceDerived>
        requires std::derived_from<std::remove_const_t<SourceDerived>, RaggedTimeSeries<TData, WithEntityIds>> &&
                 std::default_initializable<std::remove_const_t<SourceDerived>>
    [[nodiscard]] static std::shared_ptr<std::remove_const_t<SourceDerived>> createView(
            std::shared_ptr<SourceDerived> const & source,
            ClockTicksInterval const & interval);

    // --- Point-in-time queries (physical ClockTicks; Nearest default, Exact opt-in) ---
    [[nodiscard]] std::span<TData const> getSpanAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    [[nodiscard]] auto getAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    [[nodiscard]] auto getEntityIdsAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const
        requires(WithEntityIds);

    // --- Point-in-time mutators (physical ClockTicks) ---
    EntityId addAtTime(ClockTicks time, TData const & data, NotifyObservers notify,
                       ClockLookupMode mode = ClockLookupMode::Nearest) requires(WithEntityIds);
    EntityId addAtTime(ClockTicks time, TData && data, NotifyObservers notify,
                       ClockLookupMode mode = ClockLookupMode::Nearest) requires(WithEntityIds);
    void addAtTime(ClockTicks time, TData const & data, NotifyObservers notify,
                   ClockLookupMode mode = ClockLookupMode::Nearest) requires(!WithEntityIds);
    void addAtTime(ClockTicks time, TData && data, NotifyObservers notify,
                   ClockLookupMode mode = ClockLookupMode::Nearest) requires(!WithEntityIds);
    void addAtTime(ClockTicks time, std::vector<TData> const & data_to_add, NotifyObservers notify,
                   ClockLookupMode mode = ClockLookupMode::Nearest);
    void addAtTime(ClockTicks time, std::vector<TData> && data_to_add, NotifyObservers notify,
                   ClockLookupMode mode = ClockLookupMode::Nearest);

    bool clearAtTime(ClockTicks time, NotifyObservers notify,
                     ClockLookupMode mode = ClockLookupMode::Nearest);
    [[nodiscard]] Neuralyzer::Entity::Lineage::RemovalReceipt clearAtTimeWithReceipt(
            ClockTicks time, NotifyObservers notify,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    // --- Entity-set mutations (canonical zero-alloc-on-no-op *WithReceipt API only) ---
    // copyByEntityIdsWithReceipt, moveByEntityIdsWithReceipt,
    // moveByEntityIdsAtTimesWithReceipt, clearByEntityIdsWithReceipt

    // --- Entity-to-physical-time lookup ---
    [[nodiscard]] std::optional<ClockTicks> getClockTicksByEntityId(EntityId entity_id) const
        requires(WithEntityIds);

protected:
    [[nodiscard]] std::optional<TimeFrameIndex> _resolveClockTicks(
            ClockTicks time, ClockLookupMode mode = ClockLookupMode::Nearest) const;
    [[nodiscard]] std::optional<TimeFrameInterval> _resolveClockTicksRange(
            ClockTicksInterval const & interval) const;

    // Target end state (Pass 6): naked TimeFrameIndex query & addAtTime overloads private/protected;
    // TimeIndexAndFrame, 2-arg TimeFrame, hasDataAtTime, getCountAtTime, getElementsInRange,
    // createFilteredCopy, createTimeRangeCopy, getDataByEntityIds, setDataAtTime, emplaceAtTime,
    // flattened_data, and non-receipt copy/move/clearByEntityIds* deleted.
};
```

### 2.4 Alternatives Considered (Tier-0 / Tier-1 Touch Justification)

- **Free-function adapter in Tier 2 (`DataManager`) instead of member overloads on `RaggedTimeSeries`:** *Rejected.* `CorePlotting`, `TransformsV2`, and `Commands` consume `MaskData` / `LineData` / `PointData` / `RaggedAnalogTimeSeries` directly without going through `DataManager`, and privatizing naked `TimeFrameIndex` methods requires the replacement `ClockTicks` methods to be members of `RaggedTimeSeries`.
- **Keep `TimeIndexAndFrame` or expand `TimePosition` in Tier 0:** *Rejected.* Both are legacy pre-strong-`ClockTicks` wrappers carrying a raw/shared `TimeFrame` alongside a `TimeFrameIndex`. Standardizing on `ClockTicks` (8-byte value type) matches `DigitalEventSeries`, `DigitalIntervalSeries`, `CouplingStencil`, and `TemporalGapSegmentation`, and clears the path to retiring both types.
- **Unbound construction via runtime-guarded `appendUnbound` / `UnboundConstructionTag` (Strategy B), callback factory (Strategy C), or `friend` passkey (Strategy D):** *Rejected in favor of Strategy A (`RaggedTimeSeriesBuilder<Derived>`).*
  - Strategy B only checks `!_time_frame` at runtime and still incurs per-element cache/version overhead.
  - Strategy C (lambda sink) is awkward for fallible `std::expected` IO loaders split across helper functions.
  - Strategy D (`friend` allowlist) violates the Upward-Vocabulary Rule by naming Tier-2 classes in Tier-1 headers.
  - Strategy A gives compile-time type-state safety, zero copies ($O(1)$ storage move), faster IO/synthesis, fallible streaming ergonomics, and zero upward dependencies.
- **Move protected implementation bodies into a separate `.ipp` file now:** *Deferred.* Splitting out the two distinct helper classes (`RaggedTimeSeriesView.hpp`, `RaggedTimeSeriesBuilder.hpp`) plus deleting obsolete/duplicate methods gives immediate readability and line-count wins without adding `.ipp` indirection.
- **Store `ClockTicks` directly in `OwningRaggedStorage::_times`:** *Rejected.* Keeping `TimeFrameIndex` internally preserves `0 B` memory overhead, $O(1)$ clock rebinding (`SetTimeFrame` / `withTimeFrame`), and parity with `AnalogTimeSeries` and `DigitalTimeSeries`.

---

## 3. Codebase Audit Table (All Temporal & Obsolete Methods on Ragged Types)

Counts reflect a full `git grep` scan across `src/`, `tests/`, and `benchmark/` (excluding definitions inside `src/DataObjects/RaggedTimeSeries/` and comments):

| Method / Overload Family | Prod Callers (`src/`) | Test / Bench Callers | Current Production Modules | Target Fate |
| :--- | :---: | :---: | :--- | :--- |
| `createFilteredCopy(entity_ids)` *(base & `Spatial`)* | **0** | 2 | *None* | **Delete** in Pass 1 (use `createView(src, ids)` + `materialize()`) |
| `getDataByEntityIds(span \| vector)` | **0** | 6 | *None* | **Delete** in Pass 1 (use `createView(src, ids)` or `getDataByEntityId`) |
| `getElementsInRange(...)` *(all overloads)* | **0** | 9 | *None* | **Delete** in Pass 1 ($O(\log T)$ `createView(src, ClockTicksInterval)` + `elements()` supersedes it) |
| `hasDataAtTime(...)` *(all overloads)* | **0** | 29 | *None* | **Delete** in Pass 1 (use `!getAtTime(t).empty()` / `!getSpanAtTime(t).empty()`) |
| `getCountAtTime(...)` *(all overloads)* | **0** | 32 | *None* | **Delete** in Pass 1 (use `getAtTime(t).size()` / `getSpanAtTime(t).size()`) |
| `setDataAtTime(TimeFrameIndex \| TimeIndexAndFrame, ...)` | **0** | 44 | *None* | **Delete** in Pass 1 (pre-unification relic; use `clearAtTime` + `addAtTime` or `Builder`) |
| `moveByEntityIdsAtTimes(...)` *(non-receipt)* | **0** | **0** | *None* | **Delete** in Pass 1 (0 callers anywhere) |
| `copyByEntityIds` / `moveByEntityIds` / `clearByEntityIds` *(non-receipt, ragged)* | **0** | 10 / 31 / 8 | *None* (`Commands` uses `*WithReceipt`) | **Delete** in Pass 1; migrate `ShadowOracle` & tests to zero-alloc `*WithReceipt` |
| `RaggedAnalogTimeSeries::getDataAtTime(...)` *(both)* | **0** | 66 | *None* | **Delete** in Pass 1 (redundant alias for `getSpanAtTime`) |
| `RaggedAnalogTimeSeries::getValuesAtTimeVec(TimeFrameIndex)` | **0** | 6 | *None* | **Delete** in Pass 1 (`getAtTime` already handles lazy storage) |
| `RaggedAnalogTimeSeries::getTimeIndices()` | **0** | 5 | *None* (10 `src/` hits are on `SparseTimeIndexStorage`) | **Delete** in Pass 1 (redundant with `getTimesWithData()`) |
| `RaggedAnalogTimeSeries::time_slices()` | **0** | 6 | *None* | **Delete** in Pass 1 |
| `emplaceAtTime(TimeFrameIndex, ...)` | **1** | 77 | `DataObjects/Masks/utils/mask_utils.cpp:53` | Migrate single prod caller in Pass 1; **Delete** after test cleanup in Pass 6 |
| `clearAtTimeWithReceipt(TimeIndexAndFrame, ...)` | **1** | 2 | `Commands/DataObjects/Lines/ClearLineDataAtTime.cpp:69` | Switch to `ClockTicks` in Pass 2; **Delete** `TimeIndexAndFrame` overload |
| `createTimeRangeCopy(TimeFrameIndex, TimeFrameIndex)` *(base & `Spatial`)* | **0 live** | 4 | Dead fallback in `GatherResult.hpp:935` | **Delete** fallback & both overloads in Pass 5 |
| `getSpanAtTime(TimeFrameIndex \| TimeIndexAndFrame)` | **3** | 47 | `TransformsV2` (`TensorColumnBuilders`, `ContainerTransform`, `GatherPipelineExecutor`) | **Delete** `TimeIndexAndFrame` in Pass 1; migrate `TransformsV2` in Pass 4; privatize `TimeFrameIndex` in Pass 6 |
| `clearAtTime(TimeFrameIndex \| TimeIndexAndFrame, ...)` | **7** | 18 | `MediaMask_Widget` (3), `Whisker_Widget` (2), `Grabcut_Widget` (1), `Line_Data_LMDB` (1) | Migrate UI to `ClockTicks` in Pass 2; **Delete** `TimeIndexAndFrame` overload |
| `getEntityIdsAtTime(TimeFrameIndex[, TimeFrame])` | **17** | 186 | `Media_Widget` (6), `TableView` (3), `CorePlotting` (3), `DataManager/IPayloadProvider` (2), `DataManager/transforms` (3) | **Delete** 2-arg `(idx, *tf)` in Pass 2; migrate plotting/transforms in Passes 3–4; isolate `IPayloadProvider` in Pass 5 |
| `flattened_data()` *(already `@deprecated`)* | **28** | 15 | `Commands/GetEntityIdsInRange.hpp` + legacy transforms/tests | Migrate remaining callers to `elements()` / `elementsView()` and **Delete** in Pass 5–6 |
| `getAtTime(TimeFrameIndex \| TimeIndexAndFrame \| (idx, *tf))` | **50** *(excl. ATS)* | 521 | `Media_Widget` (13), `DataManager/transforms` (13), `TableView` (4), `DeepLearning_Widget` (4), `Whisker_Widget` (4), `CorePlotting` (3), `python_bindings` (3), `IO/CapnProto` (2), `TransformsV2/ElementRegistry` (1), `DataTransform_Widget` (1), `3DPlot` (1), `Line_Data_LMDB` (1) | **Delete** `TimeIndexAndFrame` & 2-arg overloads in Pass 2; migrate Waves 2–3 in Passes 3–4; privatize naked `TimeFrameIndex` in Pass 6 |
| `addAtTime(TimeFrameIndex \| TimeIndexAndFrame, ...)` | **~60** *(excl. examples)* | 812 | `DataManager/transforms` (10), `DataSynthesizer` (9), `IO` (7), `DeepLearning_Widget` (6), `Media_Widget` (6), `Whisker_Widget` (6), `TransformsV2` (4), `python_bindings` (4), `Grabcut_Widget` (1), `mask_utils` (1), `Line_Data_LMDB` (1) | **Delete** `TimeIndexAndFrame` in Pass 2; migrate live callers to `ClockTicks` (Passes 2–3) and unbound builders (`IO`, `DataSynthesizer`, transforms) to `Derived::builder()` (Pass 5); privatize `TimeFrameIndex` in Pass 6 |
| `createView(source, start, end)` (ragged callers) | **2** | 202 *(all types)* | `GatherResult.hpp:901,919`, `DataManagerTemporalSubset.cpp:71` | Consolidated `TimeT` (`ClockTicks` / `TimeFrameIndex`) in Pass 0; migrate in Pass 5 |
| `getTimesWithData()` | **36** | 127 | `DataManager/transforms` (13), `CorePlotting` (5), `DataManager/TimeIndexExtractor` (3), `DataInspector` (3), `DataTransform_Widget` (3), `TransformsV2` (3), `python_bindings` (3), `IO/CapnProto` (2), `Whisker_Widget` (1) | Replace self-iteration loops with `elements()` / grouped-by-time view in Pass 4 |
| `getTimeByEntityId` / `findTimeByEntityId` | **5** / **8** | 6 / 26 | `IPayloadProvider` (6), `EntityInvariantChecker` (2), `MoveByEntityIds` (1), `LineDrawOperations` (1), `line_kalman_grouping` (1) | Added `getClockTicksByEntityId()`; deduplicate `getTimeByEntityId`/`findTimeByEntityId` into one internal storage lookup in Pass 5 |
| `copyByEntityIdsWithReceipt(..., src_tf, dst_tf)` | **6** | 4 | `CopyByTimeRange.cpp` (3), `CopyByEntityIds.cpp` (3) | Read `this->_time_frame` and `target._time_frame` internally instead of taking raw `TimeFrame const *` args (Pass 5) |

---

## 4. Step-by-Step Checkable Migration Passes

Each pass compiles cleanly and passes `ctest` on its own.

### Pass 0 — Foundation: Add `ClockLookupMode`, `ClockTicks` API Surface, & `RaggedTimeSeriesBuilder`
- [x] **0.1** Confirm the design decisions in Section 1 (`Nearest` default + `Exact` opt-in, no permanent `TimePosition` expansion, remove `-1` mask sentinel, Strategy A `Builder`, API consolidation + companion header split).
- [x] **0.2** Add `enum class ClockLookupMode { Nearest, Exact };` and `TimeFrame::resolveIndexAtTime(ClockTicks, ClockLookupMode = ClockLookupMode::Nearest) const -> std::optional<TimeFrameIndex>` to `src/TimeFrame/TimeFrame.hpp` & `TimeFrame.cpp` (plus unit tests in `tests/TimeFrame/`).
- [x] **0.3** Add `ClockTicks` / `ClockTicksInterval` overloads and `RaggedTimeSeriesBuilder<Derived>` to `src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeries.hpp` (plus `builder()` static factories on `MaskData`, `LineData`, `PointData`, `RaggedAnalogTimeSeries`):
  - `_resolveClockTicks(ClockTicks, ClockLookupMode)` & `_resolveClockTicksRange(ClockTicksInterval)`
  - `getAtTime`, `getSpanAtTime`, `getEntityIdsAtTime` taking `(ClockTicks, ClockLookupMode = ClockLookupMode::Nearest)`
  - `addAtTime(ClockTicks, ..., ClockLookupMode = ClockLookupMode::Nearest)` (copy, move, & vector batch for both entity-bearing and non-entity-bearing), `clearAtTime(ClockTicks, ..., ClockLookupMode = ClockLookupMode::Nearest)`, `clearAtTimeWithReceipt(ClockTicks, ..., ClockLookupMode = ClockLookupMode::Nearest)`
  - `createView(source, ClockTicks start, ClockTicks end)` (consolidated into `createView<SourceDerived, TimeT>`) & `createView(source, ClockTicksInterval)`
  - `getClockTicksByEntityId(EntityId)`
  - `RaggedTimeSeriesBuilder<Derived>` (`reserve`, `append`, `appendBatch`, `std::move(b).build(time_frame)`)
- [x] **0.4** Add unit tests covering `Nearest` vs. `Exact` lookups, non-uniform clocks, cross-clock queries, empty clocks, `nullptr` clock fallback, and zero-copy `Builder` construction for `PointData`, `LineData`, `MaskData`, and `RaggedAnalogTimeSeries`.

---

### Pass 1 — Consolidate & Shrink: Delete Obsolete 0-Prod-Caller APIs + Split Companion Headers
Immediately shed dead pre-view / pre-unification APIs and non-receipt duplicates, and split `RaggedTimeSeriesView` & `RaggedTimeSeriesBuilder` into companion headers (zero production impact):
- [x] **1.1 Split Companion Headers:**
  - Extract `RaggedTimeSeriesView<TData, WithEntityIds>` (+ `RaggedTimeSeries::view()` definition) into `src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeriesView.hpp`.
  - Extract `RaggedTimeSeriesBuilder<Derived>` into `src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeriesBuilder.hpp`.
  - Include both from `RaggedTimeSeries.hpp` so existing callers need no include changes.
- [x] **1.2 Delete Dead Query & Copy APIs (`0` prod callers):**
  - Delete `hasDataAtTime` (all overloads) and `getCountAtTime` (all overloads) — update unit tests to use `!getAtTime(...).empty()` / `.size()` or `getSpanAtTime(...)`.
  - Delete `getElementsInRange` (all overloads) — update the 9 test calls to use `createView(src, ClockTicksInterval)` + `elements()`.
  - Delete `createFilteredCopy` (from both `RaggedTimeSeries.hpp` & `SpatialRaggedTimeSeries.hpp`) and `getDataByEntityIds` (both overloads) — update the 8 test calls to use `createView(src, entity_ids)`.
  - Delete `getSpanAtTime(TimeIndexAndFrame)` and `setDataAtTime` (both `TimeFrameIndex` and `TimeIndexAndFrame` overloads; migrate test calls to `clearAtTime` + `addAtTime` or `Builder`).
- [x] **1.3 Consolidate Entity-Set Mutations onto `*WithReceipt`:**
  - Delete non-receipt `moveByEntityIdsAtTimes` (0 prod, 0 test), `copyByEntityIds`, `moveByEntityIds`, and `clearByEntityIds` on `RaggedTimeSeries`.
  - Update `tests/Entity/oracle_v2/` (`ShadowOracle` method tables) and unit tests to invoke the zero-allocation `*WithReceipt` variants directly.
- [x] **1.4 Delete Obsolete `RaggedAnalogTimeSeries` Wrappers (`0` prod callers):**
  - Delete `getDataAtTime` (both overloads), `getValuesAtTimeVec`, `getTimeIndices`, and `time_slices` from `RaggedAnalogTimeSeries.hpp` & `.cpp`; update tests in `ragged_analog_storage_test.cpp` to use `getSpanAtTime` / `getAtTime` / `getTimesWithData` / `elementsView`.
- [x] **1.5 Migrate Single `emplaceAtTime` Production Call:**
  - Migrate `src/DataObjects/Masks/utils/mask_utils.cpp:53` to `MaskData::builder()` (retiring `emplaceAtTime` after test cleanup in Pass 6).

---

### Pass 2 — Wave 1: Eliminate All `TimeIndexAndFrame`, 2-Arg `(idx, *tf)`, & `convertTo` Call Sites
Migrate every caller that already converts between clocks (projecting `TimePosition` to `ClockTicks` locally so `TimePosition` stays on the retirement path):
- [x] **2.1 `Media_Widget`:**
  - `src/WhiskerToolbox/Media_Widget/Rendering/Media_Window/Media_Window.cpp`: replace all 7 `getAtTime(time_index_and_frame)` and 5 `getEntityIdsAtTime(idx, *tf)` calls with `ClockTicks`; **remove** the legacy `mask->getAtTime(TimeFrameIndex(-1))` static-mask sentinel lookup at line 1500.
  - `src/WhiskerToolbox/Media_Widget/UI/SubWidgets/MediaMask_Widget/MediaMask_Widget.cpp`: replace all `clearAtTime`, `addAtTime`, `getAtTime`, and `convertTo` calls (lines 396–440, 506–543, 603–647) with `ClockTicks`.
  - `src/WhiskerToolbox/Media_Widget/UI/SubWidgets/MediaPoint_Widget/MediaPoint_Widget.cpp`: replace `convertTo` + `addAtTime` (lines 232–236) with `ClockTicks`.
  - `src/WhiskerToolbox/Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.cpp` & `Core/LineDrawOperations.cpp`: replace `convertTo` + `getEntityIdsAtTime` + `getAtTime` (lines 1299–1302), `LoadFrame` (line 949), and `commitNewLineAtTime` / `entityExistsAtTime` with `ClockTicks`.
  - Update `MediaPropertiesWidget.test.cpp` (lines 405–406, 516–517).
- [x] **2.2 `Grabcut_Widget`:**
  - `src/WhiskerToolbox/Grabcut_Widget/Grabcut_Widget.cpp` (lines 231–234): replace `TimeIndexAndFrame` with `ClockTicks`.
- [x] **2.3 `Whisker_Widget`:**
  - `src/WhiskerToolbox/Whisker_Widget/Whisker_Widget.cpp` (lines 454, 485, 498, 631, 657–795, 904, 942): replace `TimeIndexAndFrame` and `convertTo` calls with `ClockTicks`; review `current_time - TimeFrameIndex(1)` at line 714 (previous-frame lookup).
- [x] **2.4 `TableView`:**
  - `src/DataManager/utils/TableView/computers/LineLengthComputer.h` (lines 67, 88, 100)
  - `src/DataManager/utils/TableView/computers/LineSamplingMultiComputer.h` (lines 95–96)
  - `src/DataManager/utils/TableView/computers/LineTimestampComputer.h` (line 66)
  - `src/DataManager/utils/TableView/core/TableView.cpp` (line 157)
  - Convert `targetTF->getTimeAtIndex(tfIndex)` → `ClockTicks` once per row and query `m_lineSource->getAtTime(ticks)` / `getEntityIdsAtTime(ticks)`.
- [x] **2.5 `Commands`:**
  - `src/Commands/DataObjects/Lines/ClearLineDataAtTime.cpp` (lines 27–70): resolve `ClockTicks` instead of `TimeIndexAndFrame` and call `clearAtTimeWithReceipt(ticks, NotifyObservers::Yes)`.
- [x] **2.6 Pass 2 Lock-In Gate:** Delete **all** remaining `TimeIndexAndFrame` overloads (`getAtTime`, `clearAtTime`, `clearAtTimeWithReceipt`, `addAtTime`) and **all** 2-arg `(TimeFrameIndex, TimeFrame const &)` overloads (`getAtTime`, `getEntityIdsAtTime`) from `RaggedTimeSeries.hpp` (plus migrate any remaining unit tests calling them).

---

### Pass 3 — Wave 2: Fix Cross-Clock Bugs in Plotting, Deep Learning, & Multi-Input Transforms
- [x] **3.1 `3DPlot` (live cross-clock bug):**
  - `src/WhiskerToolbox/Plots/3DPlot/Rendering/ThreeDPlotOpenGLWidget.cpp:268`: resolve `position` to `ClockTicks` and call `point_data->getAtTime(ticks)`.
- [x] **3.2 `CorePlotting` & `OnionSkinViewWidget`:**
  - `src/CorePlotting/Mappers/SpatialMapper.hpp` (`mapPointsAtTime`, `mapLinesAtTime`) & `MaskContourMapper.hpp` (`mapMaskContoursAtTime`): accept `ClockTicks` (and/or iterate elements directly when called from `SpatialMapper_AllTimes.hpp` / `SpatialMapper_Window.hpp`).
  - `src/CorePlotting/Mappers/SpatialMapper_Window.hpp` + `src/WhiskerToolbox/Plots/OnionSkinViewWidget/Rendering/OnionSkinViewOpenGLWidget.cpp` (lines 303, 325): audit window center/radius clock handling so multi-clock overlays align in physical `ClockTicks`.
- [x] **3.3 `DeepLearning_Widget`:**
  - `src/WhiskerToolbox/DeepLearning_Widget/Core/SlotAssembler.cpp` (lines 219, 236, 252, 788–812, 1805) & `Inference/ResultProcessor.cpp` (lines 91, 107, 123): resolve media `TimeFrame->getTimeAtIndex(frame)` to `ClockTicks` when reading/writing `PointData`, `MaskData`, and `LineData`.
- [x] **3.4 Multi-container `DataManager/transforms/`:**
  - `Line_Min_Point_Dist/line_min_point_dist.cpp` (lines 125, 131 — live cross-clock bug when `line_data` and `point_data` have different clocks): convert `line_data`'s time to `ClockTicks` before querying `point_data`.
  - `Line_Clip/line_clip.cpp` (line 71) & `Line_Extend/line_extend.cpp` (line 72): resolve reference frame via `ClockTicks`.
  - `Media/whisker_tracing.cpp` (line 47) & `Points/Point_Particle_Filter/point_particle_filter.cpp` (line 128): query `mask_data` via `ClockTicks`.

---

### Pass 4 — Wave 3: Eliminate Self-Iteration `getAtTime(t)` Loops, `TransformsV2`, & Python Bindings
- [x] **4.1 Legacy `DataManager/transforms/` & `DataTransform_Widget` self-iteration loops:**
  - Replace `for (auto t : x->getTimesWithData()) { x->getAtTime(t); }` patterns with `elements()` / grouped-by-time iteration (removes both `getAtTime(TimeFrameIndex)` and $O(T \log T)$ lookups):
    - `Line_Alignment/line_alignment.cpp`
    - `Line_Base_Flip/line_base_flip.cpp`
    - `Line_Clip/line_clip.cpp` (line 93)
    - `Line_Extend/line_extend.cpp` (line 92)
    - `Line_Point_Extraction/line_point_extraction.cpp`
    - `Line_Resample/line_resample.cpp`
    - `Line_Subsegment/line_subsegment.cpp`
    - `Line_Group_To_Intervals/line_group_to_intervals.cpp`
    - `transforms/utils/index_grouping.hpp`
    - `DataTransform_Widget/Lines/LineBaseFlip_Widget/LineBaseFlip_Widget.cpp`
    - `IO/formats/CapnProto/CapnProtoLoader.cpp` & `CapnProtoFormatLoader.cpp`
    - `DataObjects/Lines/IO/LMDB/Line_Data_LMDB.cpp` *(uncompiled/commented out in `DataObjects/Lines/CMakeLists.txt`)*
- [x] **4.2 `TransformsV2`:**
  - `src/TransformsV2/core/ElementRegistry.hpp:1146` (`TimeSeriesOps::getAtTime` — audit if dead or switch to `ClockTicks`).
  - `src/TransformsV2/core/TensorColumnBuilders.cpp:367` (`sampleOutputAtRowTimes` — pass `ClockTicks` or resolve against row `TimeFrame`).
  - `src/TransformsV2/detail/ContainerTransform.hpp:130` (`applyTimeGroupedTransform` — iterate contiguous time groups without random-access `getSpanAtTime(TimeFrameIndex)`).
  - `src/TransformsV2/extension/gatherResult/GatherPipelineExecutor.cpp:50` (`extractSingleFloat` — read first element directly via `elements()` instead of `getTimesWithData()` + `getSpanAtTime()`).
- [x] **4.3 Python Bindings:**
  - `src/python_bindings/bind_line.cpp`, `bind_mask.cpp`, `bind_point.cpp`: expose `ClockTicks` overloads (and decide deprecation timeline for `TimeFrameIndex` in Python scripts).

---

### Pass 5 — Unbound `Builder` Migration, Views, & Internal Storage Plumbing
- [x] **5.1 Migrate Unbound 1-by-1 Construction to `Derived::builder()` (Strategy A):**
  - **`IO/` loaders (6 compiled sites):** `CSVLoader.cpp:1150`, `HDF5Loader.cpp:235,289`, `Mask_Data_HDF5.cpp:19`, `OpenCVLoader.cpp:172`, `Mask_Data_Image.cpp:141`, `Point_Data_Parquet.cpp:83,86` (`Line_Data_LMDB.cpp` is commented out / uncompiled).
  - **`DataSynthesizer/` generators (9 sites):** `MovingLineGenerator`, `StraightLineGenerator`, `CircleMaskGenerator`, `EllipseMaskGenerator`, `MovingMaskGenerator`, `RectangleMaskGenerator`, `GridPointsGenerator`, `MovingPointGenerator`, `RandomPointsGenerator`.
  - **Same-clock output construction in transforms:** `mask_utils.cpp`, legacy `DataManager/transforms/` outputs (10 sites), and `TransformsV2` (`PointCoordinate.cpp`, `ContainerTransform.hpp`, `PipelineOutputBuilder.hpp`).
- [x] **5.2 Range Views (`createView`) & `createTimeRangeCopy` Removal:**
  - `src/DataManager/utils/DataManagerTemporalSubset.cpp:71` & `src/GatherResult/GatherResult.hpp:901,919`: migrate to `ClockTicks` `createView` where appropriate, remove the dead `CopyableTimeRangeDataType` / `createTimeRangeCopy` fallback for ragged types, and **delete `createTimeRangeCopy`** from both `RaggedTimeSeries.hpp` & `SpatialRaggedTimeSeries.hpp`.
- [x] **5.3 `Commands` Receipt & Entity Transfers:**
  - Update `copyByEntityIdsWithReceipt` to derive source/destination clocks from `this->_time_frame` and `target._time_frame` (retiring the raw `TimeFrame const *` parameters in `CopyByEntityIds.cpp` and `CopyByTimeRange.cpp`).
  - Review `MoveByEntityIds.cpp` (`getTimeByEntityId` + `convert_time_index` + `moveByEntityIdsAtTimesWithReceipt`): let `moveByEntityIdsWithReceipt` perform cross-clock conversion internally using `this->_time_frame` and `target._time_frame`.
- [x] **5.4 Retire Deprecated `flattened_data()` & Deduplicate Storage-Coordinate Lookups:**
  - Migrated all remaining `flattened_data()` callers across production sources, `Commands/GetEntityIdsInRange.hpp`, `DataInspector_Widget` table models, IO savers, legacy transforms, and tests/fuzzers to `elements()`, and **deleted `flattened_data()`** from `RaggedTimeSeries.hpp`.
  - Deduplicated storage-coordinate `EntityId -> std::optional<TimeFrameIndex>` lookups by **deleting `getTimeByEntityId`** and standardizing on `findTimeByEntityId` (alongside `getClockTicksByEntityId`), updating `EntityInvariantChecker`, `line_kalman_grouping.cpp`, `IdentityCommands.test.cpp`, and `RaggedMethodTable.hpp`.

---

### Pass 6 — Final Privatization Gate & Test Migration
- [x] **6.1** Migrate remaining Catch2 / GoogleTest call sites in `tests/` and `src/**/*.test.cpp` from naked `TimeFrameIndex` queries (`getAtTime`, `getEntityIdsAtTime`, `getSpanAtTime`) to `ClockTicks`, and unbound test setup from `addAtTime(TimeFrameIndex, ...)` / `emplaceAtTime` to `Derived::builder()` or `ClockTicks`.
- [x] **6.2** Move remaining naked `TimeFrameIndex` methods on `RaggedTimeSeries` (`getAtTime`, `getEntityIdsAtTime`, `getSpanAtTime`, `addAtTime`, `clearAtTime`) to `private`, delete `emplaceAtTime`, and collapse redundant copy/move internal `addAtTime` boilerplate. *(Wired `IPayloadProvider.cpp` to explicit storage-coordinate seam `getEntityIdsAtStorageIndex(TimeFrameIndex)`.)*
- [x] **6.3** Run full build + `ctest` + `run-clang-tidy` + `tools/static_analysis/check_architecture_layers.py` to verify zero remaining external naked `TimeFrameIndex` call sites.

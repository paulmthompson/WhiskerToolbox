# Container Traits, Concepts, & Type-Mapping Consolidation Roadmap

> **Scope:** `DataTypeTraits` (`Tier 0`), `DataManager` (`DataManagerTypes`, `utils/ContainerTypeIndex`, `utils/DataTypeIndexBridge`, `utils/ContainerElementMapping`, `utils/TimeSeriesConcepts`, `utils/ContainerConcepts`, `utils/DataManagerMerge`, `utils/DataManagerTemporalSubset`, `DataManagerSnapshot`), `GatherResult`, `Commands`, `TransformsV2`, and `WhiskerToolbox` widgets (`DataManager_Widget`, `TransformsV2_Widget`, `TriageSession_Widget`, `DeepLearning_Widget`, `DataImport_Widget`, `Feature_Table_Widget`, `Main_Window`).  
> **Trigger:** Adding `MediaData` as a first-class managed container (`DM_DataType::Media`) exposed 9 overlapping `DM_DataType` ↔ string ↔ `std::type_index` tables, missing `MediaData` entries causing a live `SelectionContext` regression in `DataManager_Widget`, stale `Video`/`Images` remnants, incomplete `HasDataTraits` constraints, and ad-hoc `std::is_same_v` container lists in place of shared concepts.  
> **Coordinated Roadmap:** [data_type_variant_refactor_roadmap.md](data_type_variant_refactor_roadmap.md) (`DataTypeVariant` → `DataObjectHandle` + `ContainerOps`). All runtime type tables in this roadmap are driven from a container type list / `DataTraits` rather than `std::variant` internals so they remain 100% compatible with `DataObjectHandle` and never need rework when `DataTypeVariant` is deleted.

---

## 1. JSON Wire-Format Audit & Enum-to-String Strategy

### 1.1 Empirical Audit: Both `snake_case` and `PascalCase` Are Active External JSON Contracts

| Boundary / Persisted Format | Style Currently Used | Parser / Emitter | External Compatibility Impact |
| :--- | :--- | :--- | :--- |
| Data-loading JSON configs (`docs/user_guide/data_loading/*.qmd`, `acquisition_systems/*.qmd`, `test_config.json`) | **`snake_case`** (`"analog"`, `"digital_event"`, `"digital_interval"`, `"points"`, `"mask"`, `"line"`, `"tensor"`, `"time"`, `"media"`) + legacy `"video"`, `"images"` | `stringToDataType` (`JsonConfigLoading.cpp`, `JsonPipelineValidator.cpp`) | **High** — user-authored lab configs & docs depend on `snake_case` and legacy `"video"`/`"images"` |
| `DataManagerSnapshot` golden traces, `Spike2PythonFormatLoader`, `ColumnConfigDialog` (`envelope["input_type"]`) | **`snake_case`** | `convert_data_type_to_string`, `dataTypeToConfigString` | Medium — test fixtures & internal serialized envelopes |
| Commands JSON (`LoadData`, `LoadConfigBuilder`), `DataSynthesizer` (`output_type`), `EntityRegistry` provenance JSON | **`PascalCase`** (`"PointData"`, `"AnalogTimeSeries"`, `"MediaData"`, `"TimeFrame"`) | `parseDataTypeName` (`LoadData.cpp`, `JsonPipelineValidator.cpp`) | **High** — saved command pipelines & provenance logs |
| `SelectionContext::dataFocusType()`, `TransformsV2_Widget` (`envelope["input_type"]`), `DataImportWidgetState`, `CommandInfo::supported_data_types` | **`PascalCase`** | `TypeIndexMapper::stringToContainer`, widget string comparisons | High — saved workspace state & inter-widget contracts |
| `CreateDataParams::data_type` | `reflect-cpp` enum (`CreatableDataType`) | `rfl::json` | Separate enum; unaffected |

### 1.2 Consolidation Pattern: Single Descriptor Table + Explicit Format Tag + Postel's Law

Rather than picking one string style and breaking half of existing JSON files—or maintaining 9 partial `switch`/`if` maps—use the standard **Table-Driven Enum Metadata** pattern:

1. **One `constexpr` descriptor table (`kDataTypeDescriptors` in `DataManagerTypes`)** with exactly one row per `DM_DataType` enumerator holding all three representations side by side:
   - `canonical_key` (`snake_case`, e.g. `"digital_event"`, `"media"`): wire format for data-loading JSON configs and snapshots.
   - `class_name` (`PascalCase`, e.g. `"DigitalEventSeries"`, `"MediaData"`): C++/Python class identity for `SelectionContext`, `TypeIndexMapper`, `TransformsV2`, and `Commands`. Cross-checked at compile time against `T::DataTraits::type_name` via `static_assert`.
   - `display_name` (`Title Case`, e.g. `"Digital Event Series"`, `"Media Data"`): human-readable UI label.
2. **Strict on output (explicit style), permissive on input (Postel's Law):**
   - **Formatting:** Zero-allocation `constexpr std::string_view` accessors `dataTypeKey(DM_DataType)`, `dataTypeClassName(DM_DataType)`, and `dataTypeDisplayName(DM_DataType)` (with `convert_data_type_to_string` delegating to `dataTypeKey`).
   - **Parsing:** One canonical `parseDataType(std::string_view) -> std::optional<DM_DataType>` accepting `canonical_key`, `class_name`, and an isolated `kLegacyDataTypeAliases` table (`"video"` → `Media`, `"images"` → `Media`).
   - All downstream parsers (`TypeIndexMapper::tryStringToContainer`, `CommandRowWidget`, `DataSourceComboHelper`, `LoadData`, `JsonConfigLoading`) delegate to `parseDataType` (or `parseDataTypeKey` where strict snake_case config validation is desired).
3. **Zero drift when adding a container:** All runtime `std::type_index` ↔ `DM_DataType` ↔ string ↔ `is_ragged` tables in `DataManager` are generated by folding over one internal `ManagedContainerTypes<...>` pack + `T::DataTraits`, verified by `static_assert` against `DataTypeVariant` (and later `DataObjectTypeTag`).

---

## 2. Architecture Specification (Parnas + LLVM + Google Style)

### 2.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **`DataTypeTraits` (`Tier 0` — `src/DataObjects/TypeTraits/`):**
  - **Owns:** The compile-time `DataTypeTraitsBase` contract, `HasDataTraits` concept, `consteval containerToString<T>()` / `containerToDmDataType<T>()`, and trait-property concepts (`RaggedContainer`, `TemporalContainer`, `EntityTrackedContainer`, `SpatialContainer`).
  - **Design Secret:** Static compile-time container metadata structure requiring zero concrete container headers.
  - **Non-Goals / Forbidden Knowledge:** Must **not** gain `snake_case` JSON config keys, UI display names, legacy `"video"`/`"images"` aliases, `ObserverData`, `std::type_index`, or `DataManager` concepts. `DataTypeEnum` (`DM_DataType.hpp`) remains **100% untouched** (zero library dependencies).
- **`DataManager` (`Tier 2` — `src/DataManager/`):**
  - **Owns:**
    - `DataManagerTypes.{hpp,cpp}`: Single `DataTypeDescriptor` table (`canonical_key`, `class_name`, `display_name`) and canonical `parseDataType` / `dataType*` formatters.
    - `utils/ContainerTypeIndex.{hpp,cpp}` & `utils/DataTypeIndexBridge.{hpp,cpp}`: Fold-generated runtime `std::type_index` ↔ `DM_DataType` ↔ string ↔ raggedness bridge (including `MediaData`).
    - `utils/TimeSeriesConcepts.hpp`: Element-level concepts (`TimeSeriesElement`, `ClockTimeSeriesElement`, `EntityIdElement`, `EntityElement`, `ClockEntityElement`, `ValueElement`, `ClockValueElement`) and element utility helpers.
    - `utils/ContainerConcepts.hpp` *(new)*: Structural container-capability concepts (`HasElements`, `HasImageSize`, `MutableImageSizeContainer`, `MergeOverwriteCapable`, `ClockTicksViewableContainer`, `MaterializableContainer`).
  - **Design Secret:** How runtime `std::type_index` tables, legacy string aliases, and container capability queries map across all managed containers without requiring UI or command callers to hard-code container lists.
  - **Non-Goals / Forbidden Knowledge:** No `tests/` or `benchmark/` vocabulary under `src/`. `DataManagerTypes.hpp` must never include concrete container headers or `<unordered_map>` (keep `DataTypeDescriptor` lookup `constexpr` over a small `std::array` in `.hpp` or `.cpp` with zero dynamic allocations).
- **`GatherResult` (`Tier 2` — `src/GatherResult/`):**
  - **Owns:** `GatherResult<T>` trial-aligned view collection and `element_type_of<T>` (view-element type mapping, clearly documented as distinct from `DataTraits::element_type` payload types). Reuses `Neuralyzer::Concepts::ClockTicksViewableContainer` instead of defining a private duplicate concept.

### 2.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :---: | :--- |
| `DataTypeEnum` | `0` | `None` (frozen Tier-0 surface untouched) | `None` | **0 files** |
| `DataTypeTraits` | `0` | **Modify:** `DataTypeTraits.hpp` tightens existing `HasDataTraits` concept to also check `type_name`, `dm_data_type`, and `is_spatial` (all 3 already exist on `DataTypeTraitsBase`). **Zero new fields, enums, or includes.** | `None` | Tier 1–3 consumers of `DataTypeTraits.hpp` (one-time compile check) |
| `DataObjects/Media` | `1` | **Optional cleanup:** remove one-off `MediaData::dmDataType()` (only if tests/callers migrated to `containerToDmDataType<MediaData>()`). `0 B` layout change. | `None` | Media consumers only |
| `DataManager` | `2` | **Modify:** `DataManagerTypes.hpp` adds `DataTypeDescriptor`, `dataTypeKey`, `dataTypeClassName`, `dataTypeDisplayName`, `parseDataType` (`<array>`, `<optional>`, `<string_view>` only — no heavy headers); `TimeSeriesConcepts.hpp` fixes `EntityIdElement` refinement, `getEntityId`, `getTime`, removes misplaced `MergeOverwriteCapable`; `ContainerElementMapping.hpp` adds `class MediaData;` fwd-decl and re-exports `HasElements` from `ContainerConcepts.hpp`; `DataTypeIndexBridge.hpp` fixes stale Doxygen. **Add:** `utils/ContainerConcepts.hpp` (structural container concepts; includes `CoreGeometry/ImageSize.hpp`, `Observer/Observer_Data.hpp`, `TimeFrame/ClockTicks.hpp`, `<concepts>`, `<memory>`, `<optional>`). | `None` | Wide for `DataManagerTypes.hpp` (Phase 1); narrow for `utils/` headers |
| `GatherResult` | `2` | **Modify:** `GatherResult.hpp` aliases `ClockTicksViewableDataType` to `Neuralyzer::Concepts::ClockTicksViewableContainer` (zero breaking change). | `None` | `GatherResult` + `TransformsV2` |
| `TransformsV2`, `Commands`, `WhiskerToolbox` | `2 / 3` | **`.cpp` cleanups only** — replace duplicate string/enum switches, inline `requires`, and `typeid(T).name()` calls with canonical `DataManager` helpers. | `None` | Leaf `.cpp` TUs only |
| `tests/*` | `Test` | Add/extend Catch2 tests for `DataTypeTraits`, `DataManagerTypes`, `ContainerTypeIndex`, `DataTypeIndexBridge`, `TimeSeriesConcepts`, `ContainerConcepts`. | `None` | Test targets only |

**Layering Verification:**
1. Strict downward DAG preserved (`Tier 3 → Tier 2 → Tier 1 → Tier 0`); zero new CMake link dependencies.
2. Zero `tests/` or `benchmark/` vocabulary inside `src/`.
3. `0 B` added to any Tier-1 `DataObjects` container or hot SoA buffer.

### 2.3 Literal C++ Header Sketches (Google Style)

```cpp
// MODIFY: src/DataObjects/TypeTraits/include/TypeTraits/DataTypeTraits.hpp
// Tightens HasDataTraits to require all 6 properties already declared on DataTypeTraitsBase.
namespace Neuralyzer::TypeTraits {

template<typename T>
concept HasDataTraits = requires {
    typename T::DataTraits;
    typename T::DataTraits::container_type;
    typename T::DataTraits::element_type;
    { T::DataTraits::type_name } -> std::convertible_to<std::string_view>;
    { T::DataTraits::dm_data_type } -> std::convertible_to<DM_DataType>;
    { T::DataTraits::is_ragged } -> std::convertible_to<bool>;
    { T::DataTraits::is_temporal } -> std::convertible_to<bool>;
    { T::DataTraits::has_entity_ids } -> std::convertible_to<bool>;
    { T::DataTraits::is_spatial } -> std::convertible_to<bool>;
};

} // namespace Neuralyzer::TypeTraits
```

```cpp
// MODIFY: src/DataManager/DataManagerTypes.hpp
// Single source of truth for DM_DataType string representations (no concrete container headers).
struct DataTypeDescriptor {
    DM_DataType type;
    std::string_view canonical_key;  // snake_case JSON config / snapshot key (e.g. "digital_event")
    std::string_view class_name;     // C++ / Python class name (e.g. "DigitalEventSeries")
    std::string_view display_name;   // Human UI label (e.g. "Digital Event Series")
};

/// Canonical snake_case key (e.g. "media", "points", "digital_event", "unknown").
[[nodiscard]] constexpr std::string_view dataTypeKey(DM_DataType type) noexcept;

/// Canonical PascalCase C++ class name (e.g. "MediaData", "PointData", "TimeFrame", "Unknown").
[[nodiscard]] constexpr std::string_view dataTypeClassName(DM_DataType type) noexcept;

/// Human-readable UI label (e.g. "Media Data", "Point Data", "Digital Event Series", "Unknown").
[[nodiscard]] constexpr std::string_view dataTypeDisplayName(DM_DataType type) noexcept;

/// Permissive parser: accepts canonical_key, class_name, and legacy aliases ("video", "images").
/// Returns std::nullopt if unrecognized.
[[nodiscard]] constexpr std::optional<DM_DataType> parseDataType(std::string_view name) noexcept;

// Back-compat thin wrappers (may be phased out once call sites migrate):
[[nodiscard]] std::string convert_data_type_to_string(DM_DataType type); // -> std::string{dataTypeKey(type)}
[[nodiscard]] DM_DataType stringToDataType(std::string_view s);          // -> parseDataType(s) for snake_case+legacy
[[nodiscard]] std::optional<DM_DataType> parseDataTypeName(std::string_view name); // -> parseDataType(name)
```

```cpp
// NEW: src/DataManager/utils/ContainerConcepts.hpp
// Structural container-capability concepts (decoupled from element-level TimeSeriesConcepts.hpp).
#pragma once

#include "CoreGeometry/ImageSize.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>

namespace Neuralyzer::Concepts {

/// Containers exposing an elements() range (element-level transform pipeline eligible).
template<typename T>
concept HasElements = requires(T const & t) {
    { t.elements() };
};

/// Containers with a 2D image canvas dimension (MediaData, PointData, LineData, MaskData).
template<typename T>
concept HasImageSize = requires(T const & t) {
    { t.getImageSize() } -> std::convertible_to<ImageSize>;
};

/// Spatial containers whose canvas dimensions can be updated or rescaled (PointData, LineData, MaskData).
template<typename T>
concept MutableImageSizeContainer = HasImageSize<T> && requires(T & t, ImageSize size) {
    { t.setImageSize(size) };
    { t.changeImageSize(size) };
};

/// Containers supporting in-place overwrite-merge into another instance of the same type.
template<typename T>
concept MergeOverwriteCapable = requires(T const & source, T & target) {
    { source.mergeOverwriteTo(target, NotifyObservers::Yes) } -> std::same_as<std::optional<std::size_t>>;
};

/// Containers supporting zero-copy physical ClockTicks window view creation.
template<typename T>
concept ClockTicksViewableContainer = requires(
        std::shared_ptr<T> source,
        ClockTicks start,
        ClockTicks end) {
    { T::createView(source, start, end) } -> std::same_as<std::shared_ptr<T>>;
};

/// Containers supporting deep copy materialization via materialize().
template<typename T>
concept MaterializableContainer = requires(T const & t) {
    { t.materialize() };
};

} // namespace Neuralyzer::Concepts
```

```cpp
// MODIFY: src/DataManager/utils/TimeSeriesConcepts.hpp
// Fixes EntityIdElement hierarchy and ClockTicks helper symmetry.
namespace Neuralyzer::Concepts {

template<typename T>
concept EntityIdElement = requires(T const & t) {
    { t.id() } -> std::convertible_to<EntityId>;
};

template<typename T>
concept EntityElement = TimeSeriesElement<T> && EntityIdElement<T>;

template<typename T>
concept ClockEntityElement = ClockTimeSeriesElement<T> && EntityIdElement<T>;

template<ClockTimeSeriesElement T>
[[nodiscard]] constexpr ClockTicks getTime(T const & elem) { return elem.time(); }

template<EntityIdElement T>
[[nodiscard]] constexpr EntityId getEntityId(T const & elem) { return elem.id(); }

} // namespace Neuralyzer::Concepts
```

```cpp
// MODIFY: src/DataManager/utils/ContainerTypeIndex.cpp & DataTypeIndexBridge.cpp
// Single internal pack of all 9 managed containers (verified by static_assert against DataTypeVariant
// today and DataObjectTypeTag once DataObjectHandle lands).
namespace {
template<typename... Ts> struct TypeList {};

using ManagedContainers = TypeList<
        MediaData, PointData, LineData, MaskData,
        AnalogTimeSeries, RaggedAnalogTimeSeries,
        DigitalEventSeries, DigitalIntervalSeries, TensorData>;

// Compile-time guard: every managed container satisfies HasDataTraits AND matches DataManagerTypes.
// Any future container added to ManagedContainers automatically populates:
//   - tryDmDataTypeToContainerTypeIndex / containerTypeIndexToDmDataType
//   - TypeIndexMapper::containerToString(type_index)
//   - TypeIndexMapper::isContainerRagged(type_index)
//   - TypeIndexMapper::tryStringToContainer(name) (via parseDataType -> tryDmDataTypeToContainerTypeIndex)
}
```

### 2.4 Alternatives Considered (Tier-0 Surface & Naming Style)

1. **Put `DataTypeDescriptor` (`snake_case` + `class_name` + `display_name`) in Tier-0 `DM_DataType.hpp` — Rejected.**
   - Violates the Frozen Tier-0 Surface rule and `DM_DataType.hpp`'s explicit `@note` boundary. Editing a UI display name or legacy JSON alias would trigger full Tier 1–3 rebuilds, and Tier 0 would learn about JSON config schemas and UI labels (Upward-Vocabulary violation).
   - Keeping `DataTypeDescriptor` in Tier-2 `DataManagerTypes.hpp` and verifying `dataTypeClassName(T::DataTraits::dm_data_type) == T::DataTraits::type_name` via `static_assert` in `DataManager` gives identical compile-time safety with zero Tier-0 churn.
2. **Force all JSON inputs/outputs to a single style (`snake_case` only or `PascalCase` only) — Rejected for input, optional later for output.**
   - User-authored data-loading JSON configs (`docs/user_guide/data_loading/*.qmd`) rely on `snake_case` (`"digital_event"`, `"video"`, `"images"`), whereas Command sequences (`LoadData`) and workspace state rely on `PascalCase` (`"PointData"`, `"MediaData"`).
   - Table-driven output + permissive `parseDataType` input eliminates 100% of code duplication today with zero breaking changes, and makes any future output convergence (e.g., standardizing all new JSON schemas on `snake_case`) a single-line toggle.
3. **Add `is_media` / `is_viewable` / `is_mergeable` booleans to Tier-0 `DataTypeTraitsBase` — Rejected.**
   - Structural C++20 concepts (`HasImageSize`, `MutableImageSizeContainer`, `ClockTicksViewableContainer`, `MergeOverwriteCapable`, `MaterializableContainer`) in Tier-2 `ContainerConcepts.hpp` self-verify against actual member functions, cannot go stale, and add zero surface area to Tier 0.
4. **Return `std::expected<T, E>` instead of `std::optional<T>` on all type-lookup / parse helpers — Selectively rejected (`std::optional` preferred for single-reason probes).**
   - In C++23, `std::expected<T, E>` is ideal when callers must distinguish **multiple failure reasons** or propagate structured diagnostics (`TransformsV2::PipelineError`, `Diagnostics`, `Parquet` IO).
   - For single-reason absence / probing helpers (`parseDataType`, `containerTypeIndexToDmDataType`, `tryContainerToElement`, `tryElementToContainer`, `variantElementCount`), there is only one absent outcome and probing is normal control flow (e.g., `tryElementToContainer(t).value_or(t)` or container-only types like `MediaData`/`TensorData`). Using `std::expected<T, std::string>` would heap-allocate on misses and break `constexpr`/`noexcept`, while a 1-value error enum is isomorphic to `std::optional<T>` with extra ceremony.
   - **Exception:** If callers of `tryDmDataTypeToContainerTypeIndex` or `tryStringToContainer` ever need to distinguish *"unknown name"* vs *"non-container `DM_DataType::Time`"* without inspecting the input, a zero-allocation `std::expected<std::type_index, TypeMappingError>` (enum error, never `std::string`) is a clean C++23 upgrade; today every caller already has the input key/enum in scope and formats its own contextual error (`CommandResult::error`, `PipelineError`), so `std::optional` remains the simplest, zero-overhead fit.

---

## 3. `TransformsV2` Impact & Concept-Duplication Audit

`TransformsV2` is intentionally **not** rewritten as part of this roadmap, but auditing it surfaced both a minor behavioral impact and a clear list of local concept duplications to clean up during the future `TransformsV2` de-templatization:

### Immediate Impact of Phases 1–4 on `TransformsV2`
- **Zero template breakage:** Keeping `ElementFor_t<C>` (alias of `element_type_t<C>`), `ContainerFor_t<E>`, `ElementForSafe_t<C>`, and `has_element_type_v<C>` in `ContainerElementMapping.hpp` keeps all `TransformsV2` templates compiling untouched. `MediaData` satisfies `HasDataTraits` and fails `HasElements` / `has_element_type_v`, so element-level paths (`TransformPipeline.cpp:131,172`, `DataManagerIntegration.cpp:812`) safely skip it.
- **Behavioral improvement in `register_transformsv2_commands.cpp:36–41` (`validateLoadedSubPipeline`):** Previously, `tryDmDataTypeToContainerTypeIndex(DM_DataType::Media)` returned `std::nullopt`, causing `validateLoadedSubPipeline` to silently return `valid = true` for `MediaData` inputs. Once Phase 1 adds `MediaData`, `resolveTypeChain(typeid(MediaData), ...)` runs and properly rejects incompatible transform steps (and allows future `MediaData` container transforms). Verify no existing command-validation test relies on `Media` bypassing validation.
- **Phase 4 throwing-wrapper removal:** All production `src/TransformsV2/` code already uses the non-throwing `TypeIndexMapper::try*` methods; only `src/TransformsV2/algorithms/MaskArea/MaskArea.test.cpp:464–473` calls the throwing overloads.

### Concept / `requires` Duplication Found Inside `TransformsV2` (Deferred to Future `TransformsV2` Refactor)
- **Inline `requires { c.elements(); }` repeated 7 times** instead of `HasElements<C>`: `TransformPipeline.cpp:132,173`, `TransformPipeline.hpp:890,900`, `ContainerTransform.hpp:158,191`, `FlatZipView.hpp:392`.
- **Inline `getImageSize` / `setImageSize` check** (`DataManagerIntegration.cpp:966`) duplicating `HasImageSize` / `MutableImageSizeContainer`.
- **Inline `getNumSamples()` / `getTotalEntryCount()` check** (`TransformPipeline.hpp:271–273`) duplicating `variantElementCount`, and redundant `requires { obj.getTimeFrame(); }` / `setTimeFrame` checks (`DataManagerIntegration.cpp:579`, `TensorColumnBuilders.cpp:509`, `PipelineOutputBuilder.hpp:118,129`) even though every managed container has `getTimeFrame`/`setTimeFrame`.
- **Internal element-extractor duplication:** `detail/ExtractElement.hpp` (`extractTime`, `extractElement`) and `detail/FlatZipView.hpp:39–80` (`TimeExtractor`, `DataExtractor`) are near-identical copies of each other and neither leverages `TimeSeriesConcepts.hpp`.
- **Unused include:** `extension/RangeReductionTypes.hpp:44` includes `TimeSeriesConcepts.hpp` only for documentation comments on runtime boolean flags (`requires_time_series_element`, etc.), not actual C++20 concept constraints.
- **Orthogonal domain concepts:** Transform-callable concepts in `ElementTransform.hpp`, `RangeReductionTypes.hpp`, and `ValueProjectionTypes.hpp` are `TransformsV2`-specific and do **not** overlap with `DataManager` container/element concepts.

---

## 4. Execution Phases

### Phase 1: Single `DataTypeDescriptor` Table + Fix `MediaData` Gaps `[STANDALONE-PREREQ]` — Completed
*Fixes the live `DataManager_Widget` `SelectionContext` regression and eliminates string/type_index drift for `MediaData`.*

- [x] **Tier 0 (`DataTypeTraits.hpp`):** Add `type_name`, `dm_data_type`, and `is_spatial` checks to `HasDataTraits`; explicitly declare `is_spatial = false` in `DigitalEventSeries::DataTraits` and `DigitalIntervalSeries::DataTraits`; fix stale `WhiskerToolbox::TypeTraits` namespace in `src/DataObjects/TypeTraits/README.md`.
- [x] **Tier 2 (`DataManagerTypes.{hpp,cpp}`):** Introduce `DataTypeDescriptor`, `kDataTypeDescriptors`, `kLegacyDataTypeAliases`, `dataTypeKey`, `dataTypeClassName`, `dataTypeDisplayName`, and `parseDataType`. Make `convert_data_type_to_string`, `stringToDataType`, and `parseDataTypeName` thin wrappers over the single table.
- [x] **Tier 2 (`ContainerTypeIndex.cpp` & `DataTypeIndexBridge.{hpp,cpp}`):**
  - Drive `tryDmDataTypeToContainerTypeIndex`, `containerTypeIndexToDmDataType`, `containerToString(type_index)`, and `isContainerRagged(type_index)` from `ManagedContainers` + `DataTraits` (adds `MediaData` everywhere automatically; removes the double-hop `TypeIndexMapper::stringToContainer(...)` inside `tryDmDataTypeToContainerTypeIndex`).
  - Route `TypeIndexMapper::tryStringToContainer(name)` through `parseDataType(name)` → `tryDmDataTypeToContainerTypeIndex(*dt)` (automatically adds `"MediaData"`, `"media"`, `"video"`, `"images"`, and `"ragged_analog"`).
  - Add `static_assert` checking `dataTypeClassName(T::DataTraits::dm_data_type) == T::DataTraits::type_name` for all 9 containers.
  - Fix stale `(Video, Images, Time, Unknown)` Doxygen in `DataTypeIndexBridge.hpp` and add `class MediaData;` forward declaration to `ContainerElementMapping.hpp`.
- [x] **Verify:** Unit tests in `tests/DataManager/utils/ContainerTypeIndex.test.cpp` and `DataTypeIndexBridge` / `DataManagerTypes` tests covering all 9 containers including `MediaData` and `RaggedAnalogTimeSeries` (`"ragged_analog"`), plus `SelectionContext` focus check for `MediaData`.

### Phase 2: Eliminate Downstream String/Enum/Variant Duplication `[STANDALONE-PREREQ]` — Completed
*Deletes the 6+ hand-written copy-pasted switches and stale `Video`/`Images` checks across `DataManager` and `WhiskerToolbox`.*

- [x] **`DataManager_Widget.cpp:131–142`:** Replace `try { dmDataTypeToContainerTypeIndex → containerToString } catch { convert_data_type_to_string }` with `dataTypeClassName(dm_type)` (zero exceptions, always emits `"MediaData"`).
- [x] **`TransformsV2Properties_Widget.cpp:597–624`:** Replace `resolveDataTypeFromManager` switch with `dataTypeClassName(dm->getType(key))` (filter out `Unknown`/`Time`).
- [x] **`CommandRowWidget.cpp:25–47` & `DataSourceComboHelper.cpp:101–112`:** Replace `dataTypesFromClassNames` and `typesFromHint` with `parseDataType(name)` (fixes missing `RaggedAnalog`, `DigitalEvent`, `DigitalInterval`).
- [x] **`DataManager.cpp:185–192`:** Delete anonymous `variantDmDataType` duplicate; use `variantToDmDataType` (or share one helper respecting nullability).
- [x] **`DataManagerSnapshot.cpp:62–92,249`:** Replace 8 `entityCount` overloads with `variantElementCount` (or a single helper); fix stale `// Video, Images, Time, Unknown` comment.
- [x] **`DataManagerMerge.cpp:126` & `DataManagerTemporalSubset.cpp:53,93`:** Replace mangled `typeid(T).name()` with `container_name_v<T>`.
- [x] **Stale `Video`/`Images` UI cleanup:** Remove dead `"video"`/`"images"` branches in `Feature_Table_Widget.cpp:147,155`; update `JsonConfigLoading.cpp:910–914` to emit `dataTypeClassName(DM_DataType::Media)` (`"MediaData"`) and `mainwindow.cpp:746–749` to accept `"MediaData"` (with legacy `"VideoData"`/`"ImageData"` fallback); remove redundant `TypeIndexMapper::containerToString<Container>()` wrapper and one-off `MediaData::dmDataType()` (migrate test assertions to `containerToDmDataType<MediaData>()`).
- [x] **Deduplicate `individualInputToContainerType`:** Share one helper between `TypeChainResolver.cpp` and `MultiInputKeyResolver.cpp`.
- [x] **Verify:** Full build + `ctest` across `DataManager`, `TransformsV2`, `Commands`, and `WhiskerToolbox` widget tests.

### Phase 3: Concept Cleanup & Structural Container Concepts `[STANDALONE-PREREQ]`
*Fixes `TimeSeriesConcepts.hpp` symmetry bugs and replaces ad-hoc `std::is_same_v` container lists with shared structural concepts.*

- [ ] **New `src/DataManager/utils/ContainerConcepts.hpp`:** Define `HasElements`, `HasImageSize`, `MutableImageSizeContainer`, `MergeOverwriteCapable`, `ClockTicksViewableContainer`, and `MaterializableContainer`.
- [ ] **Fix `src/DataManager/utils/TimeSeriesConcepts.hpp`:**
  - Make `EntityElement` and `ClockEntityElement` refine `EntityIdElement`.
  - Widen `getEntityId` to `EntityIdElement` (so `ClockTicksWithId` and `ClockTicksIntervalWithId` work).
  - Add `ClockTimeSeriesElement` overload of `getTime`.
  - Remove `MergeOverwriteCapable` (re-export via `#include "ContainerConcepts.hpp"` temporarily if any external caller includes `TimeSeriesConcepts.hpp`, then drop unused `Observer_Data.hpp` include).
  - Update stale header Doxygen (`ClockTicksWithId`, note that `MediaData`/`TensorData` are non-element-iterable).
- [ ] **Adopt structural concepts in consumers:**
  - `DataManagerMerge.cpp:81,144`: replace both inline `requires` blocks with `MergeOverwriteCapable<DataT>`.
  - `DataManagerTemporalSubset.cpp:31–62`: replace 7-type `std::is_same_v` list + `isUnsupportedTemporalSubsetType` with `ClockTicksViewableContainer<T>`.
  - `GatherResult.hpp:105`: alias `ClockTicksViewableDataType` to `Neuralyzer::Concepts::ClockTicksViewableContainer`.
  - `SetImageSize.cpp:108`, `ChangeImageSize.cpp`, `CloneData.cpp:47,63–81`: constrain on `MutableImageSizeContainer<DataT>` / `HasImageSize<DataT>` / `MaterializableContainer<DataT>`.
  - `ContainerElementMapping.hpp`: re-export `HasElements` from `ContainerConcepts.hpp` and clearly document `ElementFor_t<C>` (payload type) vs `Gather::element_type_of_t<C>` (view-element type), plus audit `DigitalIntervalSeries::DataTraits::element_type` (`ClockTicksIntervalWithId` vs `TimeFrameInterval` / `ClockTicksInterval`).
- [ ] **Verify:** Compile-time `static_assert` matrix in `tests/DataManager/utils/ContainerConcepts.test.cpp` verifying every container in `ManagedContainers` (especially `MediaData` and `TensorData`) against every concept in `DataTypeTraits.hpp` and `ContainerConcepts.hpp`, plus `TimeSeriesConcepts.test.cpp` covering `ClockTicksWithId` / `ClockTicksIntervalWithId`.

### Phase 4: Deprecate Throwing Type-Index Wrappers (Tier-2 Convention Alignment)
*Aligns `ContainerTypeIndex` and `DataTypeIndexBridge` with the Tier 0–2 non-throwing (`std::optional` / `std::expected`) convention.*

- [ ] Migrate remaining callers of `TypeIndexMapper::stringToContainer`, `elementToContainer`, `containerToElement`, and `dmDataTypeToContainerTypeIndex` (`TransformsV2Properties_Widget.cpp`, tests) to the non-throwing `try*` variants.
- [ ] Remove the throwing wrappers once zero production callers remain.
- [ ] **Verify:** `git grep` confirms zero throwing type-index wrappers remain under `src/DataManager/` and `src/TransformsV2/`, and all `ctest` suites pass.

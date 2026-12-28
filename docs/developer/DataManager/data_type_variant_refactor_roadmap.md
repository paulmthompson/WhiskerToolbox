# `DataTypeVariant` → `DataObjectHandle` Refactoring Roadmap

> **Scope:** `DataManager` (`DataManagerTypes.hpp`, `DataManager`, `IPayloadProvider`, `utils/`, legacy V1 `transforms/`), `TransformsV2`, `DataSynthesizer`, `Commands`, `TensorDesign`, `PythonBridge`, `WhiskerToolbox`, and `tests/`.  
> **Goal:** Eliminate compile-time template bloat and `std::visit` instantiation explosions caused by `DataTypeVariant` (`std::variant<9 std::shared_ptr<T>>`) by replacing it with a 24-byte, `<variant>`-free, forward-declaration-safe `DataObjectHandle` (`std::shared_ptr<void>` + `DM_DataType`), a once-compiled static `ContainerOps` function-pointer table, an opt-in `switch`-based `visitDataObject` dispatcher, and registration-time binary transform dispatch in `TransformsV2`.  
> **Prerequisite Completed:** `MediaData` → `MediaStorageWrapper` + `DM_DataType::Media` refactor ([media_storage_wrapper_roadmap.md](../DataObjects/Media/media_storage_wrapper_roadmap.md)). All 9 managed container types are now concrete `ObserverData` subclasses with a compile-time 1:1 bijection to `DM_DataType` via `T::DataTraits::dm_data_type`.  
> **Coordinated Build-Time Roadmap:** [build_time_optimization_roadmap.qmd](../build_time_optimization_roadmap.qmd) (tracks orthogonal `reflect-cpp`, `nlohmann::json`, `RaggedTimeSeries`, PCH, and build-system optimizations alongside this architectural refactor; shared touchpoints are cross-referenced below).  
> **Related Code:** `src/DataObjects/DataTypeEnum/include/DataTypeEnum/DM_DataType.hpp` · `src/DataManager/DataManagerTypes.hpp` · `src/DataManager/DataManager.hpp` · `src/DataManager/IPayloadProvider.hpp` · `src/TransformsV2/core/DataManagerIntegration.cpp` · `src/TransformsV2/detail/ParamExecutor.hpp`

---

## 1. Quantitative Audit & Root Causes of Compile-Time Bloat

### 1.1 Repository Footprint (`DataTypeVariant` ∪ `getDataVariant` = 213 files)

| Subsystem | Explicit `DataTypeVariant` Files | Additional `getDataVariant` (`auto`) Callers | Combined Files | Dominant Usage Pattern |
| :--- | :---: | :---: | :---: | :--- |
| `src/DataManager/transforms/` (V1) | 90 | 0 | 90 | Single-type unwrap (`std::get_if` / `holds_alternative` / `std::get`); 2 `std::visit`s |
| `src/DataSynthesizer/` | 26 | 0 | 26 | Return `std::make_shared<T>(...)` from 20 generators into `GeneratorFunction` |
| `src/TransformsV2/` | 25 | 0 | 25 | **9×9 nested `std::visit`** in `DataManagerIntegration.cpp`, plus 10+ unary `std::visit`s |
| `src/Commands/` | 10 | 10 | 20 | 14 `std::visit`s (mostly 3–5 subset types or trivial `rawPtr()` / count queries) |
| `src/DataManager/` (core + utils) | 15 | 2 | 17 | **16 `std::visit`s in `DataManager.cpp`**, **9 in `IPayloadProvider.cpp`**, 3 in `utils/` |
| `src/WhiskerToolbox/` | 4 | 10 | 14 | `DataTransform_Widget` + 7 param widgets, `DataInspector*`, `BaseDataView.hpp` |
| `tests/` | 12 | 2 | 14 | `test_data_manager`, `oracle_v2` (`ContainerDigest`, `MetamorphicLineageVerifier`), import/pipeline tests |
| `src/python_bindings/` | 1 (doc) | 2 | 3 | `bind_datamanager.cpp` (`getData` dispatch), `PythonBridge.hpp` |
| `src/TensorDesign/` | 1 | 0 | 1 | `TensorDesignBuilder.cpp` |
| **Total** | **184** | **29** | **213** | |

### 1.2 Three Distinct Compile-Time Costs

1. **Quadratic 9×9 `std::visit` Instantiation Explosion (`src/TransformsV2/core/DataManagerIntegration.cpp:1281–1338`) & Header-Inline Batch Dispatch (`src/TransformsV2/detail/ParamExecutor.hpp:113–156`):**
   - `DataManagerPipelineExecutor::executeMultiInputStep` wraps `input1` and `input2` in a nested `std::visit` over `DataTypeVariant × DataTypeVariant` = **81 template instantiations** of both `tryExecuteBinaryContainerTransformAny<C1, C2>` and `executeBinaryTransformImpl<C1, C2>`. Under `-O3` (`my-clang-timetrace`), `DataManagerIntegration.cpp` alone costs **94.0 s** (26.1 s FE, 67.8 s BE; ~200 s under ASan `my-clang-release`).
   - Of those 81 pairs, **49 pairs** (`7 × 7` containers satisfying `has_element_type_v`) instantiate full `FlatZipView` + `TransformPipeline` + `4 × PipelineOutputBuilder` (`RaggedAnalogTimeSeries`, `LineData`, `PointData`, `MaskData`) = **196 inner `run_and_collect` template bodies** inside one `.cpp` file.
   - In reality, `src/TransformsV2/core/RegisteredTransforms.cpp` registers only **6 binary container transforms** across **4 container pairs** (`DIS×DIS`, `DIS×ATS`, `DIS×DES`, `TensorData×DES`) and **3 binary element transforms** across **2 container pairs** (`LineData×PointData`, `LineData×LineData`).
   - Meanwhile, unary container transforms in `ElementRegistry` already avoid `std::visit` via `IContainerExecutor` + `executeContainerTransformDynamic`. Separately in the same `TransformsV2/detail/` layer, `inline IParamExecutor::executeBatchErased()` in `ParamExecutor.hpp:113–156` instantiates a nested `BatchVariant × ElementVariant` `std::visit` in **94 TUs (108.2 CPU-s)** and can be out-of-lined into `ParamExecutor.cpp` during Phase 1.
2. **Pervasive `<variant>` Machinery, `OverlayPayloadProvider` Header Weight, & Uniform-Op `std::visit` Boilerplate:**
   - Every TU including `DataManagerTypes.hpp` or `DataManager.hpp` parses `<variant>` and instantiates 9-alternative copy/move/destroy/comparison tables for `std::variant<9 std::shared_ptr<T>>`, even though all 9 alternatives share the identical runtime representation (a single 16-byte `std::shared_ptr` control block).
   - `src/DataManager/IPayloadProvider.hpp` is **#3 slowest header build-wide (224.8 s inclusive / 202.7 s self across 381 TUs, avg 532–590 ms/TU)** because inline `OverlayPayloadProvider` forces all 381 consumers to instantiate `std::optional<DataTypeVariant>` and `<unordered_map>` even though only **6 files** in the entire repository construct an `OverlayPayloadProvider`.
   - `DataManager.cpp` executes **16 `std::visit` calls** for uniform operations shared by all 9 containers (`DM_DataType` tag read, null check, duplicate-pointer check inside `O(N)` loops, `version()`, `setTimeFrame()`, `addObserver()`, `removeObserver()`, `bindContainerIdentity()`).
   - Because `std::variant<9 shared_ptrs>` lacks an empty state, `DataManager::getDataVariant()` and `IPayloadProvider::getPayload()` wrap it in `std::optional<DataTypeVariant>` (`32 B`), introducing a double-null footgun (engaged `std::optional` holding a null `std::shared_ptr<MediaData>`).
3. **Subset-Type Over-Instantiation:**
   - Callers operating on only 3–5 container types (`IPayloadProvider.cpp`, `SetImageSize.cpp`, `CopyByTimeRange.cpp`, `MoveByTimeRange.cpp`, `CopyByEntityIds.cpp`, `MoveByEntityIds.cpp`, `DeleteByEntityIds.cpp`) still instantiate all 9 `std::visit` branches and require complete headers for unrelated containers (`MediaData`, `TensorData`).

---

## 2. Locked-In Design Decisions

1. **`DataObjectHandle` = `std::shared_ptr<void>` + `DM_DataType` (`sizeof == 24 B`), Zero `<variant>`:**
   - Identical size to `DataTypeVariant` (`16 B shared_ptr<void> + 1 B DM_DataType + 7 B padding`) and **8 bytes smaller** than `std::optional<DataTypeVariant>` (`32 B`) because default-constructed `DataObjectHandle{}` (`_type == DM_DataType::Unknown`, `_ptr == nullptr`) is natively empty (`!handle`).
   - Because `std::shared_ptr<T>` already type-erases its deleter in its control block, converting `std::shared_ptr<T> → std::shared_ptr<void>` and `std::static_pointer_cast<T>(_ptr)` both work on **incomplete (forward-declared) `T`**. Callers that only pass, store, or extract handles never need complete container headers or `<variant>`.
   - Copy, move, destruction, `type()`, `operator bool()`, `rawPtr()`, and `operator==` compile to straight-line non-templated code with **zero jump tables**.
2. **Compile-Time `DataObjectTypeTag<T>` Verified Against `HasDataTraits<T>`:**
   - `DataObjectHandle.hpp` maps the 9 forward-declared containers from `DataTypeEnum/DM_DataType.hpp` via `DataObjectTypeTag<T>` and concept `ManagedDataObject<T>`.
   - `ContainerOps.cpp` (which includes all 9 container headers once) asserts both `static_assert(DataObjectTypeTag<T>::value == T::DataTraits::dm_data_type)` for every container and pairwise tag uniqueness across all 9 types so the tag table can never drift or collide.
   - **Empty vs. Typed-Null Policy:** Constructing `DataObjectHandle{std::shared_ptr<T>{nullptr}}` preserves `_type = DataObjectTypeTag<T>::value` while `operator bool()` returns `false` and `get<T>()` returns `nullptr` (matching `DataTypeVariant` semantics where `holds_alternative` is `true` on a null `shared_ptr`, without ever throwing `std::bad_variant_access`). **Caller validity rule:** because a typed-null handle has `isEmpty() == false` while `operator bool() == false`, callers checking for a usable non-null container must always write `if (handle)` (or `if (auto * ptr = handle.getPtr<T>())`), **never** `if (!handle.isEmpty())`. *(Alternative before Phase 2: normalize null inputs to `DM_DataType::Unknown` if you prefer `is<T>()` to imply non-null.)*
3. **Static `ContainerOps` Dispatch Table Compiled Once in `ContainerOps.cpp` (`.cpp`-Only Include Boundary):**
   - Exposes a 9-entry static table of plain function pointers indexed by `DM_DataType` for uniform container lifecycle ops (`asObserver`, zero-allocation aliasing `asObserverShared`, `getTimeFrame`, `setTimeFrame`, `version`, `containerId`, `containerIdentity`, `bindContainerIdentity`, `unbindContainerIdentity`, `owningEntityIds`, `tryBindFreshContainer`, `elementOrRowCount`, `storageTimeBounds`, `containerTypeIndex`, `sharedPtrTypeIndex`).
   - Eliminates uniform-op `std::visit` sites across `DataManager.cpp`, `Commands`, `TransformsV2`, and `TransformRegistry.cpp` with zero virtual functions added to Tier-1 containers.
   - **Strict `.cpp`-only include boundary:** `ContainerOps.hpp` includes `Entity/EntityTypes.hpp` and `<span>` (`std::span<EntityId const>` — under C++23 libstdc++ 15, `std::span` instantiations average ~62 ms each and total 231.4 s build-wide). Therefore **`DataObjectHandle.hpp`, `DataManagerTypes.hpp`, `DataManager.hpp`, and `IPayloadProvider.hpp` must NEVER `#include "ContainerOps.hpp"`** — only `.cpp` implementation files include it.
4. **Opt-In `DataObjectDispatch.hpp` + Direct `switch` for Subset Callers:**
   - `DataObjectDispatch.hpp` (`visitDataObject(handle, visitor)` via `switch (handle.type())`) is **never** included by `DataObjectHandle.hpp`, `DataManagerTypes.hpp`, or `DataManager.hpp`. Only the ~12 `.cpp` TUs needing full 9-way generic dispatch include it.
   - `visitDataObject` requires `@pre !handle.isEmpty()` and terminates the invalid branch with `assert(false ...); std::unreachable();` (C++23 `<utility>`) so `-DNDEBUG` Release builds never silently invoke the `MediaData` branch with a null pointer. Empty-safe callers check `if (handle)` first or use `visitDataObjectOr(handle, visitor, fallback)`.
   - Subset callers (`IPayloadProvider.cpp`, `SetImageSize.cpp`, discrete-element commands) write a concise `switch (handle.type())` calling `handle.getPtr<T>()`, compiling only the 3–5 types they actually handle.
5. **Strike the 9×9 `TransformsV2` Bottleneck First (Phase 1) via Sparse Registration-Time Double Dispatch (+ `ParamExecutor.cpp` Out-of-Lining):**
   - Fixing `DataManagerIntegration.cpp` via `IBinaryContainerExecutor` + registration-time `BinaryElementRunnerFn` moves double-dispatch instantiation from the call site ($O(N^2) = 81$ dense pairs) to the registration site ($O(K)$ sparse registered transforms).
   - Piggybacking `IParamExecutor::executeBatchErased()` out-of-lining into `ParamExecutor.cpp` (Build-Time Roadmap Step 2.1, **−108 s** across 94 TUs) captures both `TransformsV2` nested-`std::visit` wins in one pass.
   - **Tail-latency coordination:** Because `src/TransformsV2/core/RegisteredTransforms.cpp` is already the **#1 slowest TU in the build (162.4 s)**, split `RegisteredTransforms.cpp` into per-domain registration files ([build_time_optimization_roadmap.qmd](../build_time_optimization_roadmap.qmd) Step 4.1a) **before or alongside** Phase 1 so registration-time binary runners do not pile onto the slowest single-core TU.
   - Phase 1 requires zero `DataManager` changes, delivers the largest single-TU compile-time win immediately, and serves as a **measured decision gate** before investing in Phases 2–5.
6. **Zero-Breakage Transitional Bridge (`DataObjectHandleBridge.hpp`, Deleted in Phase 5):**
   - During Phases 2–4, `DataObjectHandle.hpp` stays 100% `<variant>`-free. A temporary `DataObjectHandleBridge.hpp` provides `toDataTypeVariant(DataObjectHandle const &)` and `fromDataTypeVariant(DataTypeVariant const &)` so `DataManager` can migrate its internal storage in Phase 3 while external callers migrate incrementally in Phases 4a–4d.

---

## 3. Architecture Specification (Parnas + LLVM + Google Style)

### 3.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **`DataManager` (`Tier 2` — `src/DataManager/`):**
  - **Owns:** `DataObjectHandle` (`DataObjectHandle.hpp`), static lifecycle dispatch table `ContainerOps` (`ContainerOps.{hpp,cpp}`), opt-in full dispatcher `visitDataObject` (`DataObjectDispatch.hpp`), and `IPayloadProvider` payload queries.
  - **Design Secret:** How heterogeneous hosted containers are type-erased in memory (`std::shared_ptr<void>` + `DM_DataType`), how uniform lifecycle operations dispatch without virtual methods on Tier-1 types (`ContainerOps` static table), and how `ObserverData` aliasing pointers are projected from type-erased storage.
  - **Non-Goals / Forbidden Knowledge:** `DataObjectHandle.hpp` remains completely unaware of `<variant>`, `EntityRegistry`, `TimeFrame` internals, `TransformsV2`, `Commands`, `Qt6`, and any `tests/` or `benchmark/` vocabulary.
- **`TransformsV2` (`Tier 2` — `src/TransformsV2/`):**
  - **Owns:** Type-erased binary container executors (`IBinaryContainerExecutor` / `TypedBinaryContainerExecutor`) and registration-time `BinaryElementRunnerFn` factories inside `ElementRegistry`, hiding concrete binary transform signatures from `DataManagerIntegration.cpp`.
  - **Non-Goals:** `DataManagerIntegration.cpp` never includes concrete binary container algorithm headers (`AnalogIntervalPeak.hpp`, `DigitalIntervalBoolean.hpp`, `IntervalReduction.hpp`, `SpikeWaveformExtraction.hpp`) and never instantiates Cartesian `(C1 × C2)` templates over unregistered container pairs.
- **Explicit Non-Goals (Out of Scope for Phases 1–5):**
  - **Tier 0 (`DataTypeEnum`, `DataTypeTraits`, `ObserverData`) & Tier 1 (`DataObjects/*`):** **100% untouched.** Zero new Tier-0 headers or enum changes; zero virtual base classes or extra bytes on Tier-1 containers.
  - **`LoadedDataVariant` (`src/IO/core/DataLoader.hpp`, Tier 2 `DataManagerIO`):** `DataManager` depends on `DataManagerIO` (`DataManager → DataManagerIO`), so `DataManagerIO` cannot depend on `DataManager::DataObjectHandle`. `LoadedDataVariant` has no quadratic `std::visit` hotspots and converts cleanly to `DataObjectHandle` in one 8-line helper in `src/Commands/IO/LoadData.cpp`.
  - **`DataViewObjectVariant` (`src/WhiskerToolbox/DataInspector_Widget/Inspectors/IDataView.hpp`, Tier 3 `DataViews`):** Stays decoupled from `DataManager` so detached import previews work without `DataManager`; `BaseDataView.hpp` gains a tiny `setDataObjectFromHandle` overload.
  - **Value-Type Element/Column Variants:** `TransformsV2`'s `ElementVariant` / `BatchVariant` (small value elements `float`, `Point2D<float>`, `Line2D`, `Mask2D`) and `TableView`'s `ColumnTypeInfo` variants are orthogonal value unions and remain untouched.

### 3.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DataTypeEnum` / Tier-0 libs | `0` | `None` (frozen Tier-0 surface untouched) | `None` | **0 files** |
| `DataObjects/*` (`MediaData`, `LineData`, etc.) | `1` | `None` (`0 B` added to any Tier-1 container or hot SoA buffer) | `None` | **0 files** |
| `DataManagerIO` | `2` | `None` (`LoadedDataVariant` untouched) | `None` | **0 files** |
| `DataManager` | `2` | **Add:** `DataObjectHandle.hpp` (`<memory>`, `DM_DataType.hpp`), `ContainerOps.hpp` (`.cpp`-only; never included by `DataManager.hpp`/`IPayloadProvider.hpp`), `DataObjectDispatch.hpp`, `OverlayPayloadProvider.hpp` (Phase 3b split out of `IPayloadProvider.hpp`), temp `DataObjectHandleBridge.hpp` (deleted Phase 5). **Modify:** `DataManagerTypes.hpp` & `DataManager.hpp` drop `<variant>` and `DataTypeVariant` (Phase 5); `IPayloadProvider.hpp` returns `DataObjectHandle` and drops `<unordered_map>` + `OverlayPayloadProvider` (Phase 3b). **Layout:** `sizeof(DataObjectHandle) == 24 B` (vs. `24 B` `DataTypeVariant`, `32 B` `std::optional<DataTypeVariant>`). | `None` | Wide in Phases 3 & 5; leaf-only in Phase 2 |
| `TransformsV2` | `2` | **Phase 1:** `detail/ContainerExecutor.hpp` adds `IBinaryContainerExecutor` / `TypedBinaryContainerExecutor` & `IBinaryElementSink` / `BinaryElementRunnerFn`; `detail/ParamExecutor.hpp` out-of-lines `IParamExecutor::executeBatchErased` into `detail/ParamExecutor.cpp`; `core/ElementRegistry.hpp` adds `executeBinaryContainerTransformDynamic` & `getBinaryElementRunner`. **Phase 4c:** replace `DataTypeVariant` with `DataObjectHandle`. | `None` | `TransformsV2` + downstream tests |
| `DataSynthesizer` | `2` | **Phase 4b:** `GeneratorTypes.hpp` `GeneratorFunction` returns `DataObjectHandle` | `None` | `DataSynthesizer` (26 files) |
| `Commands` | `2` | **Phase 4a:** `Validation.hpp`, `LoadData.hpp`, `CloneData.hpp`, `CreateData.hpp`, `DeleteData.hpp`, `CommandProvenanceHelpers.hpp` accept/store `DataObjectHandle` | `None` | `Commands` (20 files) |
| `TensorDesign` | `2` | **Phase 4b:** `TensorDesignBuilder.cpp` only (no public `.hpp` change) | `None` | Leaf TU |
| `PythonBridge` | `2` | **Phase 4a:** `PythonBridge.hpp`, `bind_datamanager.cpp` use `DataObjectHandle` + `visitDataObject` | `None` | Leaf target |
| `DataViews` / `WhiskerToolbox` | `3` | **Phase 4a:** `BaseDataView.hpp` adds `setDataObjectFromHandle`; `DataTransform_Widget.hpp` stores `DataObjectHandle` | `None` | Leaf GUI targets (14 files) |
| `tests/*` | `Test` | **Phase 2:** add `tests/DataManager/test_data_object_handle.cpp`. **Phases 3–4d:** migrate 14 existing test files. | `None` | Test targets only |

**Layering Verification:**
1. Strict downward DAG preserved (`Tier 3 → Tier 2 → Tier 1 → Tier 0`); zero new CMake link edges added anywhere.
2. Zero `tests/` or `benchmark/` vocabulary introduced under `src/`.
3. Per-handle cost is `24 B` (same as `DataTypeVariant`, `-8 B` vs. `std::optional<DataTypeVariant>`); `0 B` added to any Tier-1 container or hot SoA buffer.

### 3.3 Literal C++ Header Sketches Grouped by Exact File Path (Google Style)

```cpp
// NEW: src/DataManager/DataObjectHandle.hpp
// Zero <variant>, zero complete container headers, forward-declaration safe.
#pragma once

#include "DataTypeEnum/DM_DataType.hpp"

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

template<typename T>
struct DataObjectTypeTag; // Primary undefined: prevents wrapping non-container types.

template<> struct DataObjectTypeTag<MediaData>             { static constexpr DM_DataType value = DM_DataType::Media; };
template<> struct DataObjectTypeTag<PointData>             { static constexpr DM_DataType value = DM_DataType::Points; };
template<> struct DataObjectTypeTag<LineData>              { static constexpr DM_DataType value = DM_DataType::Line; };
template<> struct DataObjectTypeTag<MaskData>              { static constexpr DM_DataType value = DM_DataType::Mask; };
template<> struct DataObjectTypeTag<AnalogTimeSeries>      { static constexpr DM_DataType value = DM_DataType::Analog; };
template<> struct DataObjectTypeTag<RaggedAnalogTimeSeries>{ static constexpr DM_DataType value = DM_DataType::RaggedAnalog; };
template<> struct DataObjectTypeTag<DigitalEventSeries>    { static constexpr DM_DataType value = DM_DataType::DigitalEvent; };
template<> struct DataObjectTypeTag<DigitalIntervalSeries> { static constexpr DM_DataType value = DM_DataType::DigitalInterval; };
template<> struct DataObjectTypeTag<TensorData>            { static constexpr DM_DataType value = DM_DataType::Tensor; };

template<typename T>
concept ManagedDataObject = requires {
    { DataObjectTypeTag<std::remove_cv_t<T>>::value } -> std::convertible_to<DM_DataType>;
};

/// Non-owning-tag + shared_ptr<void> type-erased handle for hosted DataManager containers.
/// Thread-safety: same as std::shared_ptr (refcount atomic; concurrent mutation of *this is not).
class DataObjectHandle {
public:
    DataObjectHandle() noexcept = default;
    DataObjectHandle(std::nullptr_t) noexcept {}

    // Implicit construction from any managed std::shared_ptr<T> (works for incomplete T).
    template<ManagedDataObject T>
    DataObjectHandle(std::shared_ptr<T> ptr) noexcept
        : _ptr(std::move(ptr)),
          _type(DataObjectTypeTag<std::remove_cv_t<T>>::value) {}

    [[nodiscard]] DM_DataType type() const noexcept { return _type; }
    [[nodiscard]] bool isEmpty() const noexcept { return _type == DM_DataType::Unknown; }
    [[nodiscard]] explicit operator bool() const noexcept {
        return _ptr != nullptr && _type != DM_DataType::Unknown;
    }

    template<ManagedDataObject T>
    [[nodiscard]] bool is() const noexcept {
        return _type == DataObjectTypeTag<std::remove_cv_t<T>>::value;
    }

    /// Returns typed shared_ptr on exact tag match, or nullptr on mismatch/empty (never throws).
    template<ManagedDataObject T>
    [[nodiscard]] std::shared_ptr<T> get() const noexcept {
        return is<T>() ? std::static_pointer_cast<T>(_ptr) : std::shared_ptr<T>{};
    }

    /// Zero-refcount-bump typed raw pointer access (non-owning; lifetime tied to *this).
    template<ManagedDataObject T>
    [[nodiscard]] T * getPtr() const noexcept {
        return is<T>() ? static_cast<T *>(_ptr.get()) : nullptr;
    }

    /// O(1) identity pointer for duplicate-pointer checks and type-erased saver APIs.
    [[nodiscard]] void const * rawPtr() const noexcept { return _ptr.get(); }
    [[nodiscard]] void * mutableRawPtr() const noexcept { return _ptr.get(); }
    [[nodiscard]] std::shared_ptr<void> const & rawSharedPtr() const noexcept { return _ptr; }

    void reset() noexcept {
        _ptr.reset();
        _type = DM_DataType::Unknown;
    }

    [[nodiscard]] bool operator==(DataObjectHandle const & rhs) const noexcept {
        return _type == rhs._type && _ptr == rhs._ptr;
    }

private:
    std::shared_ptr<void> _ptr;
    DM_DataType _type{DM_DataType::Unknown};
};

static_assert(sizeof(DataObjectHandle) == sizeof(std::shared_ptr<void>) + alignof(std::shared_ptr<void>));
```

```cpp
// NEW: src/DataManager/ContainerOps.hpp
// Static once-compiled function-pointer table replacing uniform-op std::visit sites.
// INCLUDE BOUNDARY: .cpp files ONLY. NEVER included by DataObjectHandle.hpp,
// DataManagerTypes.hpp, DataManager.hpp, or IPayloadProvider.hpp (avoids pulling
// EntityTypes.hpp + std::span<EntityId const> into 380+ consumer headers).
#pragma once

#include "DataObjectHandle.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <typeindex>

class EntityRegistry;
class ObserverData;
class TimeFrame;
struct ContainerIdentity;
struct FreshContainerBindRequest;
struct FreshContainerBindResult;
struct TimeFrameInterval;

struct ContainerOps {
    ObserverData * (*as_observer)(void * obj) noexcept;
    std::shared_ptr<ObserverData> (*as_observer_shared)(std::shared_ptr<void> const & obj) noexcept;
    std::shared_ptr<TimeFrame> (*get_time_frame)(void const * obj);
    void (*set_time_frame)(void * obj, std::shared_ptr<TimeFrame> const & tf);
    std::uint32_t (*version)(void const * obj) noexcept;
    EntityId (*container_id)(void const * obj) noexcept;
    ContainerIdentity const * (*container_identity)(void const * obj) noexcept;
    void (*bind_container_identity)(
            void * obj,
            std::shared_ptr<EntityRegistry> const & registry,
            EntityId container_id,
            std::uint32_t synced_version);
    void (*unbind_container_identity)(void * obj);
    /// Returns owning element EntityIds span for discrete-element containers; empty span otherwise.
    std::span<EntityId const> (*owning_entity_ids)(void const * obj) noexcept;
    FreshContainerBindResult (*try_bind_fresh_container)(
            void * obj,
            std::shared_ptr<EntityRegistry> const & registry,
            FreshContainerBindRequest const & request);
    /// Sample/entry/row count for provenance & size validation; std::nullopt for MediaData.
    std::optional<std::size_t> (*element_or_row_count)(void const * obj) noexcept;
    /// Inclusive [min, max] storage TimeFrameIndex bounds via T::storageTimeBounds(); std::nullopt when empty or non-time-indexed.
    std::optional<TimeFrameInterval> (*storage_time_bounds)(void const * obj);
    std::type_index container_type_index;  ///< e.g. typeid(PointData)
    std::type_index shared_ptr_type_index; ///< e.g. typeid(std::shared_ptr<PointData>) (for V1 registry)
};

/// Returns the static ops table for @p type, or nullptr for Time / Unknown.
[[nodiscard]] ContainerOps const * containerOps(DM_DataType type) noexcept;

/// Convenience: returns containerOps(handle.type()) when handle is non-null, else nullptr.
[[nodiscard]] inline ContainerOps const * containerOps(DataObjectHandle const & handle) noexcept {
    return handle ? containerOps(handle.type()) : nullptr;
}
```

```cpp
// NEW: src/DataManager/DataObjectDispatch.hpp
// Opt-in 9-way switch dispatcher. NEVER included by DataObjectHandle.hpp or DataManager.hpp.
// Only the ~12 .cpp TUs performing genuine 9-type generic dispatch include this header.
#pragma once

#include "DataObjectHandle.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <cassert>
#include <utility>

/// Dispatches @p visitor with `std::shared_ptr<ConcreteT>` matching `handle.type()`.
/// @pre `!handle.isEmpty()` (callers should check `if (handle)` before dispatching, or use `visitDataObjectOr`).
template<typename Visitor>
decltype(auto) visitDataObject(DataObjectHandle const & handle, Visitor && visitor) {
    switch (handle.type()) {
        case DM_DataType::Media:           return std::forward<Visitor>(visitor)(handle.get<MediaData>());
        case DM_DataType::Points:          return std::forward<Visitor>(visitor)(handle.get<PointData>());
        case DM_DataType::Line:            return std::forward<Visitor>(visitor)(handle.get<LineData>());
        case DM_DataType::Mask:            return std::forward<Visitor>(visitor)(handle.get<MaskData>());
        case DM_DataType::Analog:          return std::forward<Visitor>(visitor)(handle.get<AnalogTimeSeries>());
        case DM_DataType::RaggedAnalog:    return std::forward<Visitor>(visitor)(handle.get<RaggedAnalogTimeSeries>());
        case DM_DataType::DigitalEvent:    return std::forward<Visitor>(visitor)(handle.get<DigitalEventSeries>());
        case DM_DataType::DigitalInterval: return std::forward<Visitor>(visitor)(handle.get<DigitalIntervalSeries>());
        case DM_DataType::Tensor:          return std::forward<Visitor>(visitor)(handle.get<TensorData>());
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            break;
    }
    assert(false && "visitDataObject called on empty or non-container DataObjectHandle");
    std::unreachable(); // C++23 <utility>: never silently invoke MediaData in -DNDEBUG builds
}

/// Empty-safe wrapper: invokes @p fallback when `!handle` (empty or null), else dispatches @p visitor.
template<typename Visitor, typename Fallback>
decltype(auto) visitDataObjectOr(
        DataObjectHandle const & handle,
        Visitor && visitor,
        Fallback && fallback) {
    if (!handle) {
        return std::forward<Fallback>(fallback)();
    }
    return visitDataObject(handle, std::forward<Visitor>(visitor));
}
```

```cpp
// NEW (Temporary, Phases 2–4 ONLY; deleted in Phase 5): src/DataManager/DataObjectHandleBridge.hpp
// Isolates <variant> conversion so DataObjectHandle.hpp stays <variant>-free from day 1.
#pragma once

#include "DataManagerTypes.hpp"
#include "DataObjectHandle.hpp"

#include <optional>

[[nodiscard]] DataObjectHandle fromDataTypeVariant(DataTypeVariant const & variant) noexcept;
[[nodiscard]] std::optional<DataTypeVariant> toDataTypeVariant(DataObjectHandle const & handle) noexcept;
```

```cpp
// MODIFY (Final Phase 5 State): src/DataManager/DataManagerTypes.hpp
// Drops #include <variant> and DataTypeVariant; re-exports DataObjectHandle.
#include "DataObjectHandle.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
// ... DataInfo, DataGroup, convert_data_type_to_string, stringToDataType, parseDataTypeName unchanged ...
```

```cpp
// MODIFY (Final Phase 5 State): src/DataManager/DataManager.hpp
// Drops #include <variant>; getContainerIds<T>/getKeys<T> delegate to non-templated DM_DataType methods.
class DataManager : public IPayloadProvider {
public:
    [[nodiscard]] std::vector<EntityId> getContainerIds(DM_DataType type) const;
    [[nodiscard]] std::vector<std::string> getKeys(DM_DataType type) const;

    template<ManagedDataObject T>
    [[nodiscard]] std::vector<EntityId> getContainerIds() const {
        return getContainerIds(DataObjectTypeTag<T>::value);
    }

    template<ManagedDataObject T>
    [[nodiscard]] std::vector<std::string> getKeys() const {
        return getKeys(DataObjectTypeTag<T>::value);
    }

    /// Returns empty DataObjectHandle (!handle) when missing; no std::optional double-null.
    [[nodiscard]] DataObjectHandle getDataObject(EntityId container_id) const;
    [[nodiscard]] DataObjectHandle getDataObject(std::string const & key) const;

    [[nodiscard]] DataObjectHandle getPayload(VersionedEntityId id) const override;

    template<ManagedDataObject T>
    [[nodiscard]] std::shared_ptr<T> getData(EntityId container_id) const {
        auto const it = _data_by_id.find(container_id);
        return it != _data_by_id.end() ? it->second.get<T>() : nullptr;
    }

    ContainerWriteResult writeData(
            std::string const & key,
            DataObjectHandle data,
            TimeKey const & time_key,
            ContainerWriteOptions const & options);

    ContainerWriteResult reviseDataInPlace(
            EntityId container_id,
            DataObjectHandle revised_data,
            ContainerWriteOptions const & options = ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision});

    void setData(std::string const & key, DataObjectHandle data, TimeKey const & time_key);

    template<ManagedDataObject T>
    void setData(std::string const & key, std::shared_ptr<T> data, TimeKey const & time_key) {
        setData(key, DataObjectHandle{std::move(data)}, time_key);
    }

private:
    std::unordered_map<EntityId, DataObjectHandle> _data_by_id;
    void _retireContainerInRegistry(DataObjectHandle const & handle);
    [[nodiscard]] ContainerWriteResult _reviseHostedContainerInPlace(
            EntityId container_id,
            DataObjectHandle revised_data,
            EntityId override_clock_id,
            ContainerWriteOptions const & options);
};
```

```cpp
// MODIFY (Phase 3b): src/DataManager/IPayloadProvider.hpp
// Drops <unordered_map> and extracts OverlayPayloadProvider to its own header (6 callers vs. 381 consumers).
class IPayloadProvider : public IElementCoordinateResolver {
public:
    /// Returns empty DataObjectHandle when evicted/missing/version-mismatched.
    [[nodiscard]] virtual DataObjectHandle getPayload(VersionedEntityId id) const = 0;

    [[nodiscard]] virtual DataObjectHandle getLatestPayload(EntityId container_id) const {
        return getPayload(VersionedEntityId{.id = container_id, .version = 0U});
    }
};

// NEW (Phase 3b): src/DataManager/OverlayPayloadProvider.hpp (+ OverlayPayloadProvider.cpp)
// Extracted from IPayloadProvider.hpp (Build-Time Roadmap Step 2.2) so 375 non-overlay TUs
// never parse <unordered_map> or OverlayPayloadProvider's maps. Preserves multi-version
// historical lookup semantics ((C, v=1) and (C, v=2) coexisting simultaneously).
class OverlayPayloadProvider final : public IPayloadProvider {
public:
    explicit OverlayPayloadProvider(IPayloadProvider const * base = nullptr) noexcept;
    ~OverlayPayloadProvider() override;
    void putPayload(VersionedEntityId id, DataObjectHandle payload);
    void putClock(EntityId clock_id, std::shared_ptr<TimeFrame> clock);
    void clear() noexcept;
    [[nodiscard]] DataObjectHandle getPayload(VersionedEntityId id) const override;
    using IPayloadProvider::getClock;
    [[nodiscard]] std::shared_ptr<TimeFrame> getClock(EntityId clock_id) const override;
    [[nodiscard]] EntityRegistry const * entityRegistry() const noexcept override;
    [[nodiscard]] EntityRegistry * mutableEntityRegistry() const noexcept override;
private:
    IPayloadProvider const * _base{nullptr};
    std::unordered_map<VersionedEntityId, DataObjectHandle> _versioned_payloads;
    std::unordered_map<EntityId, std::uint32_t> _latest_version_by_id;
    std::unordered_map<EntityId, std::shared_ptr<TimeFrame>> _clocks;
};
```

```cpp
// MODIFY (Phase 1): src/TransformsV2/detail/ContainerExecutor.hpp
// Mirrors unary IContainerExecutor so binary container transforms dispatch dynamically
// without any 9x9 std::visit or manual std::any_cast ladder in DataManagerIntegration.cpp.
// (Uses DataTypeVariant in Phase 1; switched to DataObjectHandle in Phase 4c.)
namespace Neuralyzer::Transforms::V2 {

class IBinaryContainerExecutor {
public:
    virtual ~IBinaryContainerExecutor() = default;

    [[nodiscard]] virtual DataTypeVariant execute(
            std::string const & name,
            DataTypeVariant const & input1,
            DataTypeVariant const & input2,
            ComputeContext const & ctx) const = 0;
};

template<typename InContainer1, typename InContainer2, typename OutContainer, typename Params>
class TypedBinaryContainerExecutor final : public IBinaryContainerExecutor {
public:
    explicit TypedBinaryContainerExecutor(Params params);

    [[nodiscard]] DataTypeVariant execute(
            std::string const & name,
            DataTypeVariant const & input1,
            DataTypeVariant const & input2,
            ComputeContext const & ctx) const override;
};

/// Sink passed into a registered binary element runner so output collection
/// (PipelineOutputBuilder<OutContainer, OutElem>, 4 output types) is instantiated once
/// in DataManagerIntegration.cpp rather than 49x inside <Container1, Container2>.
class IBinaryElementSink {
public:
    virtual ~IBinaryElementSink() = default;
    virtual void reserve(std::size_t slot0_count) = 0;
    virtual void add(
            TimeFrameIndex time,
            ElementVariant const & value,
            std::size_t source_index1) = 0;
};

struct BinaryElementRunMetadata {
    std::shared_ptr<TimeFrame> time_frame;
    std::optional<ImageSize> image_size;
    std::size_t slot0_total_count{0};
};

/// Registration-time binary element runner: unwraps valid (Container1, Container2) pairs
/// for (In1, In2), casts Params ONCE, runs FlatZipView calling typed func(e1, e2, params)
/// directly (eliminating per-row std::any boxing & head_exec->executeAny indirection),
/// applies any fused tail_execs, and emits results into @p sink.
///
/// Supports many-to-one element-to-container mappings (e.g. float -> AnalogTimeSeries OR
/// RaggedAnalogTimeSeries via a ContainersForElement<ElemT> list: at most 2x2 = 4 pairs
/// for a float binary transform, and 1x1 = 1 pair for Line2D / Point2D / Mask2D).
using BinaryElementRunnerFn = std::function<std::optional<BinaryElementRunMetadata>(
        DataTypeVariant const & input1,
        DataTypeVariant const & input2,
        std::any const & params_any,
        std::span<std::pair<std::string, IParamExecutor *> const> tail_execs,
        IBinaryElementSink & sink)>;

} // namespace Neuralyzer::Transforms::V2

// MODIFY (Phase 1): src/TransformsV2/core/ElementRegistry.hpp
class ElementRegistry {
public:
    /// Mirrors executeContainerTransformDynamic for 2-input container transforms.
    [[nodiscard]] DataTypeVariant executeBinaryContainerTransformDynamic(
            std::string const & name,
            DataTypeVariant const & input1,
            DataTypeVariant const & input2,
            std::any const & params_any,
            ComputeContext const & ctx = {}) const;

    /// Look up the registration-time FlatZipView runner for a binary element transform.
    [[nodiscard]] BinaryElementRunnerFn const * getBinaryElementRunner(
            std::string const & transform_name) const;
};
```

### 3.4 Alternatives Considered

| Option | Pros | Cons / Why Rejected or Chosen |
| :--- | :--- | :--- |
| **1. Keep `DataTypeVariant` (`std::variant`) and only fix `DataManagerIntegration.cpp` 9×9 visit** | Smallest diff; captures the single worst TU (`DataManagerIntegration.cpp`). | Leaves `<variant>` in `DataManager.hpp` for all 200+ TUs, retains 40+ `std::visit` sites, forces 9-way over-instantiation on 3–5-type callers, and preserves `32 B` `std::optional<DataTypeVariant>` double-null semantics. |
| **2. `DataObjectHandle` (`shared_ptr<void>` + `DM_DataType`) + static `ContainerOps` + opt-in `switch` dispatch *(Chosen)*** | `24 B` exact layout; zero `<variant>` in `DataManager.hpp`; works with forward-declared types; zero Tier-0/Tier-1 edits; eliminates uniform-op `std::visit`s and subset over-instantiation; clean empty state. | Requires phased migration across 213 files (90 of which are legacy V1 transforms with low compile-time ROI); GDB/LLDB shows `shared_ptr<void>` unless a pretty-printer is added; adds touchpoints when introducing a 10th container type (guarded by `static_assert` / `-Wswitch`). |
| **3. `std::shared_ptr<ObserverData>` + `DM_DataType` tag** | Direct `handle.asObserver()` without table lookup. | **Rejected:** Upcasting `shared_ptr<T> → shared_ptr<ObserverData>` and `static_pointer_cast<T>` both require **complete definitions of `T`** at every call site, breaking forward-declaration decoupling and preventing future `TimeFrame` representation. |
| **4. Custom raw `union { std::shared_ptr<MediaData> ... }` + `DM_DataType` tag** | Explicit `switch` instead of `std::visit`. | **Rejected:** Still requires handwritten 9-way copy/move/destructor switches and forces all 9 pointer types into the header. `std::shared_ptr<void>` already type-erases the deleter in its control block for free. |
| **5. Virtual base class `IDataObject` in Tier-1 `DataObjects`** | Direct virtual method dispatch without a table. | **Rejected:** Violates Tier-1's non-polymorphic concrete-container architecture (just enforced on `MediaData`), adds vptrs to Tier-1 objects, and leaks Tier-2 orchestration concepts (`EntityRegistry` binding, `DataManager` writes) downward into Tier-1. |
| **6. Place `DataObjectHandle` in Tier-0 (`DataTypeEnum`) to also unify `LoadedDataVariant` & `DataViewObjectVariant`** | Single handle type across IO, DataManager, and DataViews. | **Deferred / Rejected for Phases 1–5** per `AGENTS.md` Frozen Tier-0 Surface Trigger: placing the handle in Tier-2 `DataManager` keeps Tier-0/Tier-1 completely untouched (`0` Tier-0/1 rebuilds). Promotion can happen later as an independent follow-up if `LoadedDataVariant` ever becomes a compile-time bottleneck. |

---

## 4. Compile-Time Benchmark Plan

Per `.agents/skills/benchmarking-and-profiling/SKILL.md`, record quantitative compile-time benchmarks on **`my-clang-timetrace`** (`out/build/Clang/TimeTrace`, `-O3`, `ClangBuildAnalyzer` / `-ftime-trace` — apples-to-apples with [build_time_optimization_roadmap.qmd](../build_time_optimization_roadmap.qmd)) alongside local **`my-clang-release`** wall-clock checks at four checkpoints (**Baseline**, **Post-Phase 1**, **Post-Phase 3**, **Post-Phase 5**) before claiming wins:

1. **Single-TU & header `-ftime-trace` (`ClangBuildAnalyzer` on `my-clang-timetrace`):**
   - `src/TransformsV2/core/DataManagerIntegration.cpp` (primary target — **94.0 s** baseline under `-O3` [~200 s under ASan `my-clang-release`], expected drop to **~20–35 s** under `-O3` in Phase 1 alone)
   - `src/TransformsV2/detail/ParamExecutor.hpp` across 94 TUs (**88.8 s** self-parse + **108.2 s** nested `std::visit` — expected drop to <5 s in Phase 1)
   - `src/DataManager/DataManager.cpp` (**19.4 s** baseline; 16 `std::visit`s removed in Phase 3a)
   - `src/DataManager/IPayloadProvider.cpp` (**14.0 s** baseline; 9 `std::visit`s replaced with subset `switch`es in Phase 3b) and `src/DataManager/IPayloadProvider.hpp` across 381 TUs (**224.8 s** inclusive / **202.7 s** self — expected drop of ~160–200 s in Phase 3b via `DataObjectHandle` + `OverlayPayloadProvider` split)
   - `src/TransformsV2/core/TransformPipeline.cpp` (**49.8 s** baseline; Phase 4c)
2. **Library target rebuilds:** Clean object rebuild totals for `DataManager` (81 TUs, **712.5 s** baseline), `TransformsV2` (68 TUs, **796.9 s** baseline), and `Commands` (37 TUs, **406.9 s** baseline).
3. **Calibrated Expectations:** Across the full build, this `DataObjectHandle` + Phase 1 dispatch + `OverlayPayloadProvider` track targets **~600–850 CPU-s** in compile-time savings plus cleaner API semantics. It complements — rather than replaces — the orthogonal `reflect-cpp` / `nlohmann::json` (~2,200–2,600 s) and `RaggedTimeSeries` (335 s) tracks in [build_time_optimization_roadmap.qmd](../build_time_optimization_roadmap.qmd).

---

## 5. Step-by-Step Execution Plan

Every phase leaves the repository cleanly buildable, `clang-format`/`clang-tidy`/`arch-reviewer` clean, and green under `ctest`.

### Phase 1 — High-ROI Compile-Time Strike: Eliminate the 9×9 `std::visit` & Out-of-Line `ParamExecutor` in `TransformsV2`
- **Goal:** Collapse the 81-pair binary dispatch explosion in `src/TransformsV2/core/DataManagerIntegration.cpp` to sparse registration-time type-erased dispatch and out-of-line `IParamExecutor::executeBatchErased()` (Build-Time Roadmap Steps 4.1b & 2.1), immediately capturing the biggest `TransformsV2` compile-time reductions.
- **Recommended Companion Prerequisite (`[STANDALONE-PREREQ]`):** Execute [build_time_optimization_roadmap.qmd](../build_time_optimization_roadmap.qmd) **Step 4.1a** (splitting `src/TransformsV2/core/RegisteredTransforms.cpp`, currently **162.4 s** #1 slowest TU, into 6–8 per-domain registration files) **before or alongside** Phase 1 so the new registration-time binary runners do not pile onto the slowest single-core tail TU.
- **Changes:**
  1. Baseline `my-clang-timetrace` numbers are recorded in Section 6 (add `my-clang-release` local wall-clock baseline if desired).
  2. Out-of-line `IParamExecutor::executeBatchErased()` from `src/TransformsV2/detail/ParamExecutor.hpp:113–156` into new `src/TransformsV2/detail/ParamExecutor.cpp` (Build-Time Roadmap Step 2.1 — eliminates **108.2 CPU-s** of nested `BatchVariant × ElementVariant` `std::visit` across 94 TUs).
  3. Add `IBinaryContainerExecutor` / `TypedBinaryContainerExecutor` and `IBinaryElementSink` / `BinaryElementRunnerFn` in `src/TransformsV2/detail/ContainerExecutor.hpp`, and wire `registerBinaryContainerTransform` in `src/TransformsV2/core/ElementRegistryRegistration.hpp` to register binary container executor factories (mirroring unary `registerContainerTransform`).
  4. Add `ElementRegistry::executeBinaryContainerTransformDynamic(...)` and `getBinaryElementRunner(...)` in `src/TransformsV2/core/ElementRegistry.{hpp,cpp}`.
  5. Register a `BinaryElementRunnerFn` inside `ElementRegistry::registerBinaryTransform<In1, In2, Out, Params>` over `ContainersForElement<In1> × ContainersForElement<In2>` (1 container for `Line2D` / `Point2D<float>` / `Mask2D` / `ClockTicks`; both `AnalogTimeSeries` and `RaggedAnalogTimeSeries` for `float` so future `float` binary transforms accept either container). Each runner extracts `Params` once and calls `func(e1, e2, params)` directly inside `FlatZipView` — **2 `FlatZipView` instantiations today instead of 49**, with **zero per-row `std::any` boxing or extra callback indirection**.
  6. Factor `executeBinaryElementPipelineCore(...)` out of `<Container1, Container2>` in `src/TransformsV2/core/DataManagerIntegration.cpp` using `IBinaryElementSink` so `PipelineOutputBuilder` instantiates **4 times total instead of 196 times**.
  7. Delete `tryExecuteWithOutput`, `tryExecuteBinaryContainerTransform`, `tryExecuteBinaryContainerTransformAny`, the 4 concrete binary algorithm header `#include`s, and the 9×9 nested `std::visit` (`DataManagerIntegration.cpp:1049–1338`). Keep `validateLineClipImageSizes` as an explicit non-templated check before running `ClipLineAtReference` / `ExtendLineAtReference`.
- **Verification & Phase 1 → Phase 2 Decision Gate:** Re-measure `DataManagerIntegration.cpp` and `ParamExecutor.hpp` compile times on `my-clang-timetrace` and run all `TransformsV2` and `Entity` oracle tests via `ctest` (verifying `--whole-archive` static registration in test binaries). Review measured compile-time numbers before deciding whether to proceed through Phases 2–5 (full `DataTypeVariant` replacement across 213 files) or stop after Phase 1.

### Phase 2 — Introduce `DataObjectHandle`, `ContainerOps`, `DataObjectDispatch`, & `DataObjectHandleBridge` *(Additive Only)*
- **Goal:** Land the new Tier-2 handle and ops infrastructure with zero edits to existing call sites.
- **Changes:**
  1. Create `src/DataManager/DataObjectHandle.hpp`, `src/DataManager/ContainerOps.{hpp,cpp}`, `src/DataManager/DataObjectDispatch.hpp`, and temporary `src/DataManager/DataObjectHandleBridge.{hpp,cpp}`.
  2. Register new files in `src/DataManager/CMakeLists.txt`.
  3. In `ContainerOps.cpp`, assert `static_assert(DataObjectTypeTag<T>::value == T::DataTraits::dm_data_type)` for all 9 containers and implement zero-allocation aliasing `asObserverShared`.
  4. Add `tests/DataManager/test_data_object_handle.cpp` verifying `sizeof == 24`, empty/null/type-mismatch non-throwing semantics, forward-declared `get<T>()`/`getPtr<T>()`, all `ContainerOps` entries across all 9 container types, `visitDataObject`, and bridge round-trips.
- **Verification:** Build `DataManager` + `test_data_object_handle`; run unit tests via `ctest`.

### Phase 3 — Switch `DataManager` & `IPayloadProvider` Internals to `DataObjectHandle`

#### Phase 3a — `DataManager` Storage & Lifecycle Ops (Eliminates 16 `std::visit`s)
- **Changes:**
  1. Change `DataManager::_data_by_id` to `std::unordered_map<EntityId, DataObjectHandle>` in `src/DataManager/DataManager.hpp`.
  2. Add `DataObjectHandle`-native overloads (`getDataObject`, `writeData`, `reviseDataInPlace`, `setData`, non-templated `getContainerIds(DM_DataType)` & `getKeys(DM_DataType)`), keeping `getDataVariant()` and `DataTypeVariant` overloads as thin 1-line forwarding shims via `DataObjectHandleBridge.hpp`.
  3. Update `DataManager::getData<T>(EntityId)` to `it->second.get<T>()` (no `<variant>` helpers).
  4. Replace all **16 `std::visit` calls** in `src/DataManager/DataManager.cpp` with `ContainerOps`, `handle.type()`, `!handle`, `handle.rawPtr()` duplicate checks, and a focused `switch (revised_data.type())` for Mode-2 element carry-forward in `_reviseHostedContainerInPlace`.
- **Verification:** Build full workspace; run `DataManager`, `Commands`, `TransformsV2`, and `Entity` oracle tests; measure `DataManager.cpp` compile time.

#### Phase 3b — `IPayloadProvider`, `OverlayPayloadProvider` Extraction, & Direct `getPayload` Callers (Eliminates 9 `std::visit`s + ~180 s Header Parse)
- **Changes:**
  1. Change `IPayloadProvider::getPayload` / `getLatestPayload` (`src/DataManager/IPayloadProvider.{hpp,cpp}`) from `std::optional<DataTypeVariant>` to `DataObjectHandle`.
  2. Extract `OverlayPayloadProvider` out of `src/DataManager/IPayloadProvider.hpp` into new `src/DataManager/OverlayPayloadProvider.{hpp,cpp}` (Build-Time Roadmap Step 2.2), removing `<unordered_map>` from `IPayloadProvider.hpp` (375 non-overlay TUs). Preserve multi-version storage (`_versioned_payloads` keyed by `VersionedEntityId` + `_latest_version_by_id` + `_clocks`) using `DataObjectHandle`, and add `#include "DataManager/OverlayPayloadProvider.hpp"` to its **6 callers** (`CompiledShadowDag.cpp`, `MonteCarloPropagator.cpp`, `DeltaIntervalPropagator.cpp`, `MonteCarloPropagator.test.cpp`, `test_time_entity_groups.cpp`, `IdentitySnapshot.test.cpp`).
  3. Replace all **9 `std::visit` calls** in `src/DataManager/IPayloadProvider.cpp` with explicit subset `switch (payload.type())` blocks (handling only the 5–8 container types each query actually supports).
  4. Update the remaining direct `getPayload` consumers (`DataManager.{hpp,cpp}`, `EntityInvariantChecker.cpp`, `TensorColumnBuilders.{hpp,cpp}`, `MetamorphicLineageVerifier.cpp`, `RegistryCommandFuzzer.cpp`, `test_tensor_design_builder.cpp`).
- **Verification:** Build and run `IPayloadProvider`, `Diagnostics`, `Entity`, `TensorDesign`, and `TransformsV2` tests; record Post-Phase 3 compile times for `DataManager.cpp`, `IPayloadProvider.cpp`, and `IPayloadProvider.hpp` across 381 TUs on `my-clang-timetrace`.

### Phase 4 — Migrate Downstream Callers in Dependency-Safe Sub-Phases

#### Phase 4a — `DataManager/utils/`, `Commands`, `PythonBridge`, & `WhiskerToolbox` (~42 files)
- **Changes:**
  1. `src/DataManager/utils/`: migrate `DataManagerMerge.{hpp,cpp,.test.cpp}`, `DataManagerTemporalSubset.{hpp,cpp,.test.cpp}`, `DataManagerExtension.{h,cpp}`, `TableViewBuilder.cpp`, `TimeIndexExtractor.hpp`, `DerivedPropertyCache.test.cpp` to `DataObjectHandle` (using `visitDataObject` where all 9 types apply and direct `switch` elsewhere).
  2. `src/Commands/` (20 files): migrate `Validation.{hpp,cpp}`, `LoadData.{hpp,cpp}` (`LoadedDataVariant → DataObjectHandle`), `SaveData.cpp` (`handle.rawPtr()`, deleting its `std::visit`), `CloneData.{hpp,cpp}`, `CreateData.{hpp,cpp}`, `DeleteData.{hpp,cpp}`, `SetTimeFrame.cpp`, `SetImageSize.cpp` (4-type `switch`), `CopyByTimeRange.cpp`, `MoveByTimeRange.cpp`, `CopyByEntityIds.cpp`, `MoveByEntityIds.cpp`, `DeleteByEntityIds.cpp` (5-type `switch`es), `CommandProvenanceHelpers.{hpp,cpp}` (`containerOps(h)->element_or_row_count`), `LoadConfigBuilder.{cpp,.test.cpp}`.
  3. `src/python_bindings/`: migrate `bind_datamanager.cpp` (using `getDataObject` + `visitDataObject`) and `PythonBridge.hpp`.
  4. `src/WhiskerToolbox/` (14 files): add `BaseDataView::setDataObjectFromHandle(DataObjectHandle const &, ...)` in `BaseDataView.hpp`; migrate `DataInspectorPropertiesWidget.cpp`, `DataInspectorViewWidget.cpp`, `DataTransform_Widget.{hpp,cpp}`, 7 param widgets under `DataTransform_Widget/`, `TransformsV2Properties_Widget.cpp`, and `TimeSeriesDataStore.test.cpp`.
- **Verification:** Build full workspace (including GUI & Python bindings if enabled) and run `Commands`, `DataManager`, `TableView`, and `WhiskerToolbox` tests.

#### Phase 4b — `DataSynthesizer` (26 files) & `TensorDesign` (2 files)
- **Changes:**
  1. `src/DataSynthesizer/GeneratorTypes.hpp`: change `GeneratorFunction` return type from `DataTypeVariant` to `DataObjectHandle`.
  2. Update `GeneratorRegistry.{hpp,cpp}`, `Registration.hpp`, `SynthesizeData.cpp`, the 20 generator `.cpp` return annotations (each already returns `std::make_shared<T>(...)` — implicit conversion to `DataObjectHandle`), and `tests/DataSynthesizer/GeneratorRegistry.test.cpp`.
  3. Update `src/TensorDesign/TensorDesignBuilder.cpp` and `tests/TensorDesign/test_tensor_design_builder.cpp`.
- **Verification:** Build and run `DataSynthesizer` and `TensorDesign` tests (`--whole-archive` registration intact).

#### Phase 4c — `TransformsV2` (25 files + 2 test files)
- **Changes:**
  1. Migrate `IContainerExecutor`, `IBinaryContainerExecutor`, `BinaryElementRunnerFn`, `ElementRegistry`, `TransformPipeline.{hpp,cpp}`, `DataManagerIntegration.{hpp,cpp}`, `TensorColumnBuilders.{hpp,cpp}`, `GatherPipelineExecutor.{hpp,cpp}`, `RowGatherGeometry.cpp`, `Commands/RunTransformsV2Pipeline*.cpp`, and `TransformsV2PipelineOutput.{hpp,cpp}` from `DataTypeVariant` to `DataObjectHandle`.
  2. Replace remaining uniform `std::visit` helpers in `DataManagerIntegration.cpp` (`getOutputSampleCount`, `getVariantElementOrRowCount`, `getTimeFrame`, `containerIdentity`) and `TensorColumnBuilders.cpp` (`getTimeFrame`) with direct `ContainerOps` calls or 2-case `switch`es.
  3. Update `ImputeShortGaps.test.cpp`, `IntervalReduction.test.cpp`, `SincInterpolation.test.cpp`, `TensorPCA.test.cpp`, `test_store_output_merge.test.cpp`, and `test_transform_lineage_integration.test.cpp`.
- **Verification:** Build and run all `TransformsV2` tests and `Entity` lineage/fuzz tests; measure `TransformPipeline.cpp` and `DataManagerIntegration.cpp` compile times.

#### Phase 4d — Legacy V1 `src/DataManager/transforms/` (90 files) & Remaining `tests/`
- **Decision Gate Before Starting:** Audit whether any unused legacy V1 transforms superseded by `TransformsV2` can be retired outright instead of mechanically migrated.
- **Changes:**
  1. Update `TransformOperation` in `src/DataManager/transforms/data_transforms.hpp` (`canApply` / `execute` take and return `DataObjectHandle`), `variant_type_check.hpp` (`canApplyToType<T>` → `handle.getPtr<T>() != nullptr`), `TransformRegistry.cpp` (`containerOps(h)->shared_ptr_type_index`), and `TransformPipeline.cpp` (`!output_data`).
  2. Mechanically migrate surviving V1 transform `.cpp` / `.test.cpp` files (`std::get_if<std::shared_ptr<T>>` / `std::holds_alternative` / `std::get` → `handle.getPtr<T>()` / `handle.is<T>()` / `handle.get<T>()`).
  3. Migrate remaining test files (`tests/DataManager/test_data_manager.cpp`, `tests/Entity/oracle_v2/{ContainerDigest.{hpp,cpp}, CowViewIsolationVerifier.test.cpp, IdentitySnapshot.test.cpp, MetamorphicLineageVerifier.{cpp,.test.cpp}, TransformFuzzCoverage.test.cpp}`, `tests/WhiskerToolbox/DataImport_Widget/{ExportLoadConfigDialog,GenericDataImport_Widget}.test.cpp`).
- **Verification:** Build full workspace and run all V1 transform, `DataManager`, `Entity`, and `WhiskerToolbox` tests.

### Phase 5 — Delete `DataTypeVariant`, Drop `<variant>` from `DataManager` Headers, & Final Verification
- **Goal:** Complete the removal of `DataTypeVariant` and verify zero lingering references plus final compile-time wins.
- **Changes:**
  1. Remove `DataTypeVariant` and `#include <variant>` from `src/DataManager/DataManagerTypes.hpp` and `src/DataManager/DataManager.hpp`.
  2. Delete `src/DataManager/DataObjectHandleBridge.{hpp,cpp}` and remove compatibility shims (`getDataVariant`, `DataTypeVariant` overloads on `DataManager`) plus `src/DataManager/CMakeLists.txt` bridge entries.
  3. Clean up stale `Video`/`Images` docstring in `src/DataManager/utils/DataTypeIndexBridge.hpp`.
  4. Update developer docs (`docs/developer/DataManager/data_manager.qmd`, `docs/developer/DataManager/IPayloadProvider.qmd`, `src/TransformsV2/DESIGN.md`, `src/python_bindings/PYTHON_INTEGRATION_ROADMAP.md`).
- **Verification:**
  - `grep -rn "DataTypeVariant\|getDataVariant" src/ tests/ benchmark/` returns **0 code hits**.
  - Record Post-Phase 5 compile-time benchmarks and update the table below.
  - Full `ctest` suite passes with `clang-format`, `run-clang-tidy`, and `arch-reviewer` clean.

---

## 6. Tracking Checklist

### Execution Phases
- [ ] **Prerequisite (Recommended, Build-Time Step 4.1a):** Split `TransformsV2/core/RegisteredTransforms.cpp` (**162.4 s** #1 slowest TU) into 6–8 per-domain registration files so Phase 1's registration-time binary runners do not pile onto the slowest single-core TU
- [ ] **Phase 1:** Out-of-line `IParamExecutor::executeBatchErased()` into `ParamExecutor.cpp` (Build-Time Step 2.1, −108 s) + eliminate 9×9 `std::visit` in `TransformsV2/core/DataManagerIntegration.cpp` (`IBinaryContainerExecutor` + `BinaryElementRunnerFn` + `IBinaryElementSink`, Build-Time Step 4.1b) → **Decision Gate before Phase 2**
- [ ] **Phase 2:** Additive `DataObjectHandle`, `.cpp`-only `ContainerOps`, `DataObjectDispatch` (`std::unreachable()` + `visitDataObjectOr`), temp `DataObjectHandleBridge`, & unit tests
- [ ] **Phase 3a:** Switch `DataManager` internals to `DataObjectHandle` + `ContainerOps` (remove 16 `std::visit`s, keep compatibility shim)
- [ ] **Phase 3b:** Switch `IPayloadProvider` to `DataObjectHandle` (remove 9 `std::visit`s) + extract `OverlayPayloadProvider.{hpp,cpp}` out of `IPayloadProvider.hpp` preserving `_versioned_payloads` / `_latest_version_by_id` (Build-Time Step 2.2, −180 s across 381 TUs)
- [ ] **Phase 4a:** Migrate `DataManager/utils/`, `Commands`, `PythonBridge`, & `WhiskerToolbox` (~42 files)
- [ ] **Phase 4b:** Migrate `DataSynthesizer` (26 files) & `TensorDesign` (2 files)
- [ ] **Phase 4c:** Migrate `TransformsV2` (25 files + 2 test files)
- [ ] **Phase 4d:** Decision gate on legacy V1 transforms + migrate `src/DataManager/transforms/` & remaining `tests/`
- [ ] **Phase 5:** Delete `DataTypeVariant`, `DataObjectHandleBridge`, & `<variant>` from `DataManagerTypes.hpp` / `DataManager.hpp`, update docs, final benchmarks & full `ctest`

### Compile-Time Benchmark Log (`my-clang-timetrace`, `-O3`, `2026-12-27` Baseline)

| Translation Unit / Header / Target | Baseline (`my-clang-timetrace`) | Post-Phase 1 | Post-Phase 3 | Post-Phase 5 | Delta |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `TransformsV2/core/DataManagerIntegration.cpp` | **94.0 s** (26.1 FE / 67.8 BE) | _TBD_ | _TBD_ | _TBD_ | _TBD_ |
| `TransformsV2/core/RegisteredTransforms.cpp` *(Step 4.1a)* | **162.4 s** (68.0 FE / 94.2 BE) | _TBD_ | — | — | _TBD_ |
| `TransformsV2/detail/ParamExecutor.hpp` *(94 TUs)* | **88.8 s** self (+108.2 s visit) | _TBD_ | — | — | _TBD_ |
| `DataManager/DataManager.cpp` | **19.4 s** (9.5 FE / 9.8 BE) | — | _TBD_ | _TBD_ | _TBD_ |
| `DataManager/IPayloadProvider.cpp` | **14.0 s** (9.4 FE / 4.5 BE) | — | _TBD_ | _TBD_ | _TBD_ |
| `DataManager/IPayloadProvider.hpp` *(381 TUs)* | **224.8 s** incl. (202.7 s self) | — | _TBD_ | _TBD_ | _TBD_ |
| `TransformsV2/core/TransformPipeline.cpp` | **49.8 s** (18.7 FE / 30.9 BE) | — | — | _TBD_ | _TBD_ |
| `DataManager` library *(81 traced TUs)* | **712.5 s** (408.8 FE / 299.8 BE) | — | _TBD_ | _TBD_ | _TBD_ |
| `TransformsV2` library *(68 traced TUs)* | **796.9 s** (462.4 FE / 330.9 BE) | _TBD_ | — | _TBD_ | _TBD_ |
| `Commands` library *(37 traced TUs)* | **406.9 s** (254.9 FE / 149.9 BE) | — | — | _TBD_ | _TBD_ |

# `MediaData` — `MediaStorageWrapper` Refactoring Roadmap

> **Scope:** `MediaData`, `EmptyMediaData`, `ImageData`, `VideoData`, `HDF5Data`, `MediaDataFactory`, `tests/mocks/mock_media_data.hpp`, and downstream `IO` / `DataManager` / `Commands` / `WhiskerToolbox` / `PythonBindings` consumers.  
> **Goal:** Replace `MediaData`'s legacy inheritance hierarchy (`ImageData`, `VideoData`, `HDF5Data`, `EmptyMediaData`, `MockMediaData`) with the CRTP + Sean Parent type-erased storage wrapper pattern used by `AnalogTimeSeries` (`AnalogDataStorageWrapper`), `DigitalTimeSeries`, `RaggedTimeSeries`, and `TensorData` (`TensorStorageWrapper`). This turns `MediaData` into a concrete, non-polymorphic facade class, eliminates every `dynamic_cast` on `MediaData`, unifies `ImageData`/`MediaData` across `LoadedDataVariant` and `DataViewObjectVariant`, and prepares cleanly for a subsequent `DataTypeVariant` → `DataObjectHandle` refactor.  
> **Related Code:** `src/DataObjects/Tensors/storage/TensorStorageWrapper.hpp` · `src/DataObjects/AnalogTimeSeries/storage/AnalogDataStorage.hpp` · `src/DataObjects/Media/Media_Data.hpp`

---

## 1. Locked-In Design Decisions

1. **Sean Parent Type Erasure (`MediaStorageWrapper`) + CRTP (`MediaStorageBase<Derived>`), Not `std::variant`:**
   - `VideoMediaStorage` (`ENABLE_FFMPEG`), `ImageSequenceMediaStorage` (`ENABLE_OPENCV`), and `HDF5MediaStorage` (`ENABLE_HDF5`) are conditionally compiled in `src/DataObjects/Media/CMakeLists.txt`.
   - Wrapping concrete CRTP backends behind `MediaStorageWrapper` (`std::shared_ptr<StorageConcept>`) keeps `Media_Data.hpp` completely free of `#ifdef ENABLE_*` guards and optional third-party headers (`ffmpeg_wrapper`, `OpenCV`, `H5Cpp`), matching `TensorStorageWrapper` (`LibTorchTensorStorage`).
2. **Preserve `namespace MediaStorage` Without Collision:**
   - `src/DataObjects/Media/MediaStorage.hpp` already defines `namespace MediaStorage` (`ImageData8`, `ImageData32`, `ImageDataVariant`, `BitDepth`).
   - All new storage infrastructure lives in `src/DataObjects/Media/storage/` with collision-free class names: `MediaStorageBase<Derived>`, `MediaStorageWrapper`, `EmptyMediaStorage`, `InMemoryMediaStorage`, `ImageSequenceMediaStorage`, `VideoMediaStorage`, `HDF5MediaStorage`.
3. **Pure-Result Frame Decoding & Strict `version()` Semantics:**
   - Today, `VideoData::doLoadFrame`, `ImageData::doLoadFrame`, and `HDF5Data::doLoadFrame` mutate the base class via `this->setRawData(...)`, which unintentionally calls `_identity.bumpVersion()` on every lazy frame read — contradicting `Media_Data.hpp`'s documented contract (*"Lazy frame decoding (`LoadFrame` / `getRawData*`) does not advance `version()`"*).
   - Under `MediaStorageWrapper`, backends return a value `std::optional<DecodedMediaFrame>` from `loadFrameImpl(frame_id, format)` and `MediaLoadMetadata` from `loadMediaImpl(path, format)`. `MediaData::LoadFrame()` installs decoded pixels into its cache via a private `_applyDecodedFrame(...)` helper **without** bumping `_identity.edit_version`, while explicit mutations (`LoadMedia`, `setRawData`, `setFormat`, `setBitDepth`, `updateWidth/Height`, processing step edits) continue to bump `version()`.
4. **Promote Subclass-Only Operations onto the Storage Interface:**
   - `findNearestSnapFrame(int frame_id) const` (currently the lone `dynamic_cast<VideoData*>` in `TimeScrollBar_Video.cpp`) defaults to returning `frame_id` in `MediaStorageBase` and is overridden by `VideoMediaStorage`.
   - `clone() const -> MediaStorageWrapper` (currently a 69-line `switch` + `dynamic_cast` in `CloneMediaForInference.cpp`) lives on the storage interface so worker threads obtain an independent decoder/file handle without knowing the concrete backend.
5. **First-Class `InMemoryMediaStorage` Replaces `MockMediaData`:**
   - `InMemoryMediaStorage` is a clean Tier-1 production backend (zero `tests/` vocabulary) supporting multi-frame 8-bit and 32-bit in-memory frames — useful for synthetic/headless media as well as replacing `tests/mocks/mock_media_data.hpp` without subclassing `MediaData`.
6. **Keep `DM_DataType::Video` / `DM_DataType::Images` Compatibility Through Phases 1–4; Gate Unification in Phase 5:**
   - Phases 1–4 preserve `MediaData::getMediaType()` (`Video` / `Images` / `HDF5`), `MediaData::dmDataType()`, JSON `"video"` / `"images"` configs, and Python bindings with zero behavioral breakage.
   - Phase 5 is an explicit decision gate to collapse `DM_DataType::Video` + `DM_DataType::Images` → `DM_DataType::Media` (with JSON aliases preserved) when moving to `DataObjectHandle`.

---

## 2. Architecture Specification (Parnas + LLVM + Google Style)

### 2.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **`MediaData` (`Tier 1` — `src/DataObjects/Media/`):**
  - **Owns:** Concrete `final` `MediaData` facade (frame cache, bit-depth conversion buffers, `ImageProcessor` pipeline, `TimeFrame`, `ContainerIdentity`, `ObserverData`), `MediaStorageBase<Derived>`, `MediaStorageWrapper`, `EmptyMediaStorage`, `InMemoryMediaStorage`, conditional file/decoder backends (`ImageSequenceMediaStorage`, `VideoMediaStorage`, `HDF5MediaStorage`), and `MediaDataFactory`.
  - **Design Secret:** Which decoder, file format, or in-memory representation supplies frames — including optional CMake feature flags (`ENABLE_FFMPEG`, `ENABLE_OPENCV`, `ENABLE_HDF5`), FFmpeg priming/keyframe seeking state, OpenCV image-list iteration, HDF5 array layout, and worker-thread decoder cloning.
  - **Non-Goals / Forbidden Knowledge:** Remains strictly Tier-1 (`Zero Qt`, `Zero DataManager`, `Zero Commands`, `Zero TransformsV2`, `Zero tests/ vocabulary`). Public `Media_Data.hpp` never includes FFmpeg, OpenCV, or HDF5 headers and contains zero `#ifdef ENABLE_*` conditionals.
- **`DataManagerIO` / `DataManager` / `Commands` (`Tier 2`):**
  - **Own:** Storing and loading `std::shared_ptr<MediaData>` uniformly without referencing `ImageData`, `VideoData`, `HDF5Data`, or `EmptyMediaData`.
  - **Non-Goals:** Never `dynamic_cast` a `MediaData` or inspect concrete storage backends.
- **`WhiskerToolbox` GUI & `PythonBindings` (`Tier 3` / `Tier 2`):**
  - **Own:** Calling `MediaData` facade methods (`findNearestSnapFrame`, `cloneForWorker`, `GetFrameID`, `getTotalFrameCount`, `getMediaType`) with zero subclass headers or RTTI downcasts.

### 2.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DataTypeEnum` | `0` | **Phases 1–4:** `None` · **Phase 5 (optional):** add `DM_DataType::Media`, deprecate/remove `Video`/`Images` | `None` | None in Phases 1–4; wide in Phase 5 |
| `MediaData` | `1` | Add `storage/MediaStorageBase.hpp`, `storage/EmptyMediaStorage.hpp`, `storage/InMemoryMediaStorage.hpp`, `storage/MediaStorageWrapper.hpp`, conditional `storage/{ImageSequence,Video,HDF5}MediaStorage.hpp`; `Media_Data.hpp` includes `storage/MediaStorageWrapper.hpp`, removes `EmptyMediaData` & virtual hooks, marks `MediaData final`; delete `{Image,Video,HDF5}_Data.{hpp,cpp}`; `IO/Image_Data_Loader.hpp`, `IO/JSON/Image_Data_JSON.hpp`, `Video_Data_Loader.hpp` return `std::shared_ptr<MediaData>` | `None` in Phases 1–4 (optional `+ DataTypeTraits` in Phase 5 — see `HasDataTraits` guard note below) | `MediaData` + ~57 `.cpp` TUs |
| `DataManagerIO` | `2` | `IO/core/DataLoader.hpp`: replace `std::shared_ptr<ImageData>` with `std::shared_ptr<MediaData>` in `LoadedDataVariant` | `None` | `DataManagerIO` + ~52 `.cpp` TUs |
| `DataManager` | `2` | `DataManager.cpp`: construct `std::make_shared<MediaData>()` instead of `EmptyMediaData` | `None` | `DataManager.cpp` only |
| `Commands` | `2` | `Commands/IO/LoadData.cpp`: remove `ImageData` rejection special-case in `toDataTypeVariant` | `None` | `LoadData.cpp` only |
| `DataViews` / `DataInspector_Widget` | `3` | `IDataView.hpp`: remove `std::shared_ptr<ImageData>` from `DataViewObjectVariant`; `ImageTableModel.{hpp,cpp}` & `ImageDataView.cpp`: accept `MediaData const *`, delete 3 `dynamic_cast<ImageData*>`s | `None` | `DataViews` + `DataInspector_Widget` |
| `DataImport_Widget` | `3` | `DataImportViewWidget.cpp`: handle `std::shared_ptr<MediaData>` in `dmTypeForLoadedVariant` | `None` | Leaf GUI TU |
| `TimeScrollBar` | `3` | `TimeScrollBar_Video.cpp`: call `media->findNearestSnapFrame(...)`, delete `dynamic_cast<VideoData*>` and `Video_Data.hpp` include | `None` | Leaf GUI TU |
| `DeepLearning_Widget` | `3` | `CloneMediaForInference.cpp`: call `source.cloneForWorker()`, delete subclass headers and `switch`/`dynamic_cast` | `None` | Leaf GUI TU |
| `WhiskerToolbox` | `3` | `Main_Window/mainwindow.cpp`: construct image media via `MediaDataFactory` + `setData<MediaData>`, remove `Image_Data.hpp` | `None` | Leaf GUI TU |
| `PythonBindings` | `2` | `bind_media.cpp`: optionally expose default `MediaData()` constructor and `findNearestSnapFrame` | `None` | Leaf TU |
| `tests/*` | `Test` | Retire `tests/mocks/mock_media_data.hpp`; migrate `test_data_manager.cpp`, `test_video_data_manager.cpp`, `IdentitySnapshot.test.cpp`, `DataViews.test.cpp`, `DynamicInputSlotWidget.test.cpp`, `SlotAssembler.test.cpp`, `line_alignment.test.cpp`, `whisker_tracing.test.cpp` | `None` (keep `--whole-archive MediaData` where static factory registration is tested) | Test targets only |

*Layering & memory checks:*
- Strict downward DAG (`Tier 3 -> Tier 2 -> Tier 1 -> Tier 0`); **zero** new CMake dependencies in Phases 1–4.
- Zero `tests/` or `benchmark/` vocabulary under `src/`.
- Per-object memory delta: `0 B` on pixel buffers; `MediaData` drops its 8 B vptr and adds `MediaStorageWrapper` (`16 B` `std::shared_ptr<StorageConcept>`), net `+8 B` per container instance.
- **`HasDataTraits` guard note (for Phase 5):** Adding `MediaData::DataTraits` must **not** trigger `GatherResult<MediaData>::create(...)` in `src/TransformsV2/extension/gatherResult/GatherPipelineExecutor.cpp:229`, which currently gates on `HasDataTraits<T>` without checking `requires { GatherResult<T>::create(...); }`. Tighten that `if constexpr` guard before adding `MediaData::DataTraits`.

---

### 2.3 Literal C++ Header Sketches (Google Style)

```cpp
// NEW: src/DataObjects/Media/storage/MediaStorageBase.hpp
// CRTP base + value-returned load/decode results; zero OpenCV/FFmpeg/HDF5 dependencies.
#pragma once

#include "CoreGeometry/ImageSize.hpp"
#include "Media/MediaStorage.hpp"

#include <optional>
#include <string>

enum class MediaStorageType {
    Empty,
    InMemory,
    Images,
    Video,
    HDF5,
};

enum class MediaDisplayFormat {
    Gray,
    Color,
};

struct MediaLoadMetadata {
    int total_frame_count{0};
    ImageSize image_size{.width = 640, .height = 480};
    MediaStorage::BitDepth bit_depth{MediaStorage::BitDepth::Bit8};
    bool has_dimensions{false};
};

struct DecodedMediaFrame {
    MediaStorage::ImageDataVariant pixels;
    ImageSize image_size{.width = 0, .height = 0}; ///< Zero width/height means keep existing dimensions
    MediaStorage::BitDepth bit_depth{MediaStorage::BitDepth::Bit8};
};

template<typename Derived>
class MediaStorageBase {
public:
    [[nodiscard]] MediaStorageType getStorageType() const noexcept {
        return static_cast<Derived const *>(this)->getStorageTypeImpl();
    }

    [[nodiscard]] int getTotalFrameCount() const noexcept {
        return static_cast<Derived const *>(this)->getTotalFrameCountImpl();
    }

    /// Open/index media at @p path. Non-throwing; returns std::nullopt on failure.
    [[nodiscard]] std::optional<MediaLoadMetadata> loadMedia(
            std::string const & path,
            MediaDisplayFormat format) {
        return static_cast<Derived *>(this)->loadMediaImpl(path, format);
    }

    /// Decode a single frame. Non-throwing; returns std::nullopt if out of bounds or unreadable.
    /// Note: Backends may hold mutable decoder state (not thread-safe; use clone() per worker).
    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrame(
            int frame_id,
            MediaDisplayFormat format) {
        return static_cast<Derived *>(this)->loadFrameImpl(frame_id, format);
    }

    /// Optional format change hook (e.g., VideoDecoder Gray8 vs ARGB). Default is no-op.
    void onDisplayFormatChanged(MediaDisplayFormat format) {
        static_cast<Derived *>(this)->onDisplayFormatChangedImpl(format);
    }

    [[nodiscard]] std::string getFrameID(int frame_id) const {
        return static_cast<Derived const *>(this)->getFrameIDImpl(frame_id);
    }

    [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const {
        return static_cast<Derived const *>(this)->getFrameIndexFromNumberImpl(frame_id);
    }

    /// Keyframe snap hint for video scrubbers; defaults to identity for non-video backends.
    [[nodiscard]] int findNearestSnapFrame(int frame_id) const {
        return static_cast<Derived const *>(this)->findNearestSnapFrameImpl(frame_id);
    }

    // Default implementations for optional hooks (overridden by derived backends as needed):
    void onDisplayFormatChangedImpl(MediaDisplayFormat) {}
    [[nodiscard]] std::string getFrameIDImpl(int) const { return {}; }
    [[nodiscard]] int getFrameIndexFromNumberImpl(int) const { return 0; }
    [[nodiscard]] int findNearestSnapFrameImpl(int frame_id) const { return frame_id; }

protected:
    ~MediaStorageBase() = default;
};
```

```cpp
// NEW: src/DataObjects/Media/storage/MediaStorageWrapper.hpp
// Sean Parent type-erasure wrapper matching TensorStorageWrapper / AnalogDataStorageWrapper.
#pragma once

#include "MediaStorageBase.hpp"

#include <memory>
#include <optional>
#include <string>
#include <type_traits>

#if defined(_WIN32) || defined(_WIN64)
#define MEDIA_STORAGE_RTTI_VISIBLE
#else
#define MEDIA_STORAGE_RTTI_VISIBLE __attribute__((visibility("default")))
#endif

class MediaStorageWrapper {
public:
    /// Default-constructs with EmptyMediaStorage (never null).
    MediaStorageWrapper();

    template<typename StorageImpl>
        requires (!std::same_as<std::remove_cvref_t<StorageImpl>, MediaStorageWrapper>)
    explicit MediaStorageWrapper(StorageImpl impl);

    MediaStorageWrapper(MediaStorageWrapper const &) = default;
    MediaStorageWrapper & operator=(MediaStorageWrapper const &) = default;
    MediaStorageWrapper(MediaStorageWrapper &&) noexcept = default;
    MediaStorageWrapper & operator=(MediaStorageWrapper &&) noexcept = default;
    ~MediaStorageWrapper() = default;

    [[nodiscard]] MediaStorageType getStorageType() const noexcept;
    [[nodiscard]] int getTotalFrameCount() const noexcept;
    [[nodiscard]] std::optional<MediaLoadMetadata> loadMedia(
            std::string const & path,
            MediaDisplayFormat format);
    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrame(
            int frame_id,
            MediaDisplayFormat format);
    void onDisplayFormatChanged(MediaDisplayFormat format);
    [[nodiscard]] std::string getFrameID(int frame_id) const;
    [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const;
    [[nodiscard]] int findNearestSnapFrame(int frame_id) const;

    /// Create an independent storage handle suitable for a worker thread (e.g. fresh VideoDecoder).
    /// Returns std::nullopt if the backend cannot be independently cloned.
    [[nodiscard]] std::optional<MediaStorageWrapper> cloneForWorker(
            std::string const & source_filename,
            MediaDisplayFormat format) const;

    template<typename StorageImpl>
    [[nodiscard]] StorageImpl const * tryGetAs() const noexcept;

    template<typename StorageImpl>
    [[nodiscard]] StorageImpl * tryGetMutableAs() noexcept;

private:
    struct MEDIA_STORAGE_RTTI_VISIBLE StorageConcept {
        virtual ~StorageConcept() = default;
        [[nodiscard]] virtual MediaStorageType getStorageType() const noexcept = 0;
        [[nodiscard]] virtual int getTotalFrameCount() const noexcept = 0;
        [[nodiscard]] virtual std::optional<MediaLoadMetadata> loadMedia(
                std::string const & path, MediaDisplayFormat format) = 0;
        [[nodiscard]] virtual std::optional<DecodedMediaFrame> loadFrame(
                int frame_id, MediaDisplayFormat format) = 0;
        virtual void onDisplayFormatChanged(MediaDisplayFormat format) = 0;
        [[nodiscard]] virtual std::string getFrameID(int frame_id) const = 0;
        [[nodiscard]] virtual int getFrameIndexFromNumber(int frame_id) const = 0;
        [[nodiscard]] virtual int findNearestSnapFrame(int frame_id) const = 0;
        [[nodiscard]] virtual std::optional<MediaStorageWrapper> cloneForWorker(
                std::string const & source_filename, MediaDisplayFormat format) const = 0;
    };

    template<typename StorageImpl>
    struct MEDIA_STORAGE_RTTI_VISIBLE StorageModel final : StorageConcept {
        StorageImpl storage;
        // Delegates to storage.*(); cloneForWorker calls storage.cloneForWorkerImpl(...) if present.
    };

    std::shared_ptr<StorageConcept> _impl;
};
```

```cpp
// NEW: src/DataObjects/Media/storage/EmptyMediaStorage.hpp
// Default no-op backend (replaces EmptyMediaData).
class EmptyMediaStorage : public MediaStorageBase<EmptyMediaStorage> {
public:
    [[nodiscard]] MediaStorageType getStorageTypeImpl() const noexcept { return MediaStorageType::Empty; }
    [[nodiscard]] int getTotalFrameCountImpl() const noexcept { return 0; }
    [[nodiscard]] std::optional<MediaLoadMetadata> loadMediaImpl(std::string const &, MediaDisplayFormat) { return std::nullopt; }
    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(int, MediaDisplayFormat) { return std::nullopt; }
    [[nodiscard]] std::optional<MediaStorageWrapper> cloneForWorkerImpl(std::string const &, MediaDisplayFormat) const;
};

// NEW: src/DataObjects/Media/storage/InMemoryMediaStorage.hpp
// Production multi-frame 8-bit/32-bit in-memory backend (replaces tests/mocks/mock_media_data.hpp).
class InMemoryMediaStorage : public MediaStorageBase<InMemoryMediaStorage> {
public:
    explicit InMemoryMediaStorage(MediaStorage::BitDepth bit_depth = MediaStorage::BitDepth::Bit8) noexcept;

    void addImage8(MediaStorage::ImageData8 image_data, ImageSize image_size);
    void addImage32(MediaStorage::ImageData32 image_data, ImageSize image_size);

    [[nodiscard]] MediaStorageType getStorageTypeImpl() const noexcept { return MediaStorageType::InMemory; }
    [[nodiscard]] int getTotalFrameCountImpl() const noexcept;
    [[nodiscard]] ImageSize imageSize() const noexcept { return _image_size; }
    [[nodiscard]] MediaStorage::BitDepth bitDepth() const noexcept { return _bit_depth; }
    [[nodiscard]] std::optional<MediaLoadMetadata> loadMediaImpl(std::string const &, MediaDisplayFormat) { return std::nullopt; }
    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(int frame_id, MediaDisplayFormat format);
    [[nodiscard]] std::string getFrameIDImpl(int frame_id) const { return std::to_string(frame_id); }
    [[nodiscard]] std::optional<MediaStorageWrapper> cloneForWorkerImpl(std::string const &, MediaDisplayFormat) const;
private:
    MediaStorage::BitDepth _bit_depth;
    ImageSize _image_size{.width = 0, .height = 0};
    std::vector<MediaStorage::ImageData8> _frames_8bit;
    std::vector<MediaStorage::ImageData32> _frames_32bit;
};
```

```cpp
// NEW (conditional on ENABLE_OPENCV / ENABLE_FFMPEG / ENABLE_HDF5):
// - src/DataObjects/Media/storage/ImageSequenceMediaStorage.hpp
//   Owns std::vector<std::filesystem::path> _image_paths; constructible from explicit path list
//   (replacing ImageData::setImagePaths) or indexed lazily in loadMediaImpl().
// - src/DataObjects/Media/storage/VideoMediaStorage.hpp
//   Owns std::unique_ptr<ffmpeg_wrapper::VideoDecoder> _vd, _last_decoded_frame, _decoder_primed;
//   implements findNearestSnapFrameImpl(), onDisplayFormatChangedImpl(), and cloneForWorkerImpl().
// - src/DataObjects/Media/storage/HDF5MediaStorage.hpp
//   Owns std::vector<uint16_t> _data, uint16_t _max_val, ImageSize _dims;
//   implements loadMediaImpl(), loadFrameImpl(), and cloneForWorkerImpl() (shares read-only buffer or reloads).
```

```cpp
// MODIFY: src/DataObjects/Media/Media_Data.hpp (target end-state after Phase 4)
// Concrete non-polymorphic facade; zero virtual methods; EmptyMediaData deleted.
class MediaData final : public ObserverData {
public:
    enum class MediaType { Video, Images, HDF5 };
    using BitDepth = MediaStorage::BitDepth;
    using DataStorage = MediaStorage::ImageDataVariant;
    using DisplayFormat = MediaDisplayFormat;

    MediaData();                                           // defaults to EmptyMediaStorage
    explicit MediaData(MediaStorageWrapper storage);       // syncs metadata from storage
    ~MediaData();

    [[nodiscard]] MediaStorageType getStorageType() const noexcept { return _storage.getStorageType(); }
    [[nodiscard]] MediaType getMediaType() const noexcept; // Empty -> Video; InMemory/Images -> Images; Video -> Video; HDF5 -> HDF5
    [[nodiscard]] DM_DataType dmDataType() const noexcept; // Images -> DM_DataType::Images; else Video (until Phase 5)

    [[nodiscard]] std::string GetFrameID(int frame_id) const { return _storage.getFrameID(frame_id); }
    [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const { return _storage.getFrameIndexFromNumber(frame_id); }
    [[nodiscard]] int findNearestSnapFrame(int frame_id) const { return _storage.findNearestSnapFrame(frame_id); }

    /// Clone with an independent backend handle + matching format, TimeFrame, and ImageProcessor.
    [[nodiscard]] std::shared_ptr<MediaData> cloneForWorker() const;

    // Existing public surface unchanged: LoadMedia, LoadFrame, getRawData{8,32,Variant},
    // getProcessedData{8,32,Variant}, setRawData, setFormat, updateWidth/Height, setBitDepth,
    // ImageProcessor methods, TimeFrame, ContainerIdentity.

private:
    MediaStorageWrapper _storage;
    // _applyDecodedFrame(DecodedMediaFrame const &) updates _rawData / dimensions WITHOUT bumping _identity.edit_version.
};
```

```cpp
// MODIFY: src/IO/core/DataLoader.hpp & src/WhiskerToolbox/DataInspector_Widget/Inspectors/IDataView.hpp
// Replace std::shared_ptr<ImageData> with std::shared_ptr<MediaData> (and deduplicate in DataViewObjectVariant).
using LoadedDataVariant = std::variant<
        std::shared_ptr<LineData>,
        std::shared_ptr<PointData>,
        std::shared_ptr<MaskData>,
        std::shared_ptr<MediaData>,           // was std::shared_ptr<ImageData>
        std::shared_ptr<AnalogTimeSeries>,
        std::shared_ptr<DigitalEventSeries>,
        std::shared_ptr<DigitalIntervalSeries>,
        std::shared_ptr<TensorData>,
        std::shared_ptr<TimeFrame>>;
```

---

### 2.4 Alternatives Considered

| Alternative | Verdict | Rationale |
| :--- | :---: | :--- |
| **`std::variant<Empty, Image, Video, HDF5>` inside `MediaData`** | **Rejected** | `ImageSequence`, `Video`, and `HDF5` are conditionally compiled via `ENABLE_OPENCV` / `ENABLE_FFMPEG` / `ENABLE_HDF5`. A variant would leak `#ifdef ENABLE_*` and optional backend headers into `Media_Data.hpp` (~57 TUs) and prevent open-ended backends (such as `InMemoryMediaStorage`, lazy views, or future Zarr/TIFF backends) without modifying the variant. |
| **Keep `MediaData` as a virtual base class; just add `virtual findNearestSnapFrame()` and `virtual clone()`** | **Rejected** | Leaves `MediaData` as the sole polymorphic Tier-1 container, retains `EmptyMediaData` and `MockMediaData` subclassing, keeps `ImageData` embedded in `LoadedDataVariant` / `DataViewObjectVariant`, and maintains inconsistency with `AnalogTimeSeries` / `DigitalTimeSeries` / `RaggedTimeSeries` / `TensorData`. |
| **External sidecar ops-table in Tier 2 (`DataManager`)** | **Rejected** (for Media backends) | Frame decoding is intrinsic to `MediaData` itself; Tier-1/Tier-2 consumers (`DeepLearning`, `ImageProcessing`, `PythonBindings`, `Media_Widget`) read frames directly from `MediaData` without `DataManager`. *(A Tier-2 ops-table remains ideal for the follow-up `DataTypeVariant` → `DataObjectHandle` refactor.)* |

---

## 3. Step-by-Step Execution Plan

Each phase is designed to compile cleanly and pass `ctest` independently (with `clang-format`, `run-clang-tidy`, and `arch-reviewer` approval before each build).

### Phase 1 — Core Storage Infrastructure & In-Memory Backends *(Additive Only)*
- **Files added:**
  - `src/DataObjects/Media/storage/MediaStorageBase.hpp`
  - `src/DataObjects/Media/storage/EmptyMediaStorage.hpp`
  - `src/DataObjects/Media/storage/InMemoryMediaStorage.hpp` / `.cpp`
  - `src/DataObjects/Media/storage/MediaStorageWrapper.hpp` / `.cpp`
  - `tests/DataObjects/Media/MediaStorageWrapper.test.cpp` (or co-located per `Media` test convention)
- **CMake:** Register new headers/sources in `src/DataObjects/Media/CMakeLists.txt` (unconditional — zero FFmpeg/OpenCV/HDF5 dependencies).
- **Acceptance criteria:**
  - `MediaStorageWrapper` default-constructs to `EmptyMediaStorage`, wraps `InMemoryMediaStorage`, decodes 8-bit & 32-bit frames, supports `tryGetAs<InMemoryMediaStorage>()`, and clones cleanly via `cloneForWorker()`.
  - Zero existing files modified; existing tests unaffected.

### Phase 2 — Migrate Conditional Backends & Wire `MediaData` *(Zero External Breakage)*
- **Files added:**
  - `src/DataObjects/Media/storage/ImageSequenceMediaStorage.hpp` / `.cpp` (`ENABLE_OPENCV`)
  - `src/DataObjects/Media/storage/VideoMediaStorage.hpp` / `.cpp` (`ENABLE_FFMPEG` — preserves I-frame 0 priming logic from `Video_Data.cpp:47-59` and `nearest_iframe` snapping)
  - `src/DataObjects/Media/storage/HDF5MediaStorage.hpp` / `.cpp` (`ENABLE_HDF5`)
- **Files modified:**
  - `src/DataObjects/Media/Media_Data.hpp` / `.cpp`:
    - Add `MediaStorageWrapper _storage` member, `explicit MediaData(MediaStorageWrapper storage)`, `getStorageType()`, `findNearestSnapFrame(int)`, `cloneForWorker()`, and private `_applyDecodedFrame(DecodedMediaFrame const &)` (so `LoadFrame` does **not** spuriously bump `version()`).
    - Make `MediaData::MediaData()` construct an `EmptyMediaStorage`-backed concrete `MediaData` (remove `= 0` from `getMediaType()`).
    - Delegate `LoadMedia`, `LoadFrame`, `GetFrameID`, `getFrameIndexFromNumber`, `setFormat` (forwarding `onDisplayFormatChanged`), and `getMediaType` to `_storage`.
  - Temporarily turn `EmptyMediaData`, `ImageData`, `VideoData`, `HDF5Data` into thin transitional wrappers forwarding to the new storage backends so **all existing callers and tests stay green** during Phase 2.
  - Update `src/DataObjects/Media/CMakeLists.txt` and `*Registration.cpp` to construct `MediaData(MediaStorageWrapper{...})`.
- **Verification:**
  - Unit tests verifying `LoadFrame` / `getRawData8` / `getRawData32` do **not** advance `MediaData::version()`, while `LoadMedia` / `setFormat` / `setRawData` / `addProcessingStep` **do** advance `version()`.
  - Full `ctest` pass on `Media`, `DataManager`, `Entity`, `DeepLearning_Widget`, and `DataInspector_Widget`.

### Phase 3 — Migrate All External Callers & Tests off Legacy Subclasses
Split into three dependency-safe sub-steps (~6–13 files each) so no `dynamic_cast` breaks mid-migration:

#### Phase 3a — Remove All `dynamic_cast`s, `EmptyMediaData`, `MockMediaData`, & Unused Includes (~11 files)
- `src/WhiskerToolbox/TimeScrollBar/TimeScrollBar_Video.cpp` → call `media->findNearestSnapFrame(current_frame)`; drop `dynamic_cast<VideoData*>` and `Video_Data.hpp`.
- `src/WhiskerToolbox/DataInspector_Widget/ImageData/ImageTableModel.{hpp,cpp}` & `ImageDataView.cpp` → take `MediaData const *`; drop all 3 `dynamic_cast<ImageData*>`s and `Image_Data.hpp`.
- `src/WhiskerToolbox/DeepLearning_Widget/Core/CloneMediaForInference.cpp` → delegate to `source.cloneForWorker()`; drop `Image_Data.hpp`, `Video_Data.hpp`, `HDF5_Data.hpp`, `switch`, and `dynamic_cast`.
- `src/DataManager/DataManager.cpp:263` & `tests/Entity/oracle_v2/IdentitySnapshot.test.cpp` → construct `MediaData` instead of `EmptyMediaData`.
- `src/DataManager/transforms/Lines/Line_Alignment/line_alignment.test.cpp` & `src/DataManager/transforms/Media/whisker_tracing.test.cpp` → replace `MockMediaData` with `MediaData(MediaStorageWrapper{InMemoryMediaStorage{...}})`.
- Remove unused `#include "Media/Video_Data.hpp"` in `DeepLearningPropertiesWidget.cpp`, `MediaLine_Widget.cpp`, and `Main_Window/mainwindow.cpp`.

#### Phase 3b — Unify `LoadedDataVariant` & `DataViewObjectVariant` + `MainWindow` (~6 files)
- `src/IO/core/DataLoader.hpp` → replace `std::shared_ptr<ImageData>` with `std::shared_ptr<MediaData>` in `LoadedDataVariant`.
- `src/Commands/IO/LoadData.cpp` → drop `std::is_same_v<T, ImageData>` rejection in `toDataTypeVariant`.
- `src/WhiskerToolbox/DataImport_Widget/DataImportViewWidget.cpp` (& `GenericDataImport_Widget.cpp` if needed) → dispatch `std::shared_ptr<MediaData>` via `ptr->dmDataType()`.
- `src/WhiskerToolbox/DataInspector_Widget/Inspectors/IDataView.hpp` → remove duplicate `std::shared_ptr<ImageData>` from `DataViewObjectVariant`.
- `src/WhiskerToolbox/Main_Window/mainwindow.cpp` (lines 614, 1314, 1448, 1548) → load image directories via `MediaDataFactory` + `setData<MediaData>` (respecting `ENABLE_OPENCV` cleanly).

#### Phase 3c — Switch `Media/IO` Loaders, `*Registration.cpp`, & Remaining Subclass Tests (~13 files)
- `src/DataObjects/Media/IO/Image_Data_Loader.{hpp,cpp}`, `IO/JSON/Image_Data_JSON.{hpp,cpp}`, `Video_Data_Loader.hpp`, and `{Image,Video,HDF5}DataRegistration.cpp` → return concrete `std::shared_ptr<MediaData>` backed by `{ImageSequence,Video,HDF5}MediaStorage`.
- Remaining tests: `tests/DataManager/test_data_manager.cpp`, `tests/DataManager/test_video_data_manager.cpp`, `tests/WhiskerToolbox/DataInspector_Widget/DataViews.test.cpp`, `tests/WhiskerToolbox/DeepLearning_Widget/DynamicInputSlotWidget.test.cpp`, `tests/WhiskerToolbox/DeepLearning_Widget/SlotAssembler.test.cpp`.
- **Verification:** `git grep -E "\b(ImageData|VideoData|HDF5Data|EmptyMediaData|MockMediaData)\b" src/ tests/` returns zero references outside `src/DataObjects/Media/` compatibility headers and JSON `data_class` strings; all `ctest` suites green.

### Phase 4 — Delete Legacy Subclasses, Finalize `MediaData`, & Update Docs
- **Deletions:**
  - Remove `src/DataObjects/Media/Image_Data.{hpp,cpp}`, `Video_Data.{hpp,cpp}`, `HDF5_Data.{hpp,cpp}`, `tests/mocks/mock_media_data.hpp`, and `EmptyMediaData` from `Media_Data.hpp`.
  - Remove all `virtual` methods / protected `doLoadMedia` / `doLoadFrame` hooks from `MediaData`; mark `class MediaData final : public ObserverData`.
  - Update `src/DataObjects/Media/CMakeLists.txt` accordingly.
- **Bindings & Documentation:**
  - Update `src/python_bindings/bind_media.cpp` (remove "abstract" comment; optionally expose default `MediaData()` constructor, `getStorageType()`, and `findNearestSnapFrame()`).
  - Add developer documentation under `docs/developer/DataObjects/Media/` (`MediaStorageWrapper.qmd`) and register it in `docs/_quarto.yml`.
- **Verification:** Clean rebuild (testing both default flags and `-DENABLE_FFMPEG=OFF` / `-DENABLE_HDF5=OFF` if applicable), `clang-tidy` clean, full `ctest` pass.

### Phase 5 — Unify `DM_DataType::Media` & Add `MediaData::DataTraits`
> Split into four dependency-safe sub-phases (`5a`–`5d`) so `DM_DataType`, JSON config loading, `TransformsV2`, and `MediaData::DataTraits` stay green at every step.

#### Phase 5a — Decouple `MediaDataFactory` & Pre-flight `GatherPipelineExecutor` (~5 files)
- `src/DataObjects/Media/MediaDataFactory.{hpp,cpp}`: Key the loader registry (`registerMediaLoader`, `loadMediaData`, `isLoaderAvailable`, `getRegisteredLoaderTypes`, `REGISTER_MEDIA_LOADER`) on `MediaData::MediaType` instead of `DM_DataType`, removing `DM_DataType.hpp` from `MediaDataFactory.hpp`.
- `src/DataManager/IO/JsonConfigLoading.cpp`: Dispatch video/image JSON entries via `MediaDataFactory::loadMediaData(MediaData::MediaType::Video / Images, ...)` and migrate `selectMediaForTimeFallback()` (line 439) to query `media->getMediaType() == MediaData::MediaType::Video`.
- `src/TransformsV2/extension/gatherResult/GatherPipelineExecutor.cpp`: Tighten `can_gather` to check `requires { GatherResult<T>::create(ptr, intervals); }` so adding `MediaData::DataTraits` in Phase 5c does not instantiate `GatherResult<MediaData>`.

#### Phase 5b — Add `DM_DataType::Media` *(Additive Tier-0 Enum Extension; ~12 files)*
- `src/DataObjects/DataTypeEnum/include/DataTypeEnum/DM_DataType.hpp`: Add `DM_DataType::Media` while temporarily retaining `Video` and `Images`.
- `src/DataManager/DataManagerTypes.cpp`: Map `DM_DataType::Media` ↔ `"media"` and `"MediaData"` in `convert_data_type_to_string`, `stringToDataType`, and `parseDataTypeName`.
- Add `case DM_DataType::Media:` alongside `Video`/`Images` in exhaustive `switch` statements across `DataManager`, `DataInspector_Widget`, `DataViewer_Widget`, `PythonBindings`, and Entity/stochastic tests so `-Wswitch` stays clean.

#### Phase 5c — Flip `MediaData` to `DM_DataType::Media`, Add `MediaData::DataTraits`, & Migrate Runtime Callers (~16 files)
- Link `DataTypeTraits` (`PUBLIC`) in `src/DataObjects/Media/CMakeLists.txt`, add `MediaData::DataTraits` (`dm_data_type = DM_DataType::Media`), and switch `MediaData::dmDataType()` to return `DM_DataType::Media`.
- Delete all 3 `if constexpr (std::is_same_v<DataT, MediaData>)` special-cases in `src/DataManager/DataManager.cpp` (lines 189, 859, 1151); update `LoadData.cpp`, `JsonPipelineValidator.cpp`, and `JsonConfigLoading.cpp` (preserving backward-compatible `"data_type": "video"` / `"images"` alongside `"media"`).
- Migrate Tier-3 Qt consumers (`DataImportViewWidget`, `ImageDataView`, `ImageInspector`, `DataSourceComboHelper`, `DynamicInputSlotWidget`, `MediaPropertiesWidget`, `Media_Widget`, `CommandRowWidget`, `Feature_Tree_Model`) and tests (`MediaStorageWrapper.test.cpp`, `test_data_manager.cpp`, `test_video_data_manager.cpp`, `DataViews.test.cpp`, `ScratchPipelineSynthesizer.cpp`) to `DM_DataType::Media`.

#### Phase 5d — Delete `DM_DataType::Video` & `DM_DataType::Images` (~10 files)
- Remove `Video` and `Images` from `DM_DataType.hpp`; map `"media"`, `"video"`, and `"images"` → `DM_DataType::Media` in `DataManagerTypes.cpp::stringToDataType()` for JSON config compatibility; remove `Video`/`Images` from `convert_data_type_to_string()`, remaining switches, and `bind_datamanager.cpp`.
- Update `docs/developer/DataObjects/Media/MediaStorageWrapper.qmd` and verify `git grep -E "DM_DataType::(Video|Images)" src/ tests/` returns zero hits.

### Phase 6 — Migrate Media Loading into `LoaderRegistry` & Retire `MediaDataFactory`
> Aligns `MediaData` IO with all other `DataObject` types (`TensorData`, `MaskData`, `AnalogTimeSeries`, etc.) by moving format-specific loading into Tier-2 `src/IO/formats/` plugins, unlocking `AutoParamWidget` import UI, undoable `commands::LoadData`, and dry-run config validation while making Tier-1 `MediaData` JSON-free and removing `--whole-archive MediaData`.

- **Format plugins (`src/IO/`):**
  - Link `WhiskerToolbox::MediaData` in `src/IO/CMakeLists.txt`.
  - Add `(format = "image_sequence", DM_DataType::Media)` + `ParameterSchema` (wrapping `ImageLoaderOptions` fields, `is_directory = true`) to `OpenCVFormatLoader`.
  - Add `(format = "hdf5", DM_DataType::Media)` + `ParameterSchema` to `HDF5FormatLoader`.
  - Add `src/IO/formats/FFmpeg/FFmpegFormatLoader.{hpp,cpp}` (`format = "video"`, `DM_DataType::Media`) under `if(ENABLE_FFMPEG)` and register it in `src/IO/core/LoaderRegistration.cpp`.
- **Callers & Commands:**
  - Enable `DM_DataType::Media` in `src/Commands/IO/LoadData.cpp:75` and `src/DataManager/JsonPipeline/JsonPipelineValidator.cpp:459`.
  - Route `src/DataManager/IO/JsonConfigLoading.cpp` and `src/WhiskerToolbox/Main_Window/video_loader.cpp` through `LoaderRegistry` (inferring default `"format"` for legacy `"data_type": "video"` / `"images"` JSON configs that omit `"format"`).
- **Cleanup:**
  - Delete `MediaDataFactory.{hpp,cpp}`, `{Image,Video,HDF5}DataRegistration.cpp`, `IO/Image_Data_Loader.{hpp,cpp}`, `IO/JSON/Image_Data_JSON.{hpp,cpp}`, and `Video_Data_Loader.hpp` from `src/DataObjects/Media/`.
  - Drop `nlohmann_json` from `src/DataObjects/Media/CMakeLists.txt` and remove `--whole-archive MediaData` linker flags from `src/WhiskerToolbox/CMakeLists.txt` and `tests/DataManager/CMakeLists.txt`.
  - *(Optional follow-up)* Move `{Video,ImageSequence,HDF5}MediaStorage` into `src/IO/formats/{FFmpeg,OpenCV,HDF5}/` so Tier-1 `MediaData` carries zero FFmpeg/HDF5 dependencies.

---

## 4. Tracking Checklist

- [x] **Phase 1:** `MediaStorageBase`, `MediaStorageWrapper`, `EmptyMediaStorage`, `InMemoryMediaStorage` + unit tests
- [x] **Phase 2:** `ImageSequenceMediaStorage`, `VideoMediaStorage`, `HDF5MediaStorage` + `MediaData` wired to `MediaStorageWrapper` + `version()` contract tests
- [x] **Phase 3a:** Remove all `dynamic_cast`s, `EmptyMediaData`, `MockMediaData`, and unused includes
- [x] **Phase 3b:** Unify `LoadedDataVariant` & `DataViewObjectVariant` + `MainWindow`
- [x] **Phase 3c:** Switch `Media/IO` loaders, `*Registration.cpp`, and remaining subclass tests
- [x] **Phase 4:** Delete `ImageData`/`VideoData`/`HDF5Data`/`EmptyMediaData`/`MockMediaData`, mark `MediaData final`, update Python bindings & docs
- [x] **Phase 5a:** Decouple `MediaDataFactory` from `DM_DataType` + pre-flight `GatherPipelineExecutor`
- [x] **Phase 5b:** Add `DM_DataType::Media` (additive enum & exhaustive switch coverage)
- [x] **Phase 5c:** Add `MediaData::DataTraits`, flip `MediaData::dmDataType()` to `Media`, and migrate runtime callers & tests
- [ ] **Phase 5d:** Delete `DM_DataType::Video` & `DM_DataType::Images` + update docs
- [ ] **Phase 6:** Migrate Media loading into `LoaderRegistry` (`OpenCV`/`HDF5`/`FFmpeg` format loaders) & retire `MediaDataFactory`

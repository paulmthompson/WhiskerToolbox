This is a Qt6/C++23 project used for neural data analysis and visualization. It provides tools for loading, processing, and visualizing neural datasets, with a focus on usability, scientific rigor, and performance.

Catch2 is used for testing. CMake is used as the build system. Qt6 is used for GUI components. Cross-platform support (Windows, Linux, macOS) and GCC, Clang, and MSVC compilers are supported.

## Building

**IMPORTANT: Always use CMake presets. Never invoke the compiler (`clang++`, `g++`, etc.) or build tool (`ninja`, `make`) directly.**

**Determine the correct CMake preset before building.**
Check `CMakeUserPresets.json` first (prefer user presets such as `my-clang-release` if present), then check `out/build/` to see which environment is configured:
- `out/build/Clang/Release/` → `my-clang-release` (if in `CMakeUserPresets.json`) or `linux-clang-release`
- `out/build/Clang/Debug/` → `linux-clang-debug`
- `out/build/GCC/Release/` → `linux-gcc-release`
- `out/build/GCC/Debug/` → `linux-gcc-debug`

To rebuild after code changes:
```bash
cmake --build --preset linux-clang-release > build_log.txt 2>&1
```

If you need to reconfigure (e.g., after `CMakeLists.txt` changes):
```bash
cmake --preset linux-clang-release > config_log.txt 2>&1
cmake --build --preset linux-clang-release > build_log.txt 2>&1
```

**IMPORTANT — Handling Build Output:**
Compiling and configuring generates many warnings and mountains of text. **Do NOT pollute your context window with standard build output.** Always redirect `stdout` and `stderr` to a log file. If the command exits with `0`, assume it succeeded. If it fails, use `tail` or `grep` to inspect specific errors rather than reading the entire log.

- **Never run `ninja` or `make` directly in the build directory.**
- **Never modify or delete files in `out/build/`.** Doing so can invalidate the CMake cache and trigger a full rebuild.
- **Run `cmake --build` and `cmake --preset` directly with `BypassSandbox: true`:** Because external toolchains (`vcpkg`, `/opt/Qt`) reside outside the workspace, running `cmake --build` inside the filesystem sandbox makes external `build.ninja` inputs appear missing (`ENOENT`), triggering a failed `RERUN_CMAKE` that dirties `CMakeCache.txt` and forces an expensive reconfigure on retry. Keep `clang-format`, `run-clang-tidy`, static checks, and `ctest` sandboxed (`BypassSandbox: false`).
- **Pre-Build Architecture & Header Gate (`arch-gate`):** Whenever `src/**/*.hpp` headers or `CMakeLists.txt` files have uncommitted changes, `cmake --build` runs `tools/static_analysis/check_architecture_layers.py` and requires a fresh-context `arch-reviewer` subagent stamp auditing 4-tier boundaries, coupling/DI seams, and Doxygen contracts before compilation starts.

## Running Tests

**IMPORTANT: Always use `ctest` with the active preset. Never run test binaries directly, and redirect output to a log file.**

Run all tests or filter with `-R`:
```bash
ctest --preset linux-clang-release --output-on-failure > test_log.txt 2>&1
ctest --preset linux-clang-release --output-on-failure -R "test name pattern" > test_log.txt 2>&1
```

### Finding Test Names
**Never guess test names blindly. Always list tests with `ctest -N` and `grep` first:**
```bash
ctest --preset linux-clang-release -N | grep -i "keyword"
```
1. **Catch2 tests** (most tests): Each `TEST_CASE` string is its own `ctest` entry.
2. **Fuzz tests** (`tests/fuzz/`): GoogleTest discovery (`TestSuite.TestName`).
3. **Bundled tests**: When `ENABLE_DETAILED_TEST_DISCOVERY` is `OFF`, binaries register as `test_<Target>_all`.

### Test `CMakeLists.txt` & Static Registration Note
Tests under `tests/` mirror `src/`. Both `TransformsV2` and `DataSynthesizer` use static RAII registration in anonymous namespaces—any test binary linking either library **must** link it with `--whole-archive` (or platform equivalent `-force_load` / `/WHOLEARCHIVE`) or registered transforms/generators will be stripped by the linker.

---

## Architectural Guardrails & Core C++ Conventions

### Three Mandatory Architectural Stop-Rules
1. **Test / Production Firewall:** Headers and sources under `src/` must **never** define types, enums, struct fields, or flags whose sole consumer is under `tests/` or `benchmark/` (e.g., no fuzzing hints or test-contract structs on production descriptors). Use external sidecar tables in `tests/` or generic observer/interceptor interfaces.
2. **Frozen Tier-0 Surface Trigger:** Before adding any new file, `enum`, struct member, or CMake dependency to a **Tier-0** library (see below) to serve an upper-tier feature, **pause and check** whether the capability belongs in an upper-tier sidecar registry ("typeclass" table), a caller-injected policy, a self-describing `FieldTypes.hpp` wrapper, or an open extension bag (`FieldAnnotations`).
3. **Upward-Vocabulary & Clean-Deletion Rule:** A library's public headers must be explainable using **only** concepts from that library and its CMake dependencies (never name upper-tier concepts in lower-tier headers). Deleting a Tier-2/3 feature must not require editing Tier-0/1 headers.

### Everyday C++23 Conventions
- **Error handling:** Do **not** use exceptions in Tier 0–2 library, compute, or data-processing code; return `std::optional<T>`, `std::expected`, or typed result structs, log diagnostics via `spdlog`, and reserve `assert()` for programming errors. Exceptions are acceptable only at Tier-3 Qt UI boundaries.
- **Observer lifetimes:** `ObserverData` is non-thread-safe; consumers must store `CallbackID` handles and unregister them in destructors so captured `this` pointers never dangle.
- **Temporal coordinates:** `TimeFrameIndex` is an internal storage offset valid *only* within its owning `TimeFrame`. Pass `ClockTicks` (or pair with `TimeFrame`) across object boundaries rather than passing naked `TimeFrameIndex` values across clocks.

---

## Project Architecture (4-Tier Library Hierarchy)

*Developer documentation at `docs/developer/` mirrors `src/`. Dependencies must flow strictly downward (`Tier 3 → Tier 2 → Tier 1 → Tier 0`).*

### Tier 0 — Pure Foundations (Frozen Conceptual Surface; Zero Qt, Zero `DataManager`)
*Must NOT contain domain algorithms, statistical/sampling engines, `DataManager` concepts, UI state, or test hooks.*

- **`DataTypeEnum` (`src/DataObjects/DataTypeEnum`)**: Zero-dependency interface library providing `DM_DataType`.
- **`DataTypeTraits` (`src/DataObjects/TypeTraits`)**: Zero-dependency compile-time traits for data objects.
- **`NEURALYZER_GEOMETRY` (`src/CoreGeometry`)**: Lightweight 2D geometry primitives (points, lines, masks, bounding boxes, polygons).
- **`CoreMath` (`src/CoreMath`)**: Lightweight polynomial fitting and math helpers backed by Armadillo.
- **`CoreUtilities` (`src/CoreUtilities`)**: Shared string, hex-color, JSON, metaprogramming, and `reflect-cpp`/`nlohmann_json` utilities.
- **`ObserverData` (`src/Observer`)**: Lightweight, non-thread-safe `std::function` observer pattern (`CallbackID`).
- **`TimeFrame` (`src/TimeFrame`)**: Temporal coordinate system mapping storage `TimeFrameIndex` offsets to physical `ClockTicks`.
- **`SpatialIndex` (`src/SpatialIndex`)**: Quadtree, RTree, and KdTree spatial query structures.
- **`ParameterSchema` (`src/ParameterSchema`)**: Compile-time `reflect-cpp` parameter schema extraction (`ParameterFieldDescriptor`, `ParameterSchema`, open `FieldAnnotations`, and self-describing strong domain `FieldTypes.hpp`). Depends only on `reflectcpp` and STL.

### Tier 1 — Core Identity & Data Objects (Zero Qt, Zero `DataManager`)
- **`Entity` (`src/Entity`)**: Session `EntityRegistry` arena (`EntityId`, `ContainerIdentity`, `LazyEntityIdIndex`), `EntityGroupManager`, and lineage types. Depends on `TimeFrame`, `ObserverData`, `DataTypeEnum`.
- **`RaggedTimeSeries` & `SpatialRaggedTimeSeries` (`src/DataObjects/RaggedTimeSeries`)**: Header-only variable-length-per-frame SoA time series (`Owning`, `View`, `Lazy`, CoW `RaggedStorageWrapper`, open `RaggedElementTraits`); `SpatialRaggedTimeSeries` adds `ImageSize` canvas metadata for spatial derived containers (`PointData`, `LineData`, `MaskData`).
- **`AnalogTimeSeries` (`src/DataObjects/AnalogTimeSeries`)**: Continuous/sampled analog series with owning, view, and memory-mapped storage backends.
- **`DigitalTimeSeries` (`src/DataObjects/DigitalTimeSeries`)**: `DigitalEventSeries` and `DigitalIntervalSeries` (`Disjoint`/`Overlapping`) with owning, view, and lazy storage.
- **`LineData` (`src/DataObjects/Lines`)**, **`PointData` (`src/DataObjects/Points`)**, **`MaskData` (`src/DataObjects/Masks`)**: Spatial ragged container libraries and geometric/mask utilities.
- **`MediaData` (`src/DataObjects/Media`)**: Image, video (`ffmpeg_wrapper`), and HDF5 media frame containers.
- **`TensorData` (`src/DataObjects/Tensors`)**: Multi-dimensional named-axis tensors (`RowDescriptor`, Armadillo, lazy-column, and optional LibTorch backends).
- **`ImageProcessing` (`src/ImageProcessing`)**: OpenCV image-processing wrappers for core geometry/media types (no `reflectcpp` dependency).

### Tier 2 — Headless Orchestration, IO, Compute, & Analysis (Zero Qt)
- **`DataManagerIO` (`src/IO`)**: Plugin-style format loader/saver registry (CSV, Binary, Numpy, plus optional HDF5, CapnProto, OpenCV, FFmpeg, Spike2).
- **`Commands` (`src/Commands`)**: Serializable, undoable `ICommand` architecture, `CommandRegistry`, variable substitution, and sequence execution.
- **`DataManager` (`src/DataManager`)**: Central `EntityId`-indexed container/clock workspace orchestrator, counterfactual `Replay/OverlayPayloadProvider`, table views, and workspace lifecycle management.
- **`GatherResult` (`src/GatherResult`)**: Trial-aligned sub-view gathering and reduction interface library.
- **`TransformsV2` (`src/TransformsV2`)**: Static-registered element and container transformation pipeline engine (`ElementRegistry`, `ContainerRegistry`, `TypeChainResolver`).
- **`TensorDesign` (`src/TensorDesign`)**: JSON-driven lazy-column `TensorData` assembly (`TensorDesignBuilder`) and tensor↔analog view bridges.
- **`DataSynthesizer` (`src/DataSynthesizer`)**: Static-registered synthetic data generation (`GeneratorRegistry`).
- **`DiagnosticsContracts` & `Diagnostics` (`src/Diagnostics`)**: Lightweight `PropagatedUncertainty` contract library (`DiagnosticsContracts`, forward-declaring `TensorData`) plus pre-analytical quality-control, shadow-DAG replay (`CompiledShadowDag`), propagated uncertainty strategies/consumers (`UncertaintyConsumers`), `SobolSequence`, `ParameterPerturbation`, and `TransformSensitivityRegistry` sitting above `ParameterSchema`.
- **`MediaProcessingPipeline` (`src/MediaProcessingPipeline`)**: `ProcessingStepRegistry` bridging `ImageProcessing` option structs with `ParameterSchema`.
- **`TriageSession` (`src/TriageSession`)**: Mark/Commit/Recall frame-range pipeline state machine consuming `Commands`.
- **`CorePlotting` (`src/CorePlotting`)**: Graphics-API-agnostic plot scene layout, axis mapping, and `SpatialIndex` hit detection.
- **`PlotDataExport` (`src/PlotDataExport`)**: Header-only CSV exporters for raster, PSTH histogram, and heatmap plot data.
- **`MLCore` (`src/MLCore`)**: Supervised/unsupervised ML and dimensionality reduction (MLPack backend) over `TensorData`.
- **`DeepLearning` (`src/DeepLearning`)**: LibTorch (TorchScript / AOTInductor) model execution returning `TensorData`.
- **`PythonBridge` (`src/python_bindings`)**: `pybind11` bindings and embedded Python interpreter.

### Tier 3 — Qt6 Infrastructure, Visualization, & GUI Application
- **`EditorState` (`src/WhiskerToolbox/EditorState`)**: Serializable widget state (`reflect-cpp`), dirty tracking, `SelectionContext`, and zone docking.
- **`KeymapSystem` (`src/WhiskerToolbox/KeymapSystem`)**: Context-aware keyboard shortcut registry (`EditorFocused > AlwaysRouted > Global`) and `KeyActionAdapter`.
- **`AutoParamWidget` (`src/WhiskerToolbox/AutoParamWidget`)**: Schema-driven Qt form widget consuming `ParameterSchema` (`Qt6::Widgets` + `ParameterSchema` only).
- **`ColormapControls` (`src/WhiskerToolbox/Plots/Common/ColormapControls`)** & **`MultiLaneVerticalAxisWidget` (`src/WhiskerToolbox/Plots/Common/MultiLaneVerticalAxisWidget`)**: Composable Qt plot UI controls.
- **`DataViews` (`src/WhiskerToolbox/DataInspector_Widget`)**: Shared 9-type tabular/view inspection widgets supporting both `DataManager`-hosted and detached preview objects.
- **`ImportPreview_Core` / `ImportPreview_HDF5` / `ImportPreview_Registration` (`src/WhiskerToolbox/ImportPreview`)**: Modular container-discovery preview panels for `DataImport_Widget`.
- **`PlottingOpenGL` (`src/PlottingOpenGL`)**: Qt OpenGL shaders and renderers for `CorePlotting` scenes.
- **`LayoutTesting` (`src/WhiskerToolbox/LayoutTesting`)**: Debug-only Qt widget layout constraint violation detector for Catch2 tests.
- **`WhiskerToolbox` (`src/WhiskerToolbox`)**: Main Qt6 Advanced Docking GUI application (`MainWindow`, `DataManager_Widget`, `Media_Widget`, `DataViewer_Widget`, `DataTransform_Widget`, `DataImport_Widget`, `DataExport_Widget`, `DataSynthesizer_Widget`, `GroupManagementWidget`, `TableDesignerWidget`).

---

## Specific Task Workflows & On-Demand Skills

Specialized workflows live in version-controlled workspace skills under `.agents/skills/` (loaded automatically on demand):
- **Design docs, roadmaps, & `/plan`:** Read `.agents/skills/architecture-design-doc/SKILL.md` (enforces Parnas module secrets, LLVM CMake delta tables, and Google literal C++ header sketches instead of prose field lists).
- **Code reviews & audits:** Read `.agents/skills/code-review/SKILL.md` (7-point rubric covering layering, `@pre`/`@post`, lifetimes, thread safety, error handling, and temporal types).
- **Benchmarking, profiling, & deep static analysis:** Read `.agents/skills/benchmarking-and-profiling/SKILL.md` (Google Benchmark, `perf`/Hotspot, Heaptrack, `llvm-mca`, Coz, ClangBuildAnalyzer, IWYU, `cppcheck`, Infer).

### Adding or Planning Data Transformations (`TransformsV2`)
1. **Always Check Existing Transforms First:** Before proposing or writing any new transformation or range reduction, query the existing catalog via:
   ```bash
   python3 tools/static_analysis/list_transforms.py --include-headers
   python3 tools/static_analysis/list_transforms.py -q "interval"
   python3 tools/static_analysis/list_transforms.py --input Line2D --output float
   ```
   Reuse or compose existing element transforms, container transforms, and `RangeReduction`s whenever possible instead of inventing overlapping transforms.
2. **Single-Responsibility Modular Layout:** Every transformation must do **one thing** and live in its own dedicated module (`src/TransformsV2/algorithms/<TransformName>/<TransformName>.{hpp,cpp,test.cpp}`) with minimal forward-declared `.hpp` includes. Never bundle multiple distinct transforms into a shared "kitchen-sink" header or `.cpp` file.
3. **One Transformation + Unit Test = One Commit / Sub-Step:** If a roadmap phase or feature step requires multiple new transformations, decompose it into ordered sub-steps—one modular transformation (with its own `.test.cpp` unit test file) per commit—and complete/verify them one at a time rather than batching multiple transformations into a single large diff.

### Adding a New Feature
1. **Doxygen Headers:** Every new C++ file (`.hpp`/`.cpp`) must start with an `@file` and `@brief` Doxygen comment. For non-trivial `.hpp` headers, follow `@brief` with a concise plain-language paragraph (2–4 sentences) explaining the mental model—what question or invariant the file owns and why its representation/tradeoff is shaped that way—plus a short `@note` boundary line stating what it intentionally does *not* own. Explain headers strictly using concepts from that library and its downward CMake dependencies (never name upper-tier consumers; cross-tier feature walkthroughs belong in `docs/developer/*.qmd`), and write timeless contracts—never include ephemeral roadmap, phase, step, cohort, wave, or refactor-history labels (e.g., `"Phase S3"`, `"Step 3.3"`, `"Track B"`, `"moved from X in Phase 2"`) in Doxygen, inline comments, `static_assert` messages, `CMakeLists.txt`, or `TEST_CASE` names; git history and roadmaps own milestones.
2. **Auto-Formatting:** Run `clang-format -i` **only** on the C++ files you created or modified (never format the entire repo).
3. **Linting (`clang-tidy`):** **Do not skip this step.** Run `clang-tidy` on every touched C++ file:
   ```bash
   run-clang-tidy -fix -p out/build/Clang/Release path/to/file1.cpp path/to/file2.cpp > tidy_log.txt 2>&1
   grep -c "error:\|warning:" tidy_log.txt || echo "Clean"
   ```
   Inspect failures with `grep -E "error:|warning:" tidy_log.txt`. If auto-fixes were applied, re-run the build to confirm nothing broke.
4. **Developer Documentation:** Create or update the matching `docs/developer/Path/To/File.qmd` entry and register any new `.qmd` files in `docs/_quarto.yml`.
5. **User Documentation:** For user-facing features, add at least a stub article under `docs/user_guide/` and register it in `docs/_quarto.yml`.

### Adding a New Static Library
1. Update `CMakeLists.txt` respecting the downward Tier `3 → 2 → 1 → 0` dependency DAG.
2. Add a 1–2 sentence entry under the appropriate tier in **Project Architecture** in this `AGENTS.md` file.

---

## Git Hygiene

**IMPORTANT: Never use catch-all staging commands like `git add .`, `git add -A`, or `git add *`.**
- **Stage files explicitly by path:** `git add path/to/specific/file.cpp`
- **Verify with `git status` before committing.**
- **Never stage temporary logs or build artifacts:** Do not commit `build_log.txt`, `test_log.txt`, `config_log.txt`, `tidy_log.txt`, or anything inside `out/build/`.

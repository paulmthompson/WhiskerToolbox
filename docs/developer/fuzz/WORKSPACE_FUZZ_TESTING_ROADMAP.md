# Workspace & Editor State Fuzz Testing Roadmap

## 0. Implementation Status

| Phase | Status | Completed | Notes |
|-------|--------|-----------|-------|
| **Phase 1:** StateData round-trips | ✅ **Done** | 2025-02-23 | 17/17 tests passing; 9 widget types covered |
| **Phase 2:** EditorState objects | ✅ **Done** | 2025-07-16 | 21/21 tests passing; 9 widget types covered |
| **Phase 3:** Registry serialization | ✅ **Done** | 2026-02-24 | 30/30 tests passing; 3 mock types, selection context, multi-instance |
| **Phase 3a:** Fix bugs found by fuzzing | ✅ **Done** | 2026-02-24 | 2 bugs fixed: SelectionContext multi-select loss, TimeScrollBarState signal inconsistency |
| **Phase 4:** Zone placement | ✅ **Done** | 2026-02-24 | 12/12 tests passing; FuzzDockingHarness, 4 fuzz + 8 deterministic, ADS offscreen |
| **Phase 5:** Workspace file parsing | ✅ **Done** | 2026-02-24 | 27/27 tests passing; raw garbage, structured corruption, round-trip, idempotency |
| **Phase 6:** Real widget adoption | 🟡 In progress | 2026-02-24 | Media level: 42/42 tests passing; 6 real widget types (TestWidget, DataInspector, DataImport, DataTransform, DataViewer, MediaWidget), 13 fuzz + 29 deterministic |

---

## 1. Problem Statement

The workspace save/restore system composes three independently complex subsystems — `EditorRegistry` (27 editor types), `ZoneManager` (4 zones with ADS docking), and `WorkspaceManager` (serialization envelope) — into a pipeline with combinatorial state space:

1. **Which widgets are open** — any subset of 27 editor types, some allowing duplicates
2. **Where they are placed** — 4 zones (Left, Center, Right, Bottom), tabbed or split
3. **What state each holds** — per-widget `EditorStateData` with arbitrary field values
4. **ADS dock state** — the physical splitter/tab arrangement (base64 blob)

A manual tester can only probe a tiny fraction of this space. Edge case bugs will continue to surface unless we systematically exercise the combinatorial possibilities. The existing Google FuzzTest infrastructure (Clang, ASan, corpus-based) gives us a ready foundation.

---

## 2. What We're Actually Testing

The core invariant under test is the **round-trip property**:

```
configure(random_state) → serialize() → deserialize() → re-serialize() → assert(json₁ == json₂)
```

Broken into layers:

| Layer | Round-trip target | What can go wrong |
|-------|------------------|-------------------|
| **L1: StateData structs** | `rfl::json::write(data)` → `rfl::json::read<T>(json)` → `rfl::json::write(result)` | Unknown fields silently dropped, enum coercion, nested struct failures, optional fields |
| **L2: EditorState objects** | `state->toJson()` → `new_state->fromJson(json)` → `new_state->toJson()` | Instance ID handling, signal emission, default value conflicts |
| **L3: EditorRegistry workspace** | `registry->toJson()` → `registry->fromJson(json)` → `registry->toJson()` | State ordering, type lookup failures, selection context |
| **L4: Full workspace** | `WorkspaceManager::save()` → `WorkspaceManager::read()` → compare | Path resolution, editor/zone coupling, ADS dock state |
| **L5: Widget placement** | Create N widgets in random zones → serialize → teardown → restore → verify | ADS zone pointer invalidation, tab ordering, splitter sizes, dock widget object names |

Each layer builds on the previous. Fuzz testing should proceed bottom-up.

---

## 3. Architecture for Testability

### 3.1 Current Library Boundaries

The project already has the right library decomposition for testing layers L1–L3 without a GUI:

| Library target | Testable without display? | Notes |
|---|---|---|
| `WhiskerToolbox::EditorState` | **Yes** (QCoreApplication only) | States are QObjects but don't need a display |
| `WhiskerToolbox::StateManagement` | **Yes** (QCoreApplication only) | File I/O + serialization |
| Individual widget state libs (e.g., `Media_Widget`) | **Yes** — the *State* classes don't need display | But the libraries **also** contain UI code that links Qt6::Widgets |
| `ZoneManager` | **Needs QApplication + CDockManager** | ADS requires a real `QMainWindow` |

### 3.2 Refactoring Needed: Light Widget State Test Harness

**Problem:** To fuzz L2 (EditorState round-trips), we need to instantiate concrete state classes like `MediaWidgetState` or `EventPlotState`. These live in widget libraries (e.g., `Media_Widget`, `EventPlotWidget`) that also contain the view/properties UI classes. Linking these pulls in all of Qt6::Widgets + OpenGL + JKQTPlotter, etc.

**Solution: No refactoring required for L1–L3.** The existing test pattern (see `test_editor_state_integration`) already links widget libraries into headless test executables with `QCoreApplication`. The widget *State* and *Registration* code doesn't instantiate any UI — it only creates `EditorState` subclasses. The factories that create views/properties are lambdas stored in `EditorTypeInfo` but never called during state-only testing.

**For L5 (widget placement):** A real `QApplication` and `CDockManager` are needed, but no display server is required — Qt's `QT_QPA_PLATFORM=offscreen` allows headless widget tests. The existing `DockingTests/` manual tests already demonstrate this pattern.

### 3.3 Mock Registration Harness

For fuzz tests, we use a controlled set of lightweight mock editor types registered with `EditorRegistry`, rather than all 27 real types. Implemented in `tests/fuzz/integration/workspace/MockEditorTypes.hpp/.cpp` with 3 mock types (`MockEditorStateA`, `MockEditorStateB`, `MockEditorStateC`) covering single-instance, multi-instance, nested structs, optionals, and lists.

---

## 4. Phased Implementation Plan

### Phase 1 — Pure Data Round-Trip Fuzzing (No Qt) ✅ COMPLETE

**Goal:** Fuzz all `*StateData` structs through `rfl::json::write` → `rfl::json::read<T>` round-trips.

**Completed:** 2025-02-23

**Implementation:** `tests/fuzz/unit/EditorState/fuzz_state_data_roundtrip.cpp` and `fuzz_state_data_from_garbage.cpp`. No Qt dependency — links only `reflectcpp`, `fuzztest`, and `CorePlotting`.

**Refactoring done:** 8 `*StateData` structs were extracted from their parent `*State.hpp` files into separate `*StateData.hpp` headers to allow Qt-free inclusion.

**Test coverage — 17 tests, all passing:**

| Test suite | Tests | What's covered |
|---|---|---|
| `StateDataRoundTrip` (fuzz) | 9 | One round-trip fuzz test per widget type |
| `StateDataRoundTrip` (deterministic) | 1 | Default-constructed round-trip for all 9 types |
| `StateDataCrashResistance` (fuzz) | 3 | Arbitrary strings, random JSON objects, partially valid JSON |
| `StateDataCrashResistance` (deterministic) | 4 | Empty object, null, empty string, array inputs |

**Widget types covered (9):** `TestWidget`, `DataManagerWidget`, `TimeScrollBar`, `DataTransformWidget`, `GroupManagementWidget`, `DataImportWidget`, `DataInspector`, `LinePlot`, `EventPlot`.

**Key lessons:**

- `fuzztest::Arbitrary<std::string>()` generates embedded null bytes that crash `yyjson`. Round-trip tests must use `fuzztest::PrintableAsciiString()`. Crash-resistance tests intentionally continue using `Arbitrary<string>`.
- `yyjson_mut_doc_new` has benign leaks — suppress via `ASAN_OPTIONS=detect_leaks=0`.

---

### Phase 2 — EditorState Object Round-Trip Fuzzing (Qt, Headless) ✅ COMPLETE

**Goal:** Fuzz the full `EditorState::toJson()` / `fromJson()` cycle including instance ID propagation, signal emission, and dirty flag behavior.

**Completed:** 2025-07-16

**Implementation:** `tests/fuzz/unit/EditorState/fuzz_editor_state_roundtrip.cpp` and `fuzz_editor_state_from_json.cpp`. Requires `QCoreApplication` (via `QtTestEnvironment` in `::testing::AddGlobalTestEnvironment`).

**Test coverage — 21 tests, all passing:**

| Test suite | Tests | What's covered |
|---|---|---|
| `EditorStateRoundTrip` (fuzz) | 9 | One round-trip fuzz test per widget type with randomized properties |
| `EditorStateRoundTrip` (deterministic) | 3 | Default-constructed round-trips for all 9 types, signal emission verification, multi-round-trip instance ID stability |
| `EditorStateCrashResistance` (fuzz) | 3 | Arbitrary strings, random JSON objects, partially valid JSON |
| `EditorStateCrashResistance` (deterministic) | 6 | Empty object, null, empty string, array inputs, invalid input returns false, failed fromJson preserves instance ID |

**Widget types covered (9):** `DataManagerWidget`, `TimeScrollBar`, `DataTransformWidget`, `GroupManagementWidget`, `DataImportWidget`, `DataInspector`, `LinePlot`, `EventPlot`, `MediaWidget`. (`TestWidgetState` excluded — no separate CMake library target.)

**Properties verified:** JSON round-trip idempotency (via structural comparison), instance ID and display name preservation, type name fidelity, `stateChanged()` signal emission, crash resistance on malformed input.

**Bugs found and resolved:**

1. **LinePlotState setter crash (fixed):** Calling setters like `setOffset()`, `setWindowSize()`, `setXBounds()`, `setYBounds()` with fuzz-generated values triggered `"basic_string: construction from null is not valid"`. Fixed by using `CorePlotting::safe_range()` in `syncTimeAxisData` and adding `std::isfinite()` guards in `setXBounds`/`setYBounds`. Fuzz tests now exercise all setters.

2. **TimeScrollBarState signal inconsistency (fixed in Phase 3a):** `TimeScrollBarState::fromJson()` called `markClean()` instead of emitting `stateChanged()`, unlike all other EditorState subclasses. Fixed by replacing `markClean()` with `emit stateChanged()`.

**Key lessons:**

- `QSignalSpy` requires `Qt6::Test` as a link dependency.
- `ExpectJsonEqual` helper using nlohmann::json is essential because `rfl::json::write` does not guarantee key ordering.

---

### Phase 3 — EditorRegistry Workspace Serialization Fuzzing (Qt, Headless) ✅ COMPLETE

**Goal:** Fuzz `EditorRegistry::toJson()` / `fromJson()` with random combinations of 1...N registered editors.

**Completed:** 2026-02-24

**Implementation:** `tests/fuzz/integration/workspace/` — `MockEditorTypes.hpp/.cpp`, `fuzz_registry_roundtrip.cpp`, `fuzz_registry_from_json.cpp`. Uses 3 lightweight mock EditorState subclasses with varying field complexity and `allow_multiple` settings.

**Mock types (3):**

| Mock Type | `allow_multiple` | Key Fields |
|---|---|---|
| `MockEditorStateA` | false | `int_field`, `double_field`, `bool_field` |
| `MockEditorStateB` | true | `string_field`, `list_field`, `optional_field`, `optional_int` |
| `MockEditorStateC` | false | `nested` (struct with x/y/label), `nested_list` (vector of nested) |

**Test coverage — 30 tests, all passing:**

| Test suite | Tests | What's covered |
|---|---|---|
| `RegistryRoundTrip` (fuzz) | 4 | Random editor subsets, randomized field values, selection context, multi-instance |
| `RegistryRoundTrip` (deterministic) | 8 | Empty registry, one-of-each type with field verification, fromJson clears existing, unknown type skip, triple round-trip stability, empty selection, workspaceChanged signal, dirty state tracking |
| `RegistryCrashResistance` (fuzz) | 4 | Arbitrary garbage, random JSON objects, corrupted workspace structure, valid types with garbage state_json |
| `RegistryCrashResistance` (deterministic) | 14 | Empty string, null, empty object, array, bare number/string/bool, valid structure with empty states, non-object state entries, missing fields, unknown types, mixed known/unknown, parse failure preservation, deeply nested JSON |

**Bugs found and resolved (fixed in Phase 3a):**

1. **SelectionContext multi-select loss on round-trip:** `EditorRegistry::fromJson()` called `addToSelection()` for all keys, then called `setSelectedData()` for the primary — which unconditionally called `_selected_data.clear()`, discarding all previously-added selections. Fixed by reversing the restore order: `setSelectedData()` first, then `addToSelection()` for remaining keys.

**Key lessons:**

- `EditorRegistry::fromJson()` returns `false` for unparseable JSON but does **not** clear existing states on parse failure — the registry is left untouched, which is correct behavior.
- The `registerMockTypes(registry, count)` overload enables testing partial type registration (unknown types get skipped on restore).

---

### Phase 3a — Fix Bugs Found by Fuzzing ✅ COMPLETE

**Goal:** Resolve the two bugs discovered during Phases 2 and 3 before proceeding to Phase 4.

**Completed:** 2026-02-24

#### Bug 1: TimeScrollBarState signal inconsistency (fixed)

**Problem:** `TimeScrollBarState::fromJson()` called `markClean()` instead of emitting `stateChanged()`, unlike all other `EditorState` subclasses.

**Fix:** Replaced `markClean()` with `emit stateChanged()` in `TimeScrollBarState::fromJson()`. Removed the `TimeScrollBar` skip in the signal emission fuzz test.

#### Bug 2: SelectionContext multi-select loss on round-trip (fixed)

**Problem:** `EditorRegistry::fromJson()` restored selections in the wrong order — `addToSelection()` then `setSelectedData()` — causing `setSelectedData()`'s `_selected_data.clear()` to discard all previously-added selections.

**Fix:** Reversed the restore order in `EditorRegistry::fromJson()`: `setSelectedData(primary)` first, then `addToSelection()` for remaining keys. Updated fuzz tests to verify full multi-select preservation and added multi-select to the triple round-trip stability test.

---

### Phase 4 — Zone Placement Fuzzing (Qt + ADS, Headless Offscreen) ✅ COMPLETE

**Goal:** Fuzz the `EditorCreationController` + `ZoneManager` widget placement and zone configuration round-trip.

**Completed:** 2026-02-24

**Implementation:** `tests/fuzz/integration/workspace/FuzzDockingHarness.hpp/.cpp` and `fuzz_workspace_placement.cpp`. Requires `QApplication` with `QT_QPA_PLATFORM=offscreen`. Links `ZoneManager`, `WhiskerToolbox::StateManagement`, `qt6advanceddocking` (Option B — both as PRIVATE deps).

**Approach:** A reusable `FuzzDockingHarness` class wraps `QMainWindow` + `CDockManager` + `ZoneManager` + `EditorRegistry` + `EditorCreationController` into a self-contained fixture. Mock editor types register `create_view` and `create_properties` lambdas that produce minimal `QWidget` instances — no real UI logic needed.

**Refactoring done:**
1. Extended `registerMockTypes()` with a `bool with_widget_factories` overload in `MockEditorTypes.hpp/.cpp`. When true, `create_view` and `create_properties` return empty `QWidget*` instances. Mock types also set `preferred_zone` (A→Left, B/C→Center) for zone diversity.
2. No library refactoring was needed — Option B (link both `ZoneManager` + `StateManagement`) works cleanly, as proven by the existing `DockingTests/`.

**Test coverage — 12 tests, all passing:**

| Test suite | Tests | What's covered |
|---|---|---|
| `WorkspacePlacementFuzz` (fuzz) | 4 | Random editor subsets with zone ratios, zone override placement, diverse placement actions (float/close-reopen), multi-instance stress |
| `WorkspacePlacementDeterministic` | 8 | Empty workspace, one-of-each type, triple round-trip stability, single-instance rejection, placement verification, zone ratio independence, floating widget round-trip, mixed zone placement |

**Properties verified:** JSON round-trip idempotency (via structural comparison), state count preservation, instance ID / type name / display name preservation, dock widget visibility (verifyAllDocked), zone ratio independence from state serialization, floating/close-reopen resilience.

**Key lessons:**
- ADS `CDockManager::dockWidgetsMap()` returns `QMap<QString, CDockWidget*>`, requiring `QMap` iterator patterns (not `std::map`-style structured bindings).
- `QMainWindow::show()` is needed even in offscreen mode so ADS computes valid geometry for dock areas.
- `EditorCreationController::placeExistingEditor()` enables workspace restore: states are deserialized via `EditorRegistry::fromJson()`, then the controller creates view/property widgets and places them in zones without re-registering the state.

---

### 4.1 Test Fixture: `FuzzDockingHarness`

Located in `tests/fuzz/integration/workspace/FuzzDockingHarness.hpp/.cpp`. Key API:

```cpp
class FuzzDockingHarness {
public:
    FuzzDockingHarness();   // Creates QMainWindow + ADS + ZoneManager
    ~FuzzDockingHarness();
    
    void registerTypes(int count = 3);  // Register mock types with widget factories
    
    PlacedEditor createAndPlace(std::string const & type_id);
    PlacedEditor createAndPlaceInZone(std::string const & type_id, Zone zone);
    
    std::string captureState() const;   // EditorRegistry::toJson()
    bool restoreState(std::string const & json);  // fromJson() + placeExistingEditor()
    
    bool verifyAllDocked() const;       // All open docks have valid dock area
    int openDockWidgetCount() const;
    
    EditorRegistry * registry();
    ZoneManager * zoneManager();
    EditorCreationController * controller();
};
```

### 4.2 Refactoring Applied (Option B)

Linked both `ZoneManager` and `WhiskerToolbox::StateManagement` as PRIVATE deps in the fuzz test CMakeLists. No library extraction or alias changes needed.

### 4.3 Fuzz Tests Implemented

Four fuzz tests covering different widget placement scenarios:

| Fuzz test | What it fuzzes | Domains |
|---|---|---|
| `FuzzWidgetPlacement` | Random type subsets + random zone ratios | type_indices(0-20), left/center/right/bottom ratios |
| `FuzzWidgetPlacementWithZoneOverride` | Explicit zone choice per widget | type_indices + zone_choices (0-3) |
| `FuzzDiversePlacement` | Tab/float/close-reopen actions | type_indices + placement_actions (0-2) |
| `FuzzMultipleInstancesOfSameType` | Many MockTypeB instances | count (0-20) |

### 4.4 Environment

Fuzz tests in this phase require `QT_QPA_PLATFORM=offscreen` to avoid needing a display server. Set in CMake:

```cmake
gtest_discover_tests(fuzz_workspace_placement
    PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;QT_QPA_PLATFORM=offscreen"
)
```

---

### Phase 5 — Full Workspace File Fuzzing ✅ COMPLETE

**Goal:** Fuzz the `WorkspaceManager::readWorkspace()` path with arbitrary/malformed `.wtb` JSON files.

**Completed:** 2026-02-24

**Implementation:** `tests/fuzz/integration/workspace/fuzz_workspace_file.cpp`. Requires `QCoreApplication` (no display needed). Links `WhiskerToolbox::StateManagement` and `WhiskerToolbox::EditorState`. Uses `QTemporaryDir` for isolated file I/O per fuzz iteration.

**Approach:** A `TryReadWorkspace()` helper writes fuzz-generated content to a temp `.wtb` file, calls `WorkspaceManager::readWorkspace()`, and verifies no crash occurs. Tests cover three categories: raw crash resistance (arbitrary bytes, random JSON objects), structured corruption (plausible workspace JSON with randomized fields), and round-trip verification (save → read → verify).

**Test coverage — 27 tests, all passing:**

| Test suite | Tests | What's covered |
|---|---|---|
| `WorkspaceFileCrashResistance` (fuzz) | 6 | Arbitrary garbage, random JSON objects, structured corruption, pipelines/tables, data loads, wrong field types |
| `WorkspaceFileRoundTrip` (fuzz) | 2 | Save/read round-trip with random data loads/pipelines/tables, idempotency (save → read → restore → save → compare) |
| `WorkspaceFileDeterministic` | 19 | Empty file, null, empty object, array, bare number/string/bool, valid minimal workspace, data loads preserved, data loads with missing fields, editor states preserved, dock state preserved, pipelines preserved, table definitions preserved, non-existent file, missing optional fields, deeply nested editor states, extraneous fields ignored, save and read back |

**Fuzz tests implemented:**

| Fuzz test | What it fuzzes | Domains |
|---|---|---|
| `FuzzWorkspaceFromGarbage` | Arbitrary byte sequences | `Arbitrary<string>()` |
| `FuzzWorkspaceFromRandomJsonObject` | Random JSON with printable keys/values | `PrintableAsciiString` |
| `FuzzWorkspaceStructured` | Structured workspace with random version, paths, states, layout, dock state | `PrintableAsciiString` per field |
| `FuzzWorkspaceWithPipelinesAndTables` | Random pipeline/table arrays (mix of valid JSON and garbage) | `PrintableAsciiString` vectors |
| `FuzzWorkspaceDataLoads` | Random loader_type, source_path, relative_path combinations | `PrintableAsciiString` vectors |
| `FuzzWorkspaceWrongTypes` | Valid JSON with wrong types for each expected field (null, int, bool, string, array, object) | `InRange(0, 20)` selectors |
| `FuzzWorkspaceRoundTrip` | Save with random data loads + pipelines + tables, verify read-back | `PrintableAsciiString` vectors |
| `FuzzWorkspaceIdempotency` | Create state with fuzz values → save → read → restore → save → compare | `int`, `Finite<double>`, `bool`, `PrintableAsciiString` |

**Properties verified:** No crashes on arbitrary input, `readWorkspace()` returns `nullopt` for unparseable files, field preservation across round-trips, editor state JSON idempotency, data load / pipeline / table count preservation, graceful handling of missing/extraneous/wrong-type fields.

**Dependencies:** `WhiskerToolbox::StateManagement`, `WhiskerToolbox::EditorState`, `QCoreApplication`.

---

### Phase 6 — Graduated Real Widget Adoption 🟡 IN PROGRESS

**Goal:** Replace mock types with real widget types one at a time, scaling coverage.

**Scope:** Ongoing, ~1 day per widget type

**Current status:** Media level adopted with 6 real widget types. 42/42 tests passing.

**Refactoring done:**
1. **Test_Widget extracted to static library:** Created `src/WhiskerToolbox/Test_Widget/CMakeLists.txt` with `add_library(Test_Widget STATIC ...)` and alias `WhiskerToolbox::Test_Widget`. Removed Test_Widget sources from the WhiskerToolbox executable's `PROJECT_SOURCES` and linked the library instead. This allows fuzz tests to link `TestWidgetState` without pulling in the entire application.
2. **State-only compilation for Core widgets:** DataInspector, DataImport, and DataTransform state `.cpp` files are compiled directly in the fuzz test target rather than linking their full widget static libraries. This avoids transitive UI dependencies (e.g., `Feature_Table_Widget`) that automoc's `mocs_compilation.cpp` would pull in.
3. **State-only compilation for DataViewer:** `DataViewerState.cpp` and `SeriesOptionsRegistry.cpp` compiled directly in the fuzz test target. Required adding `CorePlotting` and `WhiskerToolbox::TensorData` as link dependencies (transitive chain: CorePlotting → TransformsV2 → TensorData).
4. **State-only compilation for MediaWidget:** `MediaWidgetState.cpp` and `DisplayOptionsRegistry.cpp` compiled directly in the fuzz test target. Required adding `Qt6::Gui` as a link dependency (for `QImage` in `MediaWidgetState.hpp`) and adding `${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Media_Widget` as an include directory (for `DisplayOptions/DisplayOptions.hpp` and its relative include `../../DataManager/utils/color.hpp`).

**Implementation:** `tests/fuzz/integration/workspace/WidgetCorpus.hpp/.cpp` and `fuzz_real_widget_roundtrip.cpp`. Uses the `FuzzDockingHarness` from Phase 4 with real state instances. View/properties factories produce minimal `QWidget` instances (not the real UI classes).

**Test coverage — 42 tests, all passing:**

| Test suite | Tests | What's covered |
|---|---|---|
| `RealWidgetFuzz` (fuzz) | 13 | Placement with zone ratios, zone override, TestWidget state values, diverse actions (float/close-reopen), garbage JSON, DataInspector state values, DataImport state values, DataTransform state values, multiple DataInspector instances, DataViewer state values, multiple DataViewer instances, MediaWidget state values, multiple MediaWidget instances |
| `RealWidgetDeterministic` | 29 | Default round-trip (×6 types), field preservation (×6), triple round-trip, signal emission (×6), mixed real+mock types, invalid JSON handling (×6), empty corpus, placement in all zones, all core widgets combined |

**Fuzz tests implemented:**

| Fuzz test | What it fuzzes | Domains |
|---|---|---|
| `FuzzRealWidgetPlacement` | Random real widget subsets with zone ratios | type_indices + zone ratios |
| `FuzzRealWidgetWithZoneOverride` | Explicit zone choice per widget | type_indices + zone_choices (0-3) |
| `FuzzRealWidgetStateValues` | All TestWidgetState fields with random values | bools, doubles, ints, printable strings |
| `FuzzRealWidgetDiversePlacement` | Float/close-reopen actions on real widgets | type_indices + placement_actions (0-2) |
| `FuzzRealWidgetFromGarbageJson` | Arbitrary byte strings into `TestWidgetState::fromJson()` | `Arbitrary<string>()` |
| `FuzzDataInspectorStateValues` | DataInspectorState fields (key, pinned, sections, JSON) | printable strings, bools |
| `FuzzDataImportStateValues` | DataImportWidgetState fields (type, directory, preferences) | printable strings |
| `FuzzDataTransformStateValues` | DataTransformWidgetState fields (input key, operation, output) | printable strings |
| `FuzzMultipleDataInspectors` | Multiple DataInspector instances (allow_multiple stress) | count 0-10 |
| `FuzzDataViewerStateValues` | DataViewerState fields (time window, y bounds, zoom, grid, theme, analog series options) | int64, finite floats, bools, printable strings |
| `FuzzMultipleDataViewers` | Multiple DataViewer instances (allow_multiple stress) | count 0-10 |
| `FuzzMediaWidgetStateValues` | MediaWidgetState fields (media key, viewport, line display options, interaction prefs, tool modes) | printable strings, finite doubles/floats, ints |
| `FuzzMultipleMediaWidgets` | Multiple MediaWidget instances (allow_multiple stress) | count 0-10 |

**Findings:**
1. **Close-reopen removes state from registry:** `closeDockWidget()` triggers the cleanup signal in `EditorCreationController`, which removes the state from the registry. `toggleView(true)` re-opens the dock widget but does not re-register the state. This is consistent behavior (also affects mock types in Phase 4's `FuzzDiversePlacement` test). The Phase 6 test accounts for this by tracking count changes around close operations.
2. **State-only compilation avoids heavy widget deps:** Linking the full `DataTransform_Widget` static library pulled in `Feature_Table_Widget` and other UI-only dependencies via automoc's combined `mocs_compilation.cpp`. The solution is to compile only the `*State.cpp` source files directly in the fuzz test target, avoiding the full widget library link. This pattern works because state classes have minimal dependencies (EditorState + reflectcpp + nlohmann_json).
3. **DataViewerState type_id / getTypeName mismatch (fixed):** `DataViewerState::getTypeName()` returned `"DataViewer"` while the registration used `type_id = "DataViewerWidget"`. Since `EditorRegistry::toJson()` serializes using `getTypeName()` but `fromJson()` looks up types by the registered `type_id`, the DataViewer widget was silently skipped on workspace restore with the message `"EditorRegistry::fromJson: unknown type: DataViewer, skipping"`. Fixed by changing `getTypeName()` to return `"DataViewerWidget"` to match the registration.

**Strategy:**

Maintain a **corpus configuration file** (`tests/fuzz/integration/workspace/WidgetCorpus.hpp`) that defines which real widget types are included in fuzz testing:

```cpp
enum class CorpusLevel {
    Mock,       // Phase 3-4 mock types only
    Minimal,    // TestWidget only (first real widget) ✅
    Core,       // + DataInspector, DataImport, DataTransform ✅
    Visualization, // + DataViewer ✅
    Media,      // + MediaWidget ✅
    // Future levels:
    // Plotting,// + LinePlot, EventPlot, ScatterPlot, Heatmap, PSTH, ACF
    // Full     // All editor types
};

std::vector<EditorCorpusEntry> buildCorpus(
    CorpusLevel level, 
    std::shared_ptr<DataManager> dm);
```

**Adoption order** (by increasing complexity and dependency weight):

| Priority | Widget Types | Dependencies Added | Notes |
|----------|-------------|-------------------|-------|
| 1 | `TestWidget` | Test_Widget (extracted to static lib) | Simplest, good canary ✅ |
| 2 | `DataInspector`, `DataImport`, `DataTransform` | State .cpp compiled directly (no full lib link) | Medium complexity ✅; state-only compilation avoids Feature_Table_Widget and other UI deps |
| 3 | `DataViewer` | State .cpp + SeriesOptionsRegistry.cpp compiled directly; CorePlotting + TensorData linked | Complex state with nested series options maps ✅; found and fixed type_id/getTypeName mismatch bug |
| 4 | `MediaWidget` | State .cpp + DisplayOptionsRegistry.cpp compiled directly; Qt6::Gui linked | Complex state with viewport, display options registry, interaction prefs, text overlays, tool modes ✅; no crashes found |
| 5 | `LinePlot`, `EventPlot`, `ScatterPlot` | Plot widget libs | Nested plot state structs |
| 6 | `PSTH`, `Heatmap`, `ACF`, `Spectrogram` | More plot libs | Feature parity |
| 7 | `3DPlot`, `TemporalProjection`, `OnionSkin` | Final plot libs | Edge cases |
| 8 | `Terminal`, `Python`, `MLCore`, `DeepLearning` | Heavy deps | Last—most external deps |

**For each new type:**
1. Add to the corpus in `widget_corpus.hpp`.
2. Run the existing Phase 1–4 fuzz tests — they automatically pick up new types.
3. Fix any crashes found, then commit the expanded corpus.

---

## 5. ADS-Specific Programmatic Docking

A key question is: *how do we programmatically create complex docking layouts (split, tab, float) without manual drag-and-drop?*

ADS provides a fully programmatic API:

| Operation | ADS API |
|-----------|---------|
| Tab into existing area | `dockManager->addDockWidget(CenterDockWidgetArea, widget, existingArea)` |
| Split horizontally | `dockManager->addDockWidget(RightDockWidgetArea, widget, existingArea)` |
| Split vertically | `dockManager->addDockWidget(BottomDockWidgetArea, widget, existingArea)` |
| Float | `widget->setFloating()` |
| Close | `widget->closeDockWidget()` |
| Tab ordering | `area->setCurrentIndex(i)` |

ZoneManager already wraps these:
- `addToZone(dock, zone)` — tabs into zone
- `addBelowInZone(dock, zone, ratio)` — vertical split within zone

**For fuzzing, extend ZoneManager or the test harness with:**

```cpp
enum class PlacementAction {
    TabIntoZone,        // addToZone() — tab alongside existing widgets
    SplitBelowInZone,   // addBelowInZone() — vertical split
    SplitRightInZone,   // New: addDockWidget(RightDockWidgetArea, ...) 
    Float,              // widget->setFloating()
    CloseAndReopen,     // close then re-add
};
```

The fuzzer chooses a `PlacementAction` per widget, creating diverse layouts:

```cpp
void FuzzDiversePlacement(
    const std::vector<int>& type_indices,
    const std::vector<int>& placement_actions,
    const std::vector<int>& zone_choices) 
{
    FuzzDockingHarness harness;
    // ...
    for (int i = 0; i < n; ++i) {
        auto placed = harness.createAndPlace(type_id);
        
        auto action = static_cast<PlacementAction>(placement_actions[i] % 5);
        switch (action) {
            case PlacementAction::Float:
                placed.view_dock->setFloating();
                break;
            case PlacementAction::SplitBelowInZone:
                // Already placed by createAndPlace, so this is a move
                break;
            // ...
        }
    }
    
    // Serialize → restore → verify
}
```

---

## 6. Verification Strategies

Beyond "no crash," the fuzz tests should verify specific invariants:

### 6.1 JSON Idempotency

```
serialize(state) → json₁
deserialize(json₁) → state'
serialize(state') → json₂
assert json₁ == json₂
```

Implementation: Parse both JSON strings with `nlohmann::json::parse()` and compare the parsed objects (avoids whitespace/key-ordering issues).

### 6.2 State Count Preservation

```
count(registry.allStates()) before save == count(registry.allStates()) after restore
```

### 6.3 Instance ID Stability

```
for each state: state.getInstanceId() is preserved across save/restore
```

### 6.4 Type Fidelity

```
for each state: state.getTypeName() is preserved across save/restore
```

### 6.5 Dock Widget Visibility

```
after restore: every non-floating dock widget is visible and has a valid dockAreaWidget()
```

### 6.6 Zone Membership

```
after restore: each widget is in the same zone it was placed in
```

### 6.7 Selection Context Preservation

```
primary selection, selected entities preserved across save/restore
```

---

## 7. File Structure

```
tests/fuzz/
├── CMakeLists.txt
├── EXAMPLE_TEMPLATE.cpp
├── corpus/
│   ├── unit/
│   │   └── workspace/                     # Seed inputs for state data fuzzing
│   └── integration/
│       └── workspace/                     # Seed inputs for placement fuzzing
├── unit/
│   ├── EditorState/                       # Phases 1 & 2 ✅
│   │   ├── CMakeLists.txt
│   │   ├── fuzz_state_data_roundtrip.cpp  # Phase 1: reflect-cpp round-trips (9 types)
│   │   ├── fuzz_state_data_from_garbage.cpp  # Phase 1: crash resistance
│   │   ├── fuzz_editor_state_roundtrip.cpp   # Phase 2: EditorState round-trips (9 types)
│   │   └── fuzz_editor_state_from_json.cpp   # Phase 2: EditorState crash resistance
│   └── ...
├── integration/
│   ├── workspace/                         # Phases 3 & 4 ✅
│   │   ├── CMakeLists.txt
│   │   ├── MockEditorTypes.hpp            # Phase 3: lightweight mock states (3 types) + Phase 4: widget factories
│   │   ├── MockEditorTypes.cpp
│   │   ├── fuzz_registry_roundtrip.cpp    # Phase 3: registry serialization round-trips
│   │   ├── fuzz_registry_from_json.cpp    # Phase 3: registry crash resistance
│   │   ├── FuzzDockingHarness.hpp         # Phase 4: reusable QMainWindow+ADS+ZoneManager fixture ✅
│   │   ├── FuzzDockingHarness.cpp         # Phase 4 ✅
│   │   ├── fuzz_workspace_placement.cpp   # Phase 4: placement + diverse actions fuzz + deterministic ✅
│   │   ├── WidgetCorpus.hpp               # Phase 6: graduated type inclusion ✅
│   │   ├── WidgetCorpus.cpp               # Phase 6 ✅
│   │   ├── fuzz_real_widget_roundtrip.cpp # Phase 6: real widget placement + state value fuzz ✅
│   │   └── fuzz_workspace_file.cpp        # Phase 5: malformed .wtb parsing + round-trip ✅
│   └── ...
└── ...
```

---

## 8. CMake Integration

### Phase 4 fuzz target (with Qt + ADS):

```cmake
# tests/fuzz/integration/workspace/CMakeLists.txt (Phase 4 portion)

add_executable(fuzz_workspace_placement
    FuzzDockingHarness.cpp
    MockEditorTypes.cpp
    fuzz_workspace_placement.cpp
)

add_fuzz_test_with_instantiations(fuzz_workspace_placement)

target_link_libraries(fuzz_workspace_placement PRIVATE
    gtest
    fuzztest::fuzztest
    fuzztest::fuzztest_gtest_main
    nlohmann_json::nlohmann_json
    reflectcpp::reflectcpp
    WhiskerToolbox::EditorState
    ZoneManager
    WhiskerToolbox::StateManagement
    qt6advanceddocking
    Qt6::Core
    Qt6::Widgets
    Qt6::Test
)

set_target_properties(fuzz_workspace_placement PROPERTIES AUTOMOC ON)

target_compile_options(fuzz_workspace_placement PRIVATE -fsanitize=address)
target_link_options(fuzz_workspace_placement PRIVATE -fsanitize=address)

gtest_discover_tests(fuzz_workspace_placement
    PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;QT_QPA_PLATFORM=offscreen"
)
```

---

## 9. Running Fuzz Tests

### Build

```bash
cmake --preset linux-clang-release \
    -DENABLE_FUZZ_TESTING=ON \
    -DENABLE_ORTOOLS=OFF

cmake --build --preset linux-clang-release
```

### Run all fuzz tests (short mode — CI):

```bash
ctest --preset linux-clang-release \
    --output-on-failure \
    -R "fuzz_"
```

Google FuzzTest in unit test mode runs each fuzz target for a fixed number of iterations (default ~1000) or a time limit. This is suitable for CI.

### Run a specific fuzz target for extended fuzzing (local):

```bash
cd out/build/Clang/Release
QT_QPA_PLATFORM=offscreen ./tests/fuzz/integration/workspace/fuzz_workspace_placement \
    --fuzz=WorkspacePlacementFuzz.FuzzWidgetPlacement \
    --fuzz_for=3600  # Run for 1 hour
```

### With corpus:

```bash
QT_QPA_PLATFORM=offscreen ./bin/fuzz_workspace_placement \
    --fuzz=WorkspaceFuzz.FuzzWidgetPlacement \
    --corpus_dir=tests/fuzz/corpus/integration/workspace
```

---

## 10. Estimated Timeline

| Phase | Duration | Prerequisites | Status | Deliverables |
|-------|----------|---------------|--------|--------------|
| **Phase 1:** StateData round-trips | 2 days | None | ✅ **Done** (2025-02-23) | `fuzz_state_data`: 17 tests, 9 widget types, no Qt |
| **Phase 2:** EditorState objects | 3 days | Phase 1 | ✅ **Done** (2025-07-16) | `fuzz_editor_state`: 21 tests, 9 widget types, signal/ID verification |
| **Phase 3:** Registry serialization | 3 days | Phase 2 | ✅ **Done** (2026-02-24) | `fuzz_registry`: 30 tests, 3 mock types, selection context, multi-instance |
| **Phase 3a:** Fix fuzz-found bugs | 1 day | Phase 3 | ✅ **Done** (2026-02-24) | Fixed SelectionContext multi-select loss + TimeScrollBarState signal inconsistency |
| **Phase 4:** Zone placement | 1 week | Phase 3a | ✅ **Done** (2026-02-24) | `FuzzDockingHarness`, `fuzz_workspace_placement`: 12 tests, QApplication offscreen |
| **Phase 5:** Workspace file parsing | 2 days | Phase 3 | ✅ **Done** (2026-02-24) | `fuzz_workspace_file`: 27 tests, crash resistance + round-trip + idempotency |
| **Phase 6:** Real widget adoption | Ongoing, ~1 day/type | Phase 4 | 🟡 **In progress** (2026-02-24) | `WidgetCorpus` + `fuzz_real_widget_roundtrip`: 42 tests, Media level (6 real widgets), state-only compilation |

**Total for full infrastructure + mock coverage:** ~3 weeks  
**Total for all 27 real widget types:** ~5 weeks

---

## 11. Success Criteria

1. **All 27 `StateData` structs** pass crash-resistance fuzzing with arbitrary JSON input
2. **All `EditorState` objects** produce idempotent JSON round-trips
3. **Registry serialization** preserves state count, instance IDs, and type names for arbitrary widget combinations
4. **Zone placement** with 1–20 mock widgets survives serialize → teardown → restore without crashes, dangling pointers, or invisible widgets
5. **Workspace file loading** handles arbitrary/malformed `.wtb` files without crashes
6. All fuzz tests run in CI with `QT_QPA_PLATFORM=offscreen` and ASan enabled
7. Corpus seeds capture at least one representative layout for each `CorpusLevel`

---

## 12. Risks & Mitigations

| Risk | Impact | Mitigation |
|------|--------|-----------|
| ADS `restoreState()` crashes on manipulated state blobs | High — segfault in third-party code | Wrap in try/catch; fuzz the base64 blob separately to understand ADS crash boundaries; report upstream if needed |
| `QT_QPA_PLATFORM=offscreen` doesn't fully exercise ADS layout | Medium — some ADS code paths skipped | Supplement with manual `DockingTests/` for visual verification; accept that offscreen tests cover serialization but not pixel-level layout |
| reflect-cpp `rfl::json::read` hangs on adversarial input | Low — unlikely but possible | Set a timeout per fuzz iteration (FuzzTest supports `--fuzz_test_timeout`) |
| Linking all 27 widget libraries creates massive fuzz binary | Medium — slow builds | Use `CorpusLevel` to control which libs are linked; separate fuzz targets per level |
| Circular dep StateManagement ↔ ZoneManager causes test link issues | Low — already works in DockingTests | Link both explicitly; consider refactoring to break cycle if it becomes a problem |

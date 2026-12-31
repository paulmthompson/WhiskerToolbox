# Inspector & Viewer Widget Command-Routing Roadmap (`Phases W1–W4`)

> **Status:** Ready to Refine & Execute (`CommandDispatcher`, `ICommandObserver`, reactive `CommandLogWidget`, and `WorkspaceCommandObserver` — documented in [core_types.qmd](core_types.qmd#icommandobserver-commandobserverhub-commandrecorder--commanddispatcher) — are ✅ Complete; `Phases W1–W3` ✅ Complete; `Phase W4` remaining).  
> **Companion Docs:** [Command Core Types & Session Dispatch (`core_types.qmd`)](core_types.qmd) · [GUI Verb Audit (`gui_verb_audit.qmd`)](gui_verb_audit.qmd) · [Identity & Ownership Commands (`identity_commands.qmd`)](identity_commands.qmd) · [Entity & Lineage System v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [Entity Invariant Checker & `ShadowOracle` Harness (`../DataManager/Entity/EntityInvariantChecker.qmd`)](../DataManager/Entity/EntityInvariantChecker.qmd)

---

## 1. Motivation: Why Direct `getData<T>()->mutate(...)` Calls Are a Triple Blind Spot

With registered `ICommand`s emitting `ProvenanceDag` `OpNode`s and `CommandDispatcher` / `ICommandObserver` (`Phases C1–C4`) handling session dispatch, **direct C++ mutations on `DataManager::getData<T>()` pointers inside Tier-3 widgets** remain the primary gap preventing end-to-end undo, reproducible command logs, workspace dirty tracking, and unbroken lineage:

1. **`MutationGuard` Cannot See Dereferenced `shared_ptr` Mutations:** `warnIfOutsideCommand()` fires inside `DataManager::writeData` / `setData` / `deleteData`, so calling `dm->getData<DigitalIntervalSeries>(key)->setEventAtTime(...)` or `src->moveByEntityIds(*dst, ...)` bypasses `MutationGuard` completely without logging a warning.
2. **Bypassed Undo, `CommandRecorder`, `WorkspaceCommandObserver`, & `ProvenanceDag`:** Unrouted widget edits skip `CommandDispatcher` (no `CommandLogWidget` entry, no golden-trace JSON, no undo stack entry, no automatic `WorkspaceManager::markDirty()`) and bump `ContainerIdentity::edit_version` without committing a producer `OpNode` to `EntityRegistry`.
3. **Concrete Bugs & Performance Gaps Uncovered by Static Audit:**
   - **Silent `EntityId` & Group-Membership Destruction on Line Move:** `MediaLine_Widget::_moveLineToTarget` (`MediaLine_Widget.cpp:1448–1451`) manually calls `addAtTime` followed by `clearByEntityId` instead of `MoveByEntityIds`. That tombstones the moved `EntityId`, mints an unrelated ID, and **wipes all `EntityGroupManager` group memberships**.
   - **$O(\Delta T)$ Frame-by-Frame `setEventAtTime(t, false)` Loops:** `OpenGLWidget.cpp:1042–1044` (interval drag-modify in `DataViewer_Widget`) and `DigitalIntervalSeriesInspector.cpp:340–342, 510–512` (`_removeIntervalButton`, `_mergeIntervalsButton`) clear intervals via `for (t = start; t <= end; ++t) series->setEventAtTime(t, false)`, executing $\Delta T$ splices and $\Delta T$ observer notifications on wide intervals instead of one $O(\log N)$ `DeleteByEntityIds` or `ClearIntervalRange` command.
   - **Unrecorded & Non-Undoable Bulk Deletes:** `PointInspector.cpp:651`, `LineInspector.cpp:680`, and `MaskInspector.cpp:630` call `clearByEntityIds(..., NotifyObservers::No)` followed by a manual `notifyObservers()` (and manual `groupManager()->ungroupEntities(...)`) instead of dispatching `DeleteByEntityIds`, bypassing undo, `ProvenanceDag` survivor `OpNode`s, and `CommandLogWidget`.

---

## 2. Complete Static Audit of Direct Widget Mutations (`src/WhiskerToolbox/`)

### 2.1 Category A — 1:1 Drop-In Replacement With Existing Registered Commands (`0` New Commands Needed; `Phases W1–W2`)

Every call site below maps directly to one (or a 2-step `CommandSequenceDescriptor`) of the **already-registered core commands**:

| Widget / Helper File | Lines & Method | Current Direct Mutation | Replacement Registered Command(s) | Bug / Gap Fixed |
| :--- | :--- | :--- | :--- | :--- |
| `DataManager_Widget/DataManager_Widget.cpp` | `L306` `_createNewTimeFrame` | `createUpsampledTimeFrame` + `_data_manager->setTime(...)` | `UpsampleTimeFrame` | Emits `TimeFrameClock` `OpNode` + command log |
| `DataManager_Widget/DataManager_Widget.cpp` | `L324` `_deleteData` | `_data_manager->deleteData(key)` | `DeleteData` *(undoable)* | Enables undo of accidental container deletion |
| `DataInspector_Widget/Inspectors/GroupFilterHelper.hpp` | `L130` `moveEntitiesByIds` | `source_data->moveByEntityIds(*target_data, ...)` | `MoveByEntityIds` *(undoable; switch return type from `size_t` to `bool`/`CommandResult`)* | Undo + `PartitionTransfer` `OpNode` across group moves |
| `DataInspector_Widget/Inspectors/GroupFilterHelper.hpp` | `L180` `copyEntitiesByIds` | `source_data->copyByEntityIds(*target_data, ...)` | `CopyByEntityIds` *(undoable; switch return type from `size_t` to `bool`/`CommandResult`)* | Undo + dual-slot `PiecewiseRunMap` `OpNode` |
| `DataInspector_Widget/PointData/PointInspector.cpp` | `L301, L421` | `point_data->changeImageSize(...)` | `ChangeImageSize` | Recorded coordinate scaling |
| `DataInspector_Widget/PointData/PointInspector.cpp` | `L651` | `point_data->clearByEntityIds(..., NotifyObservers::No)` + `notifyObservers()` | `DeleteByEntityIds` *(undoable)* | Adds undo, survivor `OpNode`, & command log |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L271, L386` | `line_data->changeImageSize(...)` | `ChangeImageSize` | Recorded coordinate scaling |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L543` | `source_line_data->moveByEntityIds(...)` | `MoveByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L582` | `source_line_data->copyByEntityIds(...)` | `CopyByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L680` | `line_data->clearByEntityIds(..., NotifyObservers::No)` + `notifyObservers()` | `DeleteByEntityIds` *(undoable)* | Adds undo, survivor `OpNode`, & command log |
| `DataInspector_Widget/MaskData/MaskInspector.cpp` | `L301, L383` | `mask_data->changeImageSize(...)` | `ChangeImageSize` | Recorded coordinate scaling |
| `DataInspector_Widget/MaskData/MaskInspector.cpp` | `L630` | `mask_data->clearByEntityIds(..., NotifyObservers::No)` + `notifyObservers()` | `DeleteByEntityIds` *(undoable)* | Adds undo, survivor `OpNode`, & command log |
| `DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.cpp` | `L246` `_moveEventsToTarget` | `source_event_data->moveByEntityIds(...)` | `MoveByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.cpp` | `L276` `_copyEventsToTarget` | `source_event_data->copyByEntityIds(...)` | `CopyByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.cpp` | `L304` `_deleteSelectedEvents` | `event_data->deleteByEntityIds(...)` | `DeleteByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L258` `_markContactEnd` | `contactIntervals->addEvent(start, end)` | `AddInterval` | `OpNode` coalescing provenance + command log |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L369, L371` `_flipIntervalButton` | `intervals->setEventAtTime(series_index, ...)` | `FlipEventAtTime` | Unifies button + hotkey through `FlipEventAtTime` |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L393, L395` `_extendInterval` | `intervals->addEvent(...)` per selected interval | `AddInterval` sequence | Recorded interval extension + `OpNode` |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L474` `_copyIntervalsToTarget` | Manual cross-clock `target->addEvent` loop | `CopyByEntityIds` (`convert_clock = true`) | Undo + cross-clock `OpNode` (`-35` LOC) |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L511, L516` `_mergeIntervalsButton` | Frame-by-frame `setEventAtTime(t, false)` + `addEvent` | `DeleteByEntityIds` (using `_data_view->getSelectedEntityIds()`) + `AddInterval` sequence | **Eliminates $O(\Delta T)$ frame loop** |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L582` `_deleteSelectedIntervals` | `interval_data_ptr->removeIntervals(selected_intervals)` | `DeleteByEntityIds` *(undoable; using `_data_view->getSelectedEntityIds()`)* | Undo + survivor `OpNode` + command log |
| `GroupManagementWidget/GroupManager.cpp` | `L495, L501` `deleteEntitiesInGroup` | Per-entity `point_data->clearByEntityId` / `line_data->clearByEntityId` loop (skips `Mask`/`Event`/`Interval`) | `DeleteByEntityIds` *(undoable, by `group_id` per affected container)* | Fixes missing `Mask`/`Event`/`Interval` support + $O(N)$ bulk delete + undo & `OpNode` |
| `DataViewer_Widget/Rendering/OpenGLWidget.cpp` | `L1043, L1054` interval drag/create | Frame-by-frame `setEventAtTime(t, false)` + `addEvent` | `AddInterval` (create) or `DeleteByEntityIds` + `AddInterval` (modify using `*coords.entity_id`) | **Eliminates $O(\Delta T)$ frame loop** on wide interval edits |
| `Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.cpp` | `L1448, L1451` `_moveLineToTarget` | Manual `target->addAtTime` + `source->clearByEntityId` | `MoveByEntityIds` (`convert_clock = true`) | **Fixes `EntityId` tombstoning & group-loss bug** + undo |
| `Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.cpp` | `L1499` `_copyLineToTarget` | Manual `target->addAtTime` | `CopyByEntityIds` (`convert_clock = true`) | Undo + cross-clock `OpNode` |
| `Whisker_Widget/Whisker_Widget.cpp` | `L491` | `getData<LineData>(name)->clearAtTime(current_time)` | `ClearLineDataAtTime` | Emits survivor `OpNode` + command log |

---

### 2.2 Category B — Widget Actions Needing Thin Leaf Commands or Option Extensions (`Phases W3–W4`)

| Widget File(s) | Lines & Action | Current Direct Mutation | Required Command Extension / New Leaf Command |
| :--- | :--- | :--- | :--- |
| `PointInspector.cpp` (`L274,308,392,429`), `LineInspector.cpp` (`L244,278,357,394`), `MaskInspector.cpp` (`L274,308,354,391`) | Metadata-only `setImageSize` (without rescaling coordinates) | `data->setImageSize(...)` | **New `SetImageSize` command** *(always `O(1)` undoable; bumps `ContainerIdentity::version()` on change via `RaggedTimeSeries::setImageSize`, notifies observers, and commits `AffineBijection1To1` `OpNode`)* |
| `DataManager_Widget.cpp` (`L245–280` `_createNewData`), `Grabcut_Widget.cpp` (`L210`), `Whisker_Widget.cpp` (`L189,218,422,599,900`) | Create empty hosted container (+ optional `ImageSize`) | `_data_manager->setData<T>(key, time_key)` + `setImageSize` | **New `CreateData` command** *(undoable; `CreatableDataType` enum + `std::optional<ImageSize>` + `bool overwrite = false`; caller resolves media size)* |
| `DigitalEventSeriesInspector.cpp` (`L202` `_addEventButton`, `L220` `_removeEventButton`) | Single-frame event insert / delete | `events->addEvent(t)` / `events->removeEvent(t)` | **New `SetDigitalEventAtTime` command** *(undoable; `present = true/false`)* |
| `DigitalIntervalSeriesInspector.cpp` (`L341` `_removeIntervalButton`) | 2-click half-open range carve `[_interval_start, current_time)` | `for (i = start; i < end; ++i) setEventAtTime(i, false)` | **New `ClearIntervalRange` command** *(undoable; $O(\log N + K)$ via `deleteByEntityIds` + at most 2 clipped boundary re-inserts; widget converts half-open to inclusive `end_frame = current_time - 1`)* |
| `MediaPoint_Widget.cpp` (`L165,172,199,236`), `MediaLine_Widget.cpp` (`L564,683,764,828,1575`), `Media_Widget/Core/LineDrawOperations.cpp` (`L53`), `MediaMask_Widget.cpp` (`L400–647`), `Grabcut_Widget.cpp` (`L229–234`), `Whisker_Widget.cpp` (`L478,623,713–754`) | Interactive canvas drawing, brush dilation, & vertex dragging | `addAtTime`, `clearAtTime`, `getMutableData` | **`Phase W4` Commit-on-Release Commands** (**never** emit `ICommand` per `mouseMoveEvent`; commit 1 undoable command on `mouseReleaseEvent` / button apply) |
| `ScatterPlotOpenGLWidget.cpp` (`L1225`), `MLCoreWidget.cpp` (`L1213,1451`), `DeepLearning_Widget/Inference/ResultProcessor.cpp` (`L81–176`), `DeepLearning_Widget/Core/SlotAssembler.cpp` (`L788,797,809`), `DataTransform_Widget.cpp` (`L491`), `TransformsV2Properties_Widget.cpp` (`L1336` — already emits `OpNode` via `writeData`, only bypasses `CommandDispatcher`) | Derived tensor / inference / transform writes | `_data_manager->setData(...)`, `dm->writeData(...)`, `addAtTime(...)` | Route container creation/writes via `DataManager::writeData(..., ContainerOrigin::Derived)` inside dedicated domain commands (`Phase W4`). For `MLCore`, split stateful **model training + `PredictionWriter`** (`ICommand` emitting `"MLPrediction"` `OpNode` with `Predicted:prob_{class}` & validation FP/FN metrics) from stateless **frozen `.predict()` forward inference** (`TransformsV2` container transform, matching `TensorPCA`/`TensorICA`; see [Diagnostics Level 4](../architecture/uncertainty_and_diagnostics_roadmap.md#level-4-typed-generative-source-noise-models--mlcore-provenance-bridge--breaking-the-sqrtx-illusion)) |

---

### 2.3 Deferred / Out-of-Scope Call Sites (Intentionally Held Off)

- **`DigitalIntervalSeriesInspector::_moveIntervalsToTarget` (`DigitalIntervalSeriesInspector.cpp:412–441`):**
  - `DigitalIntervalSeries::moveByEntityIds` is **intentionally not implemented** in Tier 1 (`src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.hpp:406–419`), and `MoveByEntityIds` explicitly excludes `DigitalIntervalSeries`.
  - **Why deferred:** When moving intervals into a `Disjoint`-layout target series, any interval that overlaps an existing target interval is merged/coalesced into a newly minted `EntityId`. Preserving the moved interval's `EntityId` and keeping `EntityGroupManager` memberships consistent across coalescing merges has unresolved conflict semantics. Until those merge/identity semantics are decided (e.g., whether UI move should explicitly split into `CopyByEntityIds` + `DeleteByEntityIds` with fresh IDs or define group-transfer rules on merge), `_moveIntervalsToTarget` stays deferred.
- **`MainWindow` / `video_loader.cpp` media container loads (`Main_Window/mainwindow.cpp:606, 1306, 1440, 1540`, `Main_Window/video_loader.cpp:107`):**
  - Direct `_data_manager->setData<ImageData/MediaData>("media", ...)` calls remain out of scope here because `LoadData` does not currently include `MediaData`/`Video`/`Images` in `supported_data_types` (separate media-loader command scope).

---

### 2.4 Explicitly Excluded Call Sites (Unbound Scratch Objects — **Do Not** Route Through Commands)

The following `grep` matches mutate **local, unbound scratch containers** (`!isIdentityBound()`) allocated solely for transient rendering, inference staging, or preview math and must **remain plain C++**:
- `src/WhiskerToolbox/Plots/EventPlotWidget/Core/IntervalEdgeExtraction.hpp:55–57` (`result->addEvent(...)` on temporary edge-extraction buffer)
- `src/WhiskerToolbox/Plots/Common/PlotAlignmentWindowPreparation.hpp:304` (`filtered->addEvent(...)` on local trial-aligned scratch buffer)
- `src/WhiskerToolbox/Media_Widget/Rendering/Media_Window/Media_Window.cpp:1495` (`maskData2.clear()` on local hover/preview scratch mask)
- `src/WhiskerToolbox/DataSynthesizer_Widget/UI/DataSynthesizerView_Widget.cpp:29` (detached preview widget buffer prior to `SynthesizeData` execution)
- `src/WhiskerToolbox/DeepLearning_Widget/Core/CloneMediaForInference.cpp:61` (`clone->setTimeFrame(...)` on local detached inference clone)

---

## 3. Architecture & Header Sketches for `Phases W1–W3`

### 3.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/`):** Owns `SetImageSize`, `CreateData`, `SetDigitalEventAtTime`, and `ClearIntervalRange`, registering them in `register_core_commands.cpp` with `CommandUIHints.hpp` annotators and emitting zero-snapshot `ProvenanceDag` `OpNode`s via `src/Commands/Identity/CommandProvenanceHelpers.hpp` (`commitSingleContainerInPlaceOpNode` + container mutation receipts).
  * **`GroupManagementWidget` (`Tier 3` — `src/WhiskerToolbox/GroupManagementWidget/`):** Owns reactive Qt group-UI synchronization (`GroupManager` querying live non-tombstoned entities from `EntityGroupManager` and refreshing via `EntityRegistry::catalogObservers()` + an `ICommandObserver` registered on `MainWindow`'s `CommandDispatcher`), removing manual `ungroupEntities()` calls from data inspectors.
  * **`WhiskerToolbox` (`Tier 3` — `DataManager_Widget`, `DataInspector_Widget`, `DataViewer_Widget`, `Media_Widget`, `Whisker_Widget`):** Translates UI button clicks and completed mouse-release gestures into `CommandDescriptor` / `ICommand` calls through the session `CommandDispatcher` ([core_types.qmd](core_types.qmd#icommandobserver-commandobserverhub-commandrecorder--commanddispatcher)).
  * **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/CommandFuzzCatalog.cpp`):** Enrolls each new registered `ICommand` in `CommandFuzzCatalog` so `ShadowOracle`'s **100% `CommandRegistry` completeness gate** (`RegistryCommandFuzzer.test.cpp`) automatically fuzzes `execute()`, negative validation, and `undo()`.
* **Non-Goals / Forbidden Knowledge:**
  * `Commands` (`Tier 2`) remains 100% Qt-free and never hardcodes UI conventions such as `"media"` image-size lookup (UI callers resolve any default `ImageSize` before dispatching `CreateData`).
  * Inspector widgets do not manually ungroup entities on delete; `GroupManager` observes command/catalog updates reactively while preserving weak `EntityGroupManager` handles across future undo.
  * Continuous 60 FPS mouse drags (`MediaPoint_Widget` / `MediaLine_Widget` vertex drag) must **not** dispatch commands per mouse-move frame; only the finalized gesture (`mousePress` snapshot $\to$ `mouseRelease` commit) dispatches a single command.

### 3.2 Layering & Build-Graph Delta Table (LLVM)

*(Note: Currently only `DataInspector_Widget` links `Commands` and receives `CommandDispatcher *` from `MainWindow`. Wiring `DataManager_Widget`, `DataViewer_Widget`, `Media_Widget`, `GroupManagementWidget`, and `Whisker_Widget` requires explicit `Commands` links and `CommandDispatcher *` DI plumbing in `W1–W2`.)*

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `RaggedTimeSeries` & `MaskData` | `Tier 1` | **MODIFY (`W3`):** `RaggedTimeSeries.hpp`: `setImageSize()` bumps `_identity.bumpVersion()` when `_image_size != image_size` (preserving no-op invariance); `Mask_Data.hpp`: remove redundant `setImageSize()` shadow so `MaskData` inherits the version-bumping base | `None` | Spatial data objects + consumers (`0 B` memory cost) |
| `Commands` | `Tier 2` | **NEW (`W3`):** `DataObjects/SetImageSize.hpp`, `Identity/CreateData.hpp`, `DataObjects/DigitalTimeSeries/SetDigitalEventAtTime.hpp`, `DataObjects/DigitalTimeSeries/ClearIntervalRange.hpp` (`ChangeImageSize.cpp` also commits `AffineBijection1To1` `OpNode` on version bump) | `None` in `W1–W2`; `+ PUBLIC NEURALYZER_GEOMETRY` in `W3` (for `ImageSize`; strictly `Tier 2 -> Tier 0`) | `Commands` + leaf widget callers (`0` `Commands` header edits in `W1–W2`) |
| `DataInspector_Widget` (`DataViews`) | `Tier 3` | **MODIFY (`W1`):** `Inspectors/GroupFilterHelper.hpp` (accept `commands::CommandDispatcher *`); `.cpp` inspector edits (remove manual `ungroupEntities()` on delete) | `None` (already links `PRIVATE Commands` & receives `CommandDispatcher *`) | `DataInspector_Widget` |
| `GroupManagementWidget` | `Tier 3` | **MODIFY (`W1`):** `GroupManager.hpp` (accept optional `commands::CommandDispatcher *` for `deleteEntitiesInGroup()`; query live non-tombstoned entities); **NEW (`W1`):** `GroupCommandObserver.hpp` (`final : public commands::ICommandObserver`, mirroring `WorkspaceCommandObserver`) | `+ PUBLIC Commands` (strictly `Tier 3 -> Tier 2`) | `GroupManagementWidget` + `MainWindow.cpp` |
| `DataManager_Widget` | `Tier 3` | **MODIFY (`W1`):** `DataManagerWidgetRegistration.hpp` & `DataManager_Widget.hpp` (inject optional `commands::CommandDispatcher *`) | `+ PRIVATE Commands` | `DataManager_Widget` + `MainWindow.cpp` |
| `DataViewer_Widget` | `Tier 3` | **MODIFY (`W2`):** `DataViewerWidgetRegistration.hpp`, `DataViewer_Widget.hpp`, `Rendering/OpenGLWidget.hpp` (inject optional `commands::CommandDispatcher *`) | `+ PRIVATE Commands` | `DataViewer_Widget` + `MainWindow.cpp` |
| `Media_Widget` | `Tier 3` | **MODIFY (`W2`):** `MediaWidgetRegistration.hpp`, `UI/Media_Widget.hpp`, `UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.hpp` (inject optional `commands::CommandDispatcher *`) | `+ PRIVATE Commands` | `Media_Widget` + `MainWindow.cpp` |
| `WhiskerToolbox` (`Whisker_Widget` & `MainWindow`) | `Tier 3` | **MODIFY (`W1–W2`):** `WhiskerWidgetRegistration.hpp` / `Whisker_Widget.hpp` (inject `CommandDispatcher *`); pass `commandDispatcher()` and register `GroupManager`'s observer in `MainWindow` | `None` (`WhiskerToolbox` already links `Commands`) | `MainWindow.cpp` + `Whisker_Widget` |
| `test_entity_state_machine` | `Test` | **MODIFY (`W3`):** `tests/Entity/oracle_v2/CommandFuzzCatalog.cpp` + `src/Commands/Core/CommandInfo.test.cpp` (enroll new `W3` commands) | `None` | Single test binary |

### 3.3 Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY (Phase W3): src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeries.hpp
// Spatial analogue of SetTimeFrame: changing coordinate-space ImageSize bumps version() so
// downstream caches, lazy views, and ProvenanceDag OpNodes observe the revision (no-op if unchanged).
// Also remove the redundant shadow in src/DataObjects/Masks/Mask_Data.hpp:68.
void setImageSize(ImageSize const & image_size) {
    if (_image_size != image_size) {
        _image_size = image_size;
        _identity.bumpVersion();
    }
}
```

```cpp
// NEW (Phase W3): src/Commands/DataObjects/SetImageSize.hpp
// Metadata-only ImageSize assignment (no coordinate rescaling). Always O(1) undoable;
// commits an AffineBijection1To1 + PointwiseCoupling OpNode (mirroring SetTimeFrame) and notifies
// container observers when image_size changes. ChangeImageSize remains strictly geometric rescaling.
#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "Entity/EntityTypes.hpp"

#include <string>

namespace commands {

struct SetImageSizeParams {
    std::string data_key; ///< Key of PointData, LineData, or MaskData in DataManager
    ImageSize image_size; ///< Target positive image dimensions {width, height}
};

class SetImageSize : public ICommand {
public:
    explicit SetImageSize(SetImageSizeParams p);
    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }
    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;
private:
    SetImageSizeParams _params;
    EntityId _container_id{0};
    ImageSize _previous_image_size{};
    bool _executed{false};
};

} // namespace commands
```

```cpp
// NEW (Phase W3): src/Commands/Identity/CreateData.hpp
// Replaces DataManager_Widget::_createNewData, Grabcut_Widget, and Whisker_Widget direct setData<T>().
// Callers resolve any UI default ImageSize (e.g. from "media") before dispatching so recorded JSON is deterministic.
#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <optional>
#include <string>

namespace commands {

/// Narrow enum of creatable empty hosted container types (uncreatable types like Video/Images/Time/Unknown excluded).
enum class CreatableDataType {
    Points,
    Line,
    Mask,
    Analog,
    DigitalEvent,
    DigitalInterval,
    Tensor,
};

struct CreateDataParams {
    std::string data_key;                                   ///< Target DataManager key (fails if occupied unless overwrite == true)
    CreatableDataType data_type = CreatableDataType::Points;///< Strongly-typed container kind (serialized as enum string)
    std::string time_key = "time";                          ///< Hosted TimeFrame clock key
    std::optional<ImageSize> image_size;                    ///< Optional initial ImageSize for Points/Line/Mask (caller-resolved)
    bool overwrite = false;                                 ///< When true, replaces an existing container at data_key (restored on undo)
};

class CreateData : public ICommand {
public:
    explicit CreateData(CreateDataParams p);
    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }
    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;
private:
    CreateDataParams _params;
    EntityId _created_container_id{0};
    std::optional<DataTypeVariant> _previous_variant{};
    EntityId _previous_clock_id{0};
    TimeKey _previous_time_key{""};
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin{};
    std::optional<Neuralyzer::Entity::Lineage::GeneratorRecipeRecord> _previous_generator_recipe{};
    bool _executed{false};
};

} // namespace commands
```

```cpp
// NEW (Phase W3): src/Commands/DataObjects/DigitalTimeSeries/SetDigitalEventAtTime.hpp
// Undoable single-frame DigitalEventSeries insert/remove for DigitalEventSeriesInspector & keymaps.
namespace commands {

struct SetDigitalEventAtTimeParams {
    std::string data_key;
    std::int64_t time = 0; ///< Storage TimeFrameIndex on data_key's TimeFrame (supports ${current_frame})
    bool present = true;   ///< True = addEvent(time); False = removeEvent(time)
};

class SetDigitalEventAtTime : public ICommand {
public:
    explicit SetDigitalEventAtTime(SetDigitalEventAtTimeParams p);
    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;
    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;
private:
    SetDigitalEventAtTimeParams _params;
    EntityId _container_id{0};
    bool _changed{false};
    bool _executed{false};
};

} // namespace commands
```

```cpp
// NEW (Phase W3): src/Commands/DataObjects/DigitalTimeSeries/ClearIntervalRange.hpp
// Replaces O(Delta T) frame-by-frame setEventAtTime(i, false) loops with one O(log N + K) undoable range carve.
// Zero Tier-1 DigitalIntervalSeries changes required: execute() queries the K overlapping intervals,
// calls deleteByEntityIds() once, re-inserts at most 2 clipped boundary remainders
// ([iv.start, start_frame - 1] and [end_frame + 1, iv.end]), and commits one commitIntervalMutationOpNode().
namespace commands {

struct ClearIntervalRangeParams {
    std::string interval_key;
    std::int64_t start_frame = 0; ///< Inclusive start frame in interval_key's TimeFrame
    std::int64_t end_frame = 0;   ///< Inclusive end frame in interval_key's TimeFrame
};

class ClearIntervalRange : public ICommand {
public:
    explicit ClearIntervalRange(ClearIntervalRangeParams p);
    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;
    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;
private:
    ClearIntervalRangeParams _params;
    EntityId _container_id{0};
    std::vector<TimeFrameInterval> _previous_overlapping_intervals;
    bool _executed{false};
};

} // namespace commands
```

### 3.4 Alternatives Considered

* **Selected:**
  * Route discrete UI actions through existing registered commands first (`Phases W1–W2`, `0` new C++ command headers), with `GroupManager` refreshing reactively via `EntityRegistry::catalogObservers()` + a thin `ICommandObserver` (instead of manual `ungroupEntities()` in inspectors).
  * Add 4 clean, always-undoable leaf commands in `Phase W3`: `SetImageSize` (metadata-only `O(1)` undo, keeping `ChangeImageSize` strictly geometric rescaling), `CreateData` (`CreatableDataType` enum + `std::optional<ImageSize>` + caller-resolved media size + `overwrite`), `SetDigitalEventAtTime`, and `ClearIntervalRange`.
  * Keep continuous canvas drags batched to one commit command on `mouseReleaseEvent` (`Phase W4`).
* **Rejected:**
  1. *Adding `bool scale_coordinates` to `ChangeImageSizeParams`:* Makes `original_width`/`original_height` meaningless when `scale_coordinates == false` and forces dynamic `isUndoable()` because `MaskData::changeImageSize` is lossy (requiring a full payload deep copy to undo rescaling). A separate `SetImageSize` is simpler, always `O(1)` undoable, and keeps `CommandInfo::supports_undo` static.
  2. *Stringly-typed `CreateDataParams::data_type`, split `image_width`/`image_height` optionals, and `inherit_media_size`:* Allows invalid type names and half-specified dimensions, and leaks UI-specific `"media"` key lookups into Tier-2 `Commands` (breaking deterministic JSON replay).
  3. *Keeping manual `groupManager()->ungroupEntities(...)` in inspector delete slots:* Scatters group-sync responsibility across widgets, misses non-inspector deletions (hotkeys, `TriageSession`, JSON replay, `DeleteData`), and eagerly destroys group memberships that undo could otherwise preserve.
  4. *Dispatching `SetEventAtTime(t, false)` in a loop inside a `CommandSequenceDescriptor` to clear an interval range:* Spams 10,000+ JSON descriptors into `CommandLogWidget` and `ProvenanceDag` when clearing a wide epoch; `ClearIntervalRange` (or `DeleteByEntityIds` when deleting whole selected intervals) executes in $O(\log N + K)$ with a single `OpNode`.
  5. *Emitting `ICommand`s on every `mouseMoveEvent` during `Media_Widget` point/line vertex dragging:* Floods `CommandRecorder`, undo history, and `ProvenanceDag` at 60–120 Hz; interactive drags should mutate transient preview state (or snapshot at `mousePressEvent`) and commit one command on `mouseReleaseEvent`.

---

## 4. Small, Independently-Committable Phases (`Phases W1–W4`)

* **`Phase W1` — ✅ Complete — `DataManager_Widget`, Reactive `GroupManager`, & Spatial/Event Inspectors (`0` New Commands):**
  * Inject `CommandDispatcher *` into `DataManager_Widget` (`+ PRIVATE Commands`) and route `_deleteData` $\to$ `DeleteData`, `_createNewTimeFrame` $\to$ `UpsampleTimeFrame`.
  * Add `GroupCommandObserver` (`+ PUBLIC Commands` on `GroupManagementWidget`) registered on `MainWindow`'s `CommandDispatcher` alongside `EntityRegistry::catalogObservers()` so `GroupManager` refreshes reactively from live (non-tombstoned) `EntityGroupManager` state; route `GroupManager::deleteEntitiesInGroup()` through `DeleteByEntityIds` (enabling `MaskData`/`DigitalEventSeries`/`DigitalIntervalSeries` group deletion too); remove manual `groupManager()->ungroupEntities(...)` from `PointInspector`, `LineInspector`, and `MaskInspector`.
  * Route `GroupFilterHelper.hpp` (`MoveByEntityIds`, `CopyByEntityIds`), `PointInspector`, `LineInspector`, `MaskInspector` (`DeleteByEntityIds`, rescaling `ChangeImageSize`), and `DigitalEventSeriesInspector` (`MoveByEntityIds`, `CopyByEntityIds`, `DeleteByEntityIds`) through `CommandDispatcher`.
  * **Exit Gate (`W1`):** Deleting/moving/copying/scaling in `DataManager_Widget`, `GroupManager`, and Point/Line/Mask/Event inspectors records into `CommandRecorder`, marks `WorkspaceManager` dirty, emits `ProvenanceDag` `OpNode`s, and keeps `GroupManagementWidget` live counts synchronized without widget-side `ungroupEntities()` calls; all inspector, group-manager, and `Commands` tests pass under ASan.
* **`Phase W2` — ✅ Complete — `DigitalIntervalSeriesInspector`, `DataViewer_Widget` (`OpenGLWidget`), `MediaLine_Widget`, & `Whisker_Widget` Clear (`0` New Commands — Bugfix Priority):**
  * Inject `CommandDispatcher *` into `DataViewer_Widget` (`+ PRIVATE Commands`), `Media_Widget` (`+ PRIVATE Commands`), and `Whisker_Widget`.
  * Route `DigitalIntervalSeriesInspector` (`_markContactEnd` / `_extendInterval` $\to$ `AddInterval`, `_flipIntervalButton` $\to$ `FlipEventAtTime`, `_copyIntervalsToTarget` $\to$ `CopyByEntityIds(convert_clock=true)`, `_mergeIntervalsButton` $\to$ `DeleteByEntityIds` + `AddInterval`, `_deleteSelectedIntervals` $\to$ `DeleteByEntityIds`), `OpenGLWidget.cpp` interval create/modify, `MediaLine_Widget` (`_moveLineToTarget` $\to$ `MoveByEntityIds(convert_clock=true)`, `_copyLineToTarget` $\to$ `CopyByEntityIds(convert_clock=true)`), and `Whisker_Widget.cpp:491` (`ClearLineDataAtTime`).
  * **Fixes** the silent `EntityId`/group-loss move bug in `MediaLine_Widget` and both $O(\Delta T)$ frame-by-frame interval modification/merge loops. (`_moveIntervalsToTarget` stays deferred per Section 2.3.)
  * **Exit Gate (`W2`):** `MediaLine_Widget` move preserves `EntityId` and `EntityGroupManager` memberships across clocks; `OpenGLWidget` modify and `_mergeIntervalsButton` run in $O(\log N + K)$ with zero per-frame `setEventAtTime` loops; all `DataInspector`, `DataViewer`, and `Media_Widget` tests pass under ASan.
* **`Phase W3` — ✅ Complete — Thin Leaf Commands (`SetImageSize`, `CreateData`, `SetDigitalEventAtTime`, `ClearIntervalRange`):**
  * Update `RaggedTimeSeries::setImageSize()` (and remove `MaskData`'s shadow) to bump `_identity.bumpVersion()` on actual change (preserving no-op invariance).
  * Implement and register the 4 new undoable leaf commands (`+ PUBLIC NEURALYZER_GEOMETRY` on `Commands` for `ImageSize`), ensure `SetImageSize` and `ChangeImageSize` commit `AffineBijection1To1` `OpNode`s on version bump, enroll all 4 in `CommandFuzzCatalog.cpp` and `CommandInfo.test.cpp`, and wire `DataManager_Widget::_createNewData`, `DigitalEventSeriesInspector` add/remove event buttons, `DigitalIntervalSeriesInspector::_removeIntervalButton`, and inspector metadata-only `setImageSize` buttons.
  * **Exit Gate (`W3`):** `ShadowOracle`'s 100% `CommandRegistry` completeness gate and 1,000-seed `RegistryCommandFuzzer` pass across all registered commands including the 4 new `W3` commands (both `execute()` and `undo()`), `cow_view_safety` version invariants pass for `setImageSize()`, and wired widget tests verify recording + undo.
* **`Phase W4` — Interactive Canvas Commit-on-Release (`Media_Widget`, `Grabcut_Widget`, `Whisker_Widget`) & `[STANDALONE-PREREQ]` Analysis Output Writers:**
  * Introduce mouse-release gesture commit commands for interactive `MediaPoint_Widget`, `MediaLine_Widget`, and `MediaMask_Widget` edits, and migrate the immediately unblocked `[STANDALONE-PREREQ]` derived output writers—`MLCoreWidget` (Fit `ICommand` emitting `"MLPrediction"` `OpNode`s with `Predicted:prob_{class}` & validation FP/FN rates), `TransformsV2Properties_Widget`, `DeepLearning_Widget` (`ResultProcessor`, `SlotAssembler`), `ScatterPlotOpenGLWidget`, and `DataTransform_Widget`—through `CommandDispatcher` (`ContainerOrigin::Derived` commands).
  * **Exit Gate (`W4`):** Interactive point/line/mask drags emit exactly 1 undoable command per completed gesture (0 commands during `mouseMoveEvent`), and derived analysis/inference outputs record into `CommandRecorder` and `ProvenanceDag` with zero unguarded `DataManager::setData` writes remaining in production widgets.

# Inspector & Viewer Widget Command-Routing Roadmap (`Phases W1–W4`)

> **Status:** Ready to Execute Immediately After Merging [command_observer_roadmap.md](command_observer_roadmap.md) (`Phases C1–C4`: `CommandDispatcher`, `ICommandObserver`, reactive `CommandLogWidget`).  
> **Companion Docs:** [Command Observer & Session Dispatch Roadmap](command_observer_roadmap.md) · [GUI Verb Audit (`gui_verb_audit.qmd`)](gui_verb_audit.qmd) · [Identity & Ownership Commands (`identity_commands.qmd`)](identity_commands.qmd) · [Entity & Lineage System v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md)

---

## 1. Motivation: Why Direct `getData<T>()->mutate(...)` Calls Are a Triple Blind Spot

With `23` registered `ICommand`s (`10` statically undoable) emitting `ProvenanceDag` `OpNode`s and `CommandDispatcher` / `ICommandObserver` (`Phases C1–C4`) handling session dispatch, **direct C++ mutations on `DataManager::getData<T>()` pointers inside Tier-3 widgets** remain the primary gap preventing end-to-end undo, reproducible command logs, and unbroken lineage:

1. **`MutationGuard` Cannot See Dereferenced `shared_ptr` Mutations:** `warnIfOutsideCommand()` fires inside `DataManager::writeData` / `setData` / `deleteData`, so calling `dm->getData<DigitalIntervalSeries>(key)->setEventAtTime(...)` or `src->moveByEntityIds(*dst, ...)` bypasses `MutationGuard` completely without logging a warning.
2. **Bypassed Undo, `CommandRecorder`, & `ProvenanceDag`:** Unrouted widget edits skip `CommandDispatcher` (no `CommandLogWidget` entry, no golden-trace JSON, no undo stack entry) and bump `ContainerIdentity::edit_version` without committing a producer `OpNode` to `EntityRegistry`.
3. **Three Concrete Bugs Uncovered by Static Audit:**
   - **Silent `EntityId` & Group-Membership Destruction on "Move":** `MediaLine_Widget::_moveLineToTarget` (`MediaLine_Widget.cpp:1448–1451`) and `DigitalIntervalSeriesInspector::_moveIntervalsToTarget` (`DigitalIntervalSeriesInspector.cpp:431–437`) manually call `addAtTime`/`addEvent` followed by `clearByEntityId`/`removeIntervals` instead of `MoveByEntityIds`. That tombstones the moved `EntityId`s, mints unrelated IDs, and **wipes all `EntityGroupManager` group memberships**.
   - **$O(\Delta T)$ Frame-by-Frame `setEventAtTime(t, false)` Loops:** `OpenGLWidget.cpp:1042–1044` (interval drag-modify in `DataViewer_Widget`) and `DigitalIntervalSeriesInspector.cpp:340–342, 510–512` (`_removeIntervalButton`, `_mergeIntervalsButton`) clear intervals via `for (t = start; t <= end; ++t) series->setEventAtTime(t, false)`, executing $\Delta T$ splices and $\Delta T$ observer notifications on wide intervals instead of one $O(\log N)$ `DeleteByEntityIds` or `ClearIntervalRange` command.
   - **Dropped Observer Notifications on Delete:** `PointInspector.cpp:651`, `LineInspector.cpp:680`, and `MaskInspector.cpp:630` call `clearByEntityIds(..., NotifyObservers::No)` directly instead of `DeleteByEntityIds`.

---

## 2. Complete Static Audit of Direct Widget Mutations (`src/WhiskerToolbox/`)

### 2.1 Category A — 1:1 Drop-In Replacement With Existing Registered Commands (`0` New Commands Needed; `Phases W1–W2`)

Every call site below maps directly to one (or a 2-step `CommandSequenceDescriptor`) of the **already-registered `23` core commands**:

| Widget / Helper File | Lines & Method | Current Direct Mutation | Replacement Registered Command(s) | Bug / Gap Fixed |
| :--- | :--- | :--- | :--- | :--- |
| `DataManager_Widget/DataManager_Widget.cpp` | `L306` `_createNewTimeFrame` | `createUpsampledTimeFrame` + `_data_manager->setTime(...)` | `UpsampleTimeFrame` | Emits `TimeFrameClock` `OpNode` + command log |
| `DataManager_Widget/DataManager_Widget.cpp` | `L324` `_deleteData` | `_data_manager->deleteData(key)` | `DeleteData` *(undoable)* | Enables undo of accidental container deletion |
| `DataInspector_Widget/Inspectors/GroupFilterHelper.hpp` | `L130` `moveEntitiesByIds` | `source_data->moveByEntityIds(*target_data, ...)` | `MoveByEntityIds` *(undoable)* | Undo + `PartitionTransfer` `OpNode` across group moves |
| `DataInspector_Widget/Inspectors/GroupFilterHelper.hpp` | `L180` `copyEntitiesByIds` | `source_data->copyByEntityIds(*target_data, ...)` | `CopyByEntityIds` *(undoable)* | Undo + dual-slot `PiecewiseRunMap` `OpNode` |
| `DataInspector_Widget/PointData/PointInspector.cpp` | `L301, L421` | `point_data->changeImageSize(...)` | `ChangeImageSize` | Recorded coordinate scaling |
| `DataInspector_Widget/PointData/PointInspector.cpp` | `L651` | `point_data->clearByEntityIds(..., NotifyObservers::No)` | `DeleteByEntityIds` *(undoable)* | Fixes missing observer notify + adds undo & `OpNode` |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L271, L386` | `line_data->changeImageSize(...)` | `ChangeImageSize` | Recorded coordinate scaling |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L543` | `source_line_data->moveByEntityIds(...)` | `MoveByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L582` | `source_line_data->copyByEntityIds(...)` | `CopyByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/LineData/LineInspector.cpp` | `L680` | `line_data->clearByEntityIds(..., NotifyObservers::No)` | `DeleteByEntityIds` *(undoable)* | Fixes missing observer notify + adds undo & `OpNode` |
| `DataInspector_Widget/MaskData/MaskInspector.cpp` | `L301, L383` | `mask_data->changeImageSize(...)` | `ChangeImageSize` | Recorded coordinate scaling |
| `DataInspector_Widget/MaskData/MaskInspector.cpp` | `L630` | `mask_data->clearByEntityIds(..., NotifyObservers::No)` | `DeleteByEntityIds` *(undoable)* | Fixes missing observer notify + adds undo & `OpNode` |
| `DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.cpp` | `L246` `_moveEventsToTarget` | `source_event_data->moveByEntityIds(...)` | `MoveByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.cpp` | `L276` `_copyEventsToTarget` | `source_event_data->copyByEntityIds(...)` | `CopyByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.cpp` | `L304` `_deleteSelectedEvents` | `event_data->deleteByEntityIds(...)` | `DeleteByEntityIds` *(undoable)* | Undo + `OpNode` + command log |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L258` `_markContactEnd` | `contactIntervals->addEvent(start, end)` | `AddInterval` | `OpNode` coalescing provenance + command log |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L369, L371` `_flipIntervalButton` | `intervals->setEventAtTime(series_index, ...)` | `FlipEventAtTime` | Unifies button + hotkey through `FlipEventAtTime` |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L393, L395` `_extendInterval` | `intervals->addEvent(...)` per selected interval | `AddInterval` sequence | Recorded interval extension + `OpNode` |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L434, L437` `_moveIntervalsToTarget` | Manual `target->addEvent` + `source->removeIntervals` | `MoveByEntityIds` (`convert_clock = true`) | **Fixes `EntityId` tombstoning & group-loss bug** + undo |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L474` `_copyIntervalsToTarget` | Manual cross-clock `target->addEvent` loop | `CopyByEntityIds` (`convert_clock = true`) | Undo + cross-clock `OpNode` (`-35` LOC) |
| `DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp` | `L511, L516` `_mergeIntervalsButton` | Frame-by-frame `setEventAtTime(t, false)` + `addEvent` | `DeleteByEntityIds` + `AddInterval` sequence | **Eliminates $O(\Delta T)$ frame loop** |
| `DataViewer_Widget/Rendering/OpenGLWidget.cpp` | `L1043, L1054` interval drag/create | Frame-by-frame `setEventAtTime(t, false)` + `addEvent` | `AddInterval` (create) or `DeleteByEntityIds` + `AddInterval` (modify using `*coords.entity_id`) | **Eliminates $O(\Delta T)$ frame loop** on wide interval edits |
| `Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.cpp` | `L1448, L1451` `_moveLineToTarget` | Manual `target->addAtTime` + `source->clearByEntityId` | `MoveByEntityIds` (`convert_clock = true`) | **Fixes `EntityId` tombstoning & group-loss bug** + undo |
| `Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.cpp` | `L1499` `_copyLineToTarget` | Manual `target->addAtTime` | `CopyByEntityIds` (`convert_clock = true`) | Undo + cross-clock `OpNode` |
| `Whisker_Widget/Whisker_Widget.cpp` | `L491` | `getData<LineData>(name)->clearAtTime(current_time)` | `ClearLineDataAtTime` | Emits survivor `OpNode` + command log |

---

### 2.2 Category B — Widget Actions Needing Thin Leaf Commands or Option Extensions (`Phases W3–W4`)

| Widget File(s) | Lines & Action | Current Direct Mutation | Required Command Extension / New Leaf Command |
| :--- | :--- | :--- | :--- |
| `PointInspector.cpp` (`L274,308,392,429`), `LineInspector.cpp` (`L244,278,357,394`), `MaskInspector.cpp` (`L274,308,354,391`) | Metadata-only `setImageSize` (without rescaling coordinates) | `data->setImageSize(...)` | Extend `ChangeImageSizeParams` with `bool scale_coordinates = true` (+ `undo()` restoring prior `ImageSize` when `scale_coordinates == false`) |
| `DataManager_Widget.cpp` (`L245–280` `_createNewData`), `Grabcut_Widget.cpp` (`L210`), `Whisker_Widget.cpp` (`L189,218,422,599,900`) | Create empty hosted container (+ optional media `ImageSize`) | `_data_manager->setData<T>(key, time_key)` + `setImageSize` | **New `CreateData` command** *(undoable)* |
| `DigitalEventSeriesInspector.cpp` (`L202` `_addEventButton`, `L220` `_removeEventButton`) | Single-frame event insert / delete | `events->addEvent(t)` / `events->removeEvent(t)` | **New `SetDigitalEventAtTime` command** *(undoable; `present = true/false`)* |
| `DigitalIntervalSeriesInspector.cpp` (`L341` `_removeIntervalButton`) | 2-click range carve `[_interval_start, current_time)` | `for (i = start; i < end; ++i) setEventAtTime(i, false)` | **New `ClearIntervalRange` command** *(undoable; $O(\log N + K)$ splice)* |
| `MediaPoint_Widget.cpp` (`L165,172,199,236`), `MediaLine_Widget.cpp` (`L828,1575`), `LineDrawOperations.cpp` (`L53`), `MediaMask_Widget.cpp` (`L400–647`), `Grabcut_Widget.cpp` (`L229–234`), `Whisker_Widget.cpp` (`L478,623,713–754`) | Interactive canvas drawing, brush dilation, & vertex dragging | `addAtTime`, `clearAtTime`, `getMutableData` | **`Phase W4` Commit-on-Release Commands** (**never** emit `ICommand` per `mouseMoveEvent`; commit 1 undoable command on `mouseReleaseEvent` / button apply) |
| `ScatterPlotOpenGLWidget.cpp` (`L1225`), `MLCoreWidget.cpp` (`L1213,1451`), `DeepLearning_Widget/Inference/ResultProcessor.cpp` (`L81–176`), `DataTransform_Widget.cpp` (`L491`) | Derived tensor / inference / legacy v1 transform writes | `_data_manager->setData(...)` | Route container creation/writes via `DataManager::writeData(..., ContainerOrigin::Derived)` inside dedicated domain commands (`Phase W4`) |

---

### 2.3 Explicitly Excluded Call Sites (Unbound Scratch Objects — **Do Not** Route Through Commands)

The following `grep` matches mutate **local, unbound scratch containers** (`!isIdentityBound()`) allocated solely for transient rendering or preview math and must **remain plain C++**:
- `src/WhiskerToolbox/Plots/EventPlotWidget/Core/IntervalEdgeExtraction.hpp:55–57` (`result->addEvent(...)` on temporary edge-extraction buffer)
- `src/WhiskerToolbox/Plots/Common/PlotAlignmentWindowPreparation.hpp:304` (`filtered->addEvent(...)` on local trial-aligned scratch buffer)
- `src/WhiskerToolbox/Media_Widget/Rendering/Media_Window/Media_Window.cpp:1495` (`maskData2.clear()` on local hover/preview scratch mask)
- `src/WhiskerToolbox/DataSynthesizer_Widget/UI/DataSynthesizerView_Widget.cpp:29` (detached preview widget buffer prior to `SynthesizeData` execution)

---

## 3. Architecture & Header Sketches for `Phase W3` Leaf Commands

### 3.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/`):** Owns `CreateData`, `SetDigitalEventAtTime`, `ClearIntervalRange`, and `ChangeImageSizeParams::scale_coordinates`, registering them in `register_core_commands.cpp` with `CommandUIHints.hpp` annotators and emitting `ProvenanceDag` `OpNode`s via `commands::detail::mutateContainerInPlace<T>` (from [Entity `Steps 5.4a–5.4e`](../Entity/entity_lineage_v2_roadmap.md)).
  * **`WhiskerToolbox` (`Tier 3` — `DataManager_Widget`, `DataInspector_Widget`, `DataViewer_Widget`, `Media_Widget`):** Translates UI button clicks and completed mouse-release gestures into `CommandDescriptor` / `ICommand` calls through the session `CommandDispatcher` ([command_observer_roadmap.md](command_observer_roadmap.md) `Phase C3`).
  * **`test_entity_state_machine` (`Test` — `tests/Entity/oracle_v2/CommandFuzzCatalog.cpp`):** Enrolls each new registered `ICommand` in `CommandFuzzCatalog` so `ShadowOracle`'s **100% `CommandRegistry` completeness gate** (`RegistryCommandFuzzer.test.cpp`) automatically fuzzes `execute()`, negative validation, and `undo()`.
* **Non-Goals / Forbidden Knowledge:**
  * `Commands` (`Tier 2`) remains 100% Qt-free.
  * Continuous 60 FPS mouse drags (`MediaPoint_Widget` / `MediaLine_Widget` vertex drag) must **not** dispatch commands per mouse-move frame; only the finalized gesture (`mousePress` snapshot $\to$ `mouseRelease` commit) dispatches a single command.

### 3.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | **MODIFY (`W3`):** `DataObjects/Spatial/ChangeImageSize.hpp` (`scale_coordinates`)<br>**NEW (`W3`):** `Identity/CreateData.hpp`, `DataObjects/DigitalTimeSeries/SetDigitalEventAtTime.hpp`, `DataObjects/DigitalTimeSeries/ClearIntervalRange.hpp` | `None` | `Commands` + leaf widget callers (`0` `Commands` header edits in `W1–W2`) |
| `DataViews` / `WhiskerToolbox` | `Tier 3` | **MODIFY `.cpp` (`W1–W4`):** `DataManager_Widget.cpp`, `*Inspector.cpp`, `GroupFilterHelper.hpp`, `OpenGLWidget.cpp`, `MediaLine_Widget.cpp` | `None` (already links `Commands`) | Touched widget `.cpp` files only |
| `test_entity_state_machine` | `Test` | **MODIFY (`W3`):** `tests/Entity/oracle_v2/CommandFuzzCatalog.cpp` + `src/Commands/Core/CommandInfo.test.cpp` (enroll new `W3` commands) | `None` | Single test binary |

### 3.3 Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY (Phase W3): src/Commands/DataObjects/Spatial/ChangeImageSize.hpp
namespace commands {
struct ChangeImageSizeParams {
    std::string data_key;
    int width = 0;
    int height = 0;
    std::optional<int> original_width;
    std::optional<int> original_height;
    /// True = rescale geometry coordinates via changeImageSize(); False = metadata-only setImageSize().
    bool scale_coordinates = true;
};
} // namespace commands
```

```cpp
// NEW (Phase W3): src/Commands/Identity/CreateData.hpp
// Replaces DataManager_Widget::_createNewData, Grabcut_Widget, and Whisker_Widget direct setData<T>().
namespace commands {

struct CreateDataParams {
    std::string data_key;          ///< Target DataManager key (fails if occupied unless overwrite == true)
    std::string data_type;         ///< "PointData", "LineData", "MaskData", "AnalogTimeSeries", "DigitalEventSeries", "DigitalIntervalSeries", "TensorData"
    std::string time_key = "time"; ///< Hosted TimeFrame clock key
    std::optional<int> image_width;///< Optional explicit ImageSize width for PointData/LineData/MaskData
    std::optional<int> image_height;
    bool inherit_media_size = true;///< When image_width/height omitted, copy ImageSize from "media" if present
};

class CreateData : public ICommand {
public:
    explicit CreateData(CreateDataParams p);
    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override; ///< True: undo() retires created ContainerEntity
    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;
private:
    CreateDataParams _params;
    EntityId _created_container_id{0};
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

* **Selected:** Route discrete UI actions through existing registered commands first (`Phases W1–W2`, `0` new C++ command headers), then add the 3 small domain commands (`CreateData`, `SetDigitalEventAtTime`, `ClearIntervalRange`) + `ChangeImageSizeParams::scale_coordinates` (`Phase W3`), and keep continuous canvas drags batched to one commit command on `mouseReleaseEvent` (`Phase W4`).
* **Rejected:**
  1. *Dispatching `SetEventAtTime(t, false)` in a loop inside a `CommandSequenceDescriptor` to clear an interval range:* Spams 10,000+ JSON descriptors into `CommandLogWidget` and `ProvenanceDag` when clearing a wide epoch; `ClearIntervalRange` (or `DeleteByEntityIds` when deleting whole selected intervals) executes in $O(\log N + K)$ with a single `OpNode`.
  2. *Emitting `ICommand`s on every `mouseMoveEvent` during `Media_Widget` point/line vertex dragging:* Floods `CommandRecorder`, undo history, and `ProvenanceDag` at 60–120 Hz; interactive drags should mutate transient preview state (or snapshot at `mousePressEvent`) and commit one command on `mouseReleaseEvent`.

---

## 4. Small, Independently-Committable Phases (`Phases W1–W4`)

* **`Phase W1` — `DataManager_Widget` & Spatial/Event Inspectors (`0` New Commands):**
  * Route `DataManager_Widget` (`_deleteData` $\to$ `DeleteData`, `_createNewTimeFrame` $\to$ `UpsampleTimeFrame`), `GroupFilterHelper.hpp` (`MoveByEntityIds`, `CopyByEntityIds`), `PointInspector`, `LineInspector`, `MaskInspector` (`DeleteByEntityIds`, rescaling `ChangeImageSize`), and `DigitalEventSeriesInspector` (`MoveByEntityIds`, `CopyByEntityIds`, `DeleteByEntityIds`) through `CommandDispatcher`.
* **`Phase W2` — `DigitalIntervalSeriesInspector`, `DataViewer_Widget` (`OpenGLWidget`), & `MediaLine_Widget` Move/Copy (`0` New Commands — Bugfix Priority):**
  * Route `DigitalIntervalSeriesInspector` (`_markContactEnd` / `_extendInterval` $\to$ `AddInterval`, `_flipIntervalButton` $\to$ `FlipEventAtTime`, `_moveIntervalsToTarget` $\to$ `MoveByEntityIds(convert_clock=true)`, `_copyIntervalsToTarget` $\to$ `CopyByEntityIds(convert_clock=true)`, `_mergeIntervalsButton` $\to$ `DeleteByEntityIds` + `AddInterval`), `OpenGLWidget.cpp` interval create/modify, and `MediaLine_Widget` (`_moveLineToTarget` / `_copyLineToTarget`).
  * **Fixes** both silent `EntityId`/group-loss move bugs and both $O(\Delta T)$ frame-by-frame interval modification/merge loops.
* **`Phase W3` — Thin Leaf Commands (`CreateData`, `SetDigitalEventAtTime`, `ClearIntervalRange`, & `ChangeImageSize` Metadata Mode):**
  * Implement and register the 3 new undoable leaf commands + `scale_coordinates = false`, enroll them in `CommandFuzzCatalog.cpp` and `CommandInfo.test.cpp` (keeping the 100% `ShadowOracle` gate green), and wire `DataManager_Widget::_createNewData`, `DigitalEventSeriesInspector` add/remove event buttons, `DigitalIntervalSeriesInspector::_removeIntervalButton`, and inspector metadata-only `setImageSize` buttons.
* **`Phase W4` — Interactive Canvas Commit-on-Release (`Media_Widget`, `Grabcut_Widget`, `Whisker_Widget`) & Analysis Output Writers:**
  * Introduce mouse-release gesture commit commands for interactive `MediaPoint_Widget`, `MediaLine_Widget`, and `MediaMask_Widget` edits, and migrate `ScatterPlotOpenGLWidget` / `MLCoreWidget` / `DeepLearning_Widget` output writes to `ContainerOrigin::Derived` commands.

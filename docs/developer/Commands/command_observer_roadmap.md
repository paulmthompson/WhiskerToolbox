# Command Observer & Session Dispatch Decoupling Roadmap

> **Status:** Planned (`Unlocks Immediately After ShadowOracle Phase S3 Step S3d`).  
> **Foundation (`Phase 0`):** [`ShadowOracle` v2 `Step S3d`](../Entity/shadow_oracle_v2_roadmap.md#phase-s3-step-s3d-icommandobserver-dispatch-seam-unified-s3as3d-executesequence-routing-foreachkey--runtransformsv2pipeline-enrollment--100-completeness-gate--wave-1--ready-now) lands the zero-Qt Tier-2 `ICommandObserver`, `CommandDispatchInfo` (`nesting_depth`), `CommandObserverHub`, `undoCommand()`, and `ForEachKey` delegation through `executeSequence()`.  
> **Related Docs:** [Command Architecture (`index.qmd`)](index.qmd) · [Sequence Execution (`sequence_execution.qmd`)](sequence_execution.qmd) · [Command Log Widget (`command_log_widget.qmd`)](command_log_widget.qmd) · [State Management Roadmap (`../STATE_MANAGEMENT_ROADMAP.md`)](../STATE_MANAGEMENT_ROADMAP.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md)

---

## 1. Architectural Motivation & Current Coupling Seams

Today `Commands` (`Tier 2`) has no generic post-dispatch observer or session dispatch hub, which forced five concrete workarounds across `Tier 2` and `Tier 3`:

1. **Concrete `CommandRecorder *` Hardcoded Across 25+ Classes:** `CommandContext` (`src/Commands/Core/CommandContext.hpp`), `SequenceExecution.cpp`, `TriageSession::commit()`, `DataImport_Widget`, `GenericDataImport_Widget`, `GenericDataSaver_Widget`, `DataSynthesizerProperties_Widget`, `TriageSessionProperties_Widget`, and all 8 `BaseInspector` subclasses manually thread a concrete `CommandRecorder *`. Adding `ActionJournal`, `CommandStack`, or `WorkspaceManager` provenance would otherwise require threading yet more concrete pointers through every widget.
2. **`CommandLogWidget` Polling via a 500 ms `QTimer`:** `CommandLogWidget` (`src/WhiskerToolbox/CommandLog_Widget/UI/CommandLogWidget.cpp`) wakes up every `500 ms` on the Qt event loop forever to check `_recorder->size() != _last_known_size` instead of reacting to push notifications.
3. **Unrecorded Hotkey Commands (`KeymapCommandBridge`):** `KeymapCommandBridge::executeCommandSequenceFromRegistry()` (`src/WhiskerToolbox/KeymapSystem/KeymapCommandBridge.cpp`) builds an isolated `CommandContext` with `recorder == nullptr`, so hotkey-dispatched commands silently miss `CommandRecorder` and `CommandLogWidget`.
4. **Discarded Undo Handles in `executeSingleCommand()`:** Widgets calling `executeSingleCommand("LoadData", ...)` discard `SequenceResult::executed_commands`, dropping the `std::unique_ptr<ICommand>` needed by a session `CommandStack` (`undo` / `redo`).
5. **Manual Post-Command `WorkspaceManager` & Pipeline Plumbing:** Callers such as `MainWindow` must manually notify `WorkspaceManager` after `executeSequence()`, while headless `JsonPipelineRunner` has no observer hook for step-level CLI progress/timing or 2-line test contract guards.

With `ICommandObserver` and `CommandObserverHub` in `src/Commands/Core/ICommandObserver.hpp`, every one of these becomes an independent, decoupled observer plugged into a single session `CommandDispatcher`.

---

## 2. Phased Implementation Plan (`Phases C1–C4`)

### Phase C1: `CommandRecorder` as an `ICommandObserver` + Push Notification (`Tier 2`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/Core/CommandRecorder.hpp/.cpp`):** Owns `CommandRecorder` as a `nesting_depth == 0` `ICommandObserver` implementation that records top-level successful `CommandDescriptor`s and notifies subscribed UI/headless listeners via `ObserverData` (`CallbackID`) on `record()` and `clear()`.
  * **`TriageSession` (`Tier 2` — `src/TriageSession/`):** Accepts a generic `ICommandObserver *` (retaining a deprecated `CommandRecorder *` overload/implicit upcast because `CommandRecorder : public ICommandObserver`) so `TriageSession` no longer depends on concrete recording destinations.
* **Non-Goals / Forbidden Knowledge:** `Commands` (`Tier 2`) and `TriageSession` (`Tier 2`) remain 100% Qt-free (`0` `QObject` / `QTimer` / Tier-3 dependencies) and know nothing about `CommandLogWidget`, `WorkspaceManager`, or `ActionJournal`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | `Core/CommandRecorder.hpp` inherits `public ICommandObserver` and embeds `ObserverData` (`addObserver` / `removeObserver` returning `ObserverData::CallbackID`) | `+ PUBLIC WhiskerToolbox::ObserverData` (explicit direct link; already transitive via `Entity`) | `Commands` + `CommandRecorder` consumers |
| `TriageSession` | `Tier 2` | `TriageSession.hpp`: widen `commit(..., commands::ICommandObserver * observer = nullptr)` (`CommandRecorder *` callers pass unchanged via inheritance) | `None` | `TriageSession` + `TriageSession_Widget` |

* **DAG & Memory Check:** `Tier 2 -> Tier 0 (ObserverData)` strictly downward; `0` `tests/` vocabulary in `src/`; `0 B` per-element data-object impact.

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/Commands/Core/CommandRecorder.hpp
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "Observer/Observer_Data.hpp"

namespace commands {

class CommandRecorder final : public ICommandObserver {
public:
    /// ICommandObserver hook: records successful top-level (info.nesting_depth == 0) commands.
    void afterExecute(
            CommandDispatchInfo const & info,
            ICommand const & command,
            CommandResult const & result,
            CommandContext const & ctx) override;

    void record(CommandDescriptor desc);
    void clear();

    [[nodiscard]] std::vector<CommandDescriptor> const & trace() const noexcept { return _trace; }
    [[nodiscard]] CommandSequenceDescriptor toSequence(std::string name = "") const;
    [[nodiscard]] std::size_t size() const noexcept { return _trace.size(); }
    [[nodiscard]] bool empty() const noexcept { return _trace.empty(); }

    /// Non-thread-safe observer notifications fired after record() and clear().
    /// Consumers MUST store CallbackID and call removeObserver() in their destructor.
    [[nodiscard]] ObserverData::CallbackID addObserver(std::function<void()> callback);
    void removeObserver(ObserverData::CallbackID id);

private:
    std::vector<CommandDescriptor> _trace;
    ObserverData _observers;
};

} // namespace commands

// MODIFY: src/TriageSession/TriageSession.hpp
namespace triage {
class TriageSession {
public:
    /// Accepts any ICommandObserver (including CommandRecorder*, CommandObserverHub*, or test guards).
    commands::CommandResult commit(
            TimeFrameIndex current_frame,
            std::shared_ptr<DataManager> dm,
            TimeController * time_controller = nullptr,
            commands::ICommandObserver * observer = nullptr);
};
} // namespace triage
```

#### 4. Alternatives Considered & Exit Gate
* **Alternatives Considered:**
  * *Selected:* `CommandRecorder final : public ICommandObserver` + `ObserverData` push callbacks. Because `CommandRecorder` *is* an `ICommandObserver`, existing `CommandRecorder *` arguments implicitly convert to `ICommandObserver *` with zero flag-day breakage across widgets or tests, and `SequenceExecution.cpp` unifies `ctx.recorder` + `ctx.observer` dispatch cleanly (preventing double-recording if the same `CommandRecorder` is passed via both).
  * *Rejected:* Making `CommandRecorder` a `QObject` emitting Qt signals (violates Tier-2 zero-Qt boundary).
* **Exit Gate (`Phase C1`):** All existing `CommandRecorder.test.cpp`, `LoadConfigBuilder.test.cpp`, `DataManagerSnapshot.test.cpp`, and `TriageSession` tests pass; `ForEachKey` records once at `nesting_depth == 0` while `addObserver` fires synchronously on `record()` and `clear()`.

---

### Phase C2: Reactive `CommandLogWidget` — Eliminating the 500 ms `QTimer` Poll (`Tier 3`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`WhiskerToolbox` (`Tier 3` — `src/WhiskerToolbox/CommandLog_Widget/UI/CommandLogWidget.hpp/.cpp`):** Owns Qt list rendering of `CommandRecorder::trace()` driven synchronously by `CommandRecorder::addObserver` (`ObserverData::CallbackID` unregistered in `~CommandLogWidget()`).
* **Non-Goals / Forbidden Knowledge:** Deletes `<QTimer>` polling completely; `CommandRecorder` (`Tier 2`) remains unaware of Qt widgets.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `WhiskerToolbox` (`CommandLog_Widget`) | `Tier 3` | `CommandLogWidget.hpp`: explicit `~CommandLogWidget() override` + `ObserverData::CallbackID _recorder_cb_id{0}`; remove `QTimer` from `CommandLogWidget.cpp` | `None` | `CommandLogWidget.cpp` leaf TU only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/WhiskerToolbox/CommandLog_Widget/UI/CommandLogWidget.hpp
#include "Observer/Observer_Data.hpp"

class CommandLogWidget : public QWidget {
    Q_OBJECT
public:
    explicit CommandLogWidget(
            commands::CommandRecorder * recorder,
            std::shared_ptr<DataManager> data_manager = nullptr,
            QWidget * parent = nullptr);

    /// Unregisters _recorder_cb_id from _recorder so captured `this` never dangles.
    ~CommandLogWidget() override;

    void refresh();

private:
    commands::CommandRecorder * _recorder{nullptr};
    ObserverData::CallbackID _recorder_cb_id{0};
    // ... existing widgets & _last_known_size (handle _recorder->size() < _last_known_size on clear()) ...
};
```

#### 4. Exit Gate (`Phase C2`)
* Zero `QTimer` instances in `CommandLogWidget`; executing or clearing commands updates `CommandLogWidget` synchronously within the same turn; destroying `CommandLogWidget` before `MainWindow`'s `CommandRecorder` unregisters `_recorder_cb_id` cleanly under ASan.

---

### Phase C3: Session `CommandDispatcher` Across `KeymapCommandBridge` & GUI Widgets (`Tier 2` + `Tier 3`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/Core/CommandDispatcher.hpp/.cpp`):** Owns a Qt-free session dispatch facade holding `std::shared_ptr<DataManager>`, optional `TimeController *`, a `CommandObserverHub`, and an optional top-level undo-command sink (`std::function<void(std::unique_ptr<ICommand>)>`) so single-command callers (`dispatchSingle` / `dispatchSequence`) automatically populate runtime frame variables, notify all session observers, and hand undoable `ICommand` instances to the session `CommandStack` instead of discarding them.
  * **`KeymapSystem`, `DataViews`, & `WhiskerToolbox` (`Tier 3`):** Route hotkey sequences (`KeymapCommandBridge`) and widget command executions (`DataImport_Widget`, `GenericDataSaver_Widget`, `DataSynthesizer_Widget`, `TriageSession_Widget`, `CommandLogWidget` replay, `MainWindow::_loadJSONConfig`) through the shared `CommandDispatcher *` (retiring the 25+ widget-level `setCommandRecorder(CommandRecorder *)` pass-throughs).
* **Non-Goals / Forbidden Knowledge:** Individual widgets never know whether a session has a `CommandRecorder`, `CommandLogWidget`, `ActionJournal`, `CommandStack`, or test `CommandContractGuard` attached.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | **ADD:** `Core/CommandDispatcher.hpp` (`CommandDispatcher` owning `CommandObserverHub` + undo sink + `makeContext()`) | `None` | `Commands` + opting-in callers |
| `KeymapSystem` | `Tier 3` | **MODIFY:** `KeymapManager.hpp` & `KeymapCommandBridge.hpp` to accept/store optional `commands::CommandDispatcher *` | `None` (`Commands` already linked) | `KeymapSystem` + `MainWindow` |
| `DataViews` & `WhiskerToolbox` | `Tier 3` | Replace `setCommandRecorder(CommandRecorder *)` plumbing across `BaseInspector` (8 subclasses), `DataImport_Widget`, `GenericDataSaver_Widget`, `DataSynthesizer_Widget`, and `TriageSession_Widget` with `commands::CommandDispatcher *` | `None` | Widget registration & inspector TUs |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Commands/Core/CommandDispatcher.hpp
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "Commands/Core/SequenceExecution.hpp"

#include <functional>
#include <memory>
#include <string>

namespace commands {

/// Central Qt-free session command runner (main-thread / single-owner).
/// Eliminates per-widget CommandRecorder* plumbing, unrecorded hotkey dispatches,
/// and discarded undoable ICommand instances from executeSingleCommand().
class CommandDispatcher {
public:
    using UndoableCommandSink = std::function<void(std::unique_ptr<ICommand>)>;

    explicit CommandDispatcher(
            std::shared_ptr<DataManager> data_manager,
            TimeController * time_controller = nullptr);

    void setTimeController(TimeController * time_controller) noexcept;
    void setUndoableCommandSink(UndoableCommandSink sink);

    /// Register/unregister non-owning session observers (CommandRecorder, WorkspaceManager,
    /// ActionJournal, or test CommandContractGuard).
    void addObserver(ICommandObserver * observer);
    void removeObserver(ICommandObserver * observer) noexcept;

    /// Build a CommandContext pre-populated with data_manager, time_controller,
    /// runtime_variables ("current_frame", "current_time_key"), and &observerHub().
    [[nodiscard]] CommandContext makeContext(
            std::map<std::string, std::string> extra_runtime_vars = {}) const;

    /// Execute a sequence or single command, notifying all observers and forwarding
    /// top-level undoable ICommand instances to UndoableCommandSink when configured.
    SequenceResult dispatchSequence(
            CommandSequenceDescriptor const & seq,
            bool stop_on_error = true,
            std::map<std::string, std::string> extra_runtime_vars = {});

    CommandResult dispatchSingle(
            std::string const & command_name,
            std::string const & params_json,
            std::map<std::string, std::string> extra_runtime_vars = {});

private:
    std::shared_ptr<DataManager> _data_manager;
    TimeController * _time_controller{nullptr};
    CommandObserverHub _observer_hub;
    UndoableCommandSink _undo_sink;
};

} // namespace commands
```

#### 4. Alternatives Considered & Exit Gate
* **Alternatives Considered:**
  * *Selected:* Qt-free Tier-2 `CommandDispatcher` owned by `MainWindow` (for GUI sessions) or test fixtures (for headless tests), injected once into `KeymapManager` and widget registrations.
  * *Rejected:* Global singleton `CommandObserverHub` (breaks parallel multi-thread fuzzing where 8 worker threads run independent `DataManager` sessions simultaneously).
* **Exit Gate (`Phase C3`):** Hotkey-triggered commands via `KeymapCommandBridge` appear immediately in `CommandRecorder` / `CommandLogWidget` and forward undoable `ICommand` handles to the undo sink; widget `setCommandRecorder` boilerplate across the 8 `DataInspector` classes and import/export widgets is consolidated onto `CommandDispatcher`.

---

### Phase C4: `WorkspaceManager` Dirty/Provenance Observer, `ActionJournal`, & `JsonPipelineRunner` Telemetry (`Tier 2` + `Tier 3`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`WhiskerToolbox` (`Tier 3` — `src/WhiskerToolbox/StateManagement/`):** Owns a thin `WorkspaceCommandObserver` (`final : public commands::ICommandObserver`) registered on `MainWindow`'s `CommandDispatcher` that marks `WorkspaceManager` dirty on mutating top-level commands (`nesting_depth == 0`, skipping read-only commands such as `SaveData`, `AdvanceFrame`, `GetEntityIdsInRange`) and appends to `ActionJournal` when enabled.
  * **`DataManager` (`Tier 2` — `src/DataManager/JsonPipeline/JsonPipelineRunner.hpp/.cpp`):** Accepts an optional `commands::ICommandObserver * observer = nullptr` forwarded into `executeSequence()` / `executeSingleCommand()` for headless CLI step timing/logging and 2-line `CommandContractGuard` attachment in pipeline fuzzers.
* **Non-Goals / Forbidden Knowledge:** `Commands` (`Tier 2`) remains unaware of `WorkspaceManager`, `.wtb` files, `ActionJournal`, and `JsonPipelineRunner`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DataManager` (`JsonPipeline`) | `Tier 2` | `JsonPipeline/JsonPipelineRunner.hpp`: optional `commands::ICommandObserver * observer = nullptr` on `executeJsonPipeline` | `None` (`Commands` already linked by `JsonPipelineRunner`) | `JsonPipelineRunner` + callers |
| `WhiskerToolbox` (`StateManagement`) | `Tier 3` | `StateManagement/WorkspaceCommandObserver.hpp` (`final : public commands::ICommandObserver`) wired in `MainWindow` | `None` | `StateManagement` + `MainWindow.cpp` |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/WhiskerToolbox/StateManagement/WorkspaceCommandObserver.hpp
#include "Commands/Core/ICommandObserver.hpp"

namespace StateManagement {
class WorkspaceManager;

/// Marks WorkspaceManager dirty (and appends to ActionJournal when configured) on successful
/// top-level (nesting_depth == 0) mutating commands and undos.
class WorkspaceCommandObserver final : public commands::ICommandObserver {
public:
    explicit WorkspaceCommandObserver(WorkspaceManager * workspace) noexcept;

    void afterExecute(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

    void afterUndo(
            commands::CommandDispatchInfo const & info,
            commands::ICommand const & command,
            commands::CommandResult const & result,
            commands::CommandContext const & ctx) override;

private:
    WorkspaceManager * _workspace{nullptr};
};
} // namespace StateManagement

// MODIFY: src/DataManager/JsonPipeline/JsonPipelineRunner.hpp
namespace DataManagerPipeline {
[[nodiscard]] JsonPipelineResult executeJsonPipeline(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & base_path = {},
        bool stop_on_error = true,
        commands::ICommandObserver * command_observer = nullptr);
} // namespace DataManagerPipeline
```

#### 4. Exit Gate (`Phase C4`)
* Executing any mutating command via widget, hotkey, or JSON replay marks `WorkspaceManager` dirty automatically without ad-hoc post-call hooks, while read-only `AdvanceFrame` / `SaveData` leave clean workspaces clean; attaching `CommandContractGuard` to `executeJsonPipeline` in `tests/` verifies full multi-command pipeline runs with zero changes to `JsonPipelineRunner`.

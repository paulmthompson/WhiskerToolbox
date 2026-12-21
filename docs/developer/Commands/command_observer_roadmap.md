# Command Observer & Session Dispatch Decoupling Roadmap

> **Status:** In Progress (`✅ Phases C1–C3 Complete — Phase C4 Ready Now`).  
> **Foundation (`Phase 0` — ✅ Complete):** [`ShadowOracle` v2 `Step S3d`](../Entity/entity_lineage_v2_completed.md) landed the zero-Qt Tier-2 `ICommandObserver`, `CommandDispatchInfo` (`nesting_depth`), `CommandObserverHub`, `undoCommand()`, and `ForEachKey` delegation through `executeSequence()`.  
> **Related Docs:** [Command Architecture (`index.qmd`)](index.qmd) · [Sequence Execution (`sequence_execution.qmd`)](sequence_execution.qmd) · [Command Log Widget (`command_log_widget.qmd`)](command_log_widget.qmd) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md)

---

## 1. Architectural Motivation & Current Coupling Seams

Today `Commands` (`Tier 2`) has a lifecycle observer interface (`ICommandObserver` / `CommandObserverHub`), but existing consumers still rely on five concrete workarounds across `Tier 2` and `Tier 3`:

1. **Concrete `CommandRecorder *` Hardcoded Across 25+ Classes:** `CommandContext` (`src/Commands/Core/CommandContext.hpp`), `SequenceExecution.cpp`, `TriageSession::commit()`, `DataImport_Widget`, `GenericDataImport_Widget`, `GenericDataSaver_Widget`, `DataSynthesizerProperties_Widget`, `TriageSessionProperties_Widget`, and all 8 `BaseInspector` subclasses manually thread a concrete `CommandRecorder *`. Adding future observers (`WorkspaceCommandObserver`, `ActionJournal`, or `CommandStack`) would otherwise require threading yet more concrete pointers through every widget.
2. **`CommandLogWidget` Polling via a 500 ms `QTimer`:** `CommandLogWidget` (`src/WhiskerToolbox/CommandLog_Widget/UI/CommandLogWidget.cpp`) wakes up every `500 ms` on the Qt event loop forever to check `_recorder->size() != _last_known_size` instead of reacting to push notifications.
3. **Unrecorded Hotkey & Slot Commands (`KeymapCommandBridge`):** `KeymapCommandBridge::executeCommandSequenceFromRegistry()` (`src/WhiskerToolbox/KeymapSystem/KeymapCommandBridge.cpp`) builds an isolated `CommandContext` with no observer/recorder, so hotkey-dispatched commands and `TriageSessionProperties_Widget` sequence slots silently miss `CommandRecorder` and `CommandLogWidget`.
4. **Discarded Undo Handles in `executeSingleCommand()`:** Widgets calling `executeSingleCommand("LoadData", ...)` discard `SequenceResult::executed_commands`, dropping the `std::unique_ptr<ICommand>` needed once a session `CommandStack` (`undo` / `redo`) is introduced.
5. **Manual Post-Command `WorkspaceManager` & Pipeline Plumbing:** Callers such as `MainWindow` must manually mark `WorkspaceManager` dirty after command mutations, while headless `JsonPipelineRunner` has no observer hook for step-level CLI telemetry or 2-line test contract guards.

With `ICommandObserver` and `CommandObserverHub` in `src/Commands/Core/ICommandObserver.hpp`, every one of these becomes an independent, decoupled observer plugged into a single session `CommandDispatcher`.

*(Note: `CommandStack` and `ActionJournal` do not exist in `src/` yet; Phases C1–C4 deliver immediate value to `CommandRecorder`, `CommandLogWidget`, `KeymapCommandBridge`, `WorkspaceManager`, and `JsonPipelineRunner` today while establishing the exact `ICommandObserver` and `UndoableCommandSink` seams those future systems will plug into with zero widget edits.)*

---

## 2. Phased Implementation Plan (`Phases C1–C4`)

### Phase C1: `CommandRecorder` as an `ICommandObserver` + Push Notification (`Tier 2`) — ✅ Complete

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/Core/ICommandObserver.hpp`, `CommandRecorder.hpp/.cpp`, `SequenceExecution.cpp`):**
    * Extends `CommandDispatchInfo` with `std::optional<std::string_view> description` so observers receive the descriptor's optional human-readable description without coupling to `CommandDescriptor`.
    * Converts `CommandRecorder` into a `nesting_depth == 0` `ICommandObserver` implementation that records top-level successful `CommandDescriptor`s (preserving `description` and resolved parameters) and notifies subscribed UI/headless listeners via `ObserverData` (`CallbackID`) on `record()` and `clear()`.
    * Retains `CommandContext::recorder` and the optional 4th `CommandRecorder *` parameter on `executeSequence()` temporarily during Phases C1–C2 for incremental migration, skipping duplicate recording if `effective_recorder == ctx.observer`; both legacy seams and their tests are removed at the end of Phase C3.
  * **`TriageSession` (`Tier 2` — `src/TriageSession/`):** Accepts a generic `ICommandObserver *` (setting `ctx.observer = observer`; existing `CommandRecorder *` callers continue compiling unchanged via inheritance).
* **Non-Goals / Forbidden Knowledge:** `Commands` (`Tier 2`) and `TriageSession` (`Tier 2`) remain 100% Qt-free (`0` `QObject` / `QTimer` / Tier-3 dependencies) and know nothing about `CommandLogWidget`, `WorkspaceManager`, or `ActionJournal`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | `Core/ICommandObserver.hpp`: add `std::optional<std::string_view> description` to `CommandDispatchInfo`; `Core/CommandRecorder.hpp`: inherit `public ICommandObserver` and embed `ObserverData` (`addObserver` / `removeObserver` returning `ObserverData::CallbackID`) | `+ PUBLIC WhiskerToolbox::ObserverData` (explicit direct link; already transitive via `Entity`) | `Commands` + `CommandRecorder` consumers |
| `TriageSession` | `Tier 2` | `TriageSession.hpp`: widen `commit(..., commands::ICommandObserver * observer = nullptr)` (`CommandRecorder *` callers pass unchanged via inheritance) | `None` | `TriageSession` + `TriageSession_Widget` |

* **DAG & Memory Check:** `Tier 2 -> Tier 0 (ObserverData)` strictly downward; `0` `tests/` vocabulary in `src/`; `0 B` per-element data-object impact.

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/Commands/Core/ICommandObserver.hpp
#include <optional>
#include <string_view>

namespace commands {
struct CommandDispatchInfo {
    std::string_view command_name{};
    std::string_view effective_params_json{};
    /// Optional human-readable description from the originating CommandDescriptor.
    std::optional<std::string_view> description{};
    std::size_t sequence_index = 0;
    std::uint32_t nesting_depth = 0;
};
} // namespace commands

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
  * *Selected:* `CommandRecorder final : public ICommandObserver` + `ObserverData` push callbacks + `CommandDispatchInfo::description`. Because `CommandRecorder` *is* an `ICommandObserver`, existing `CommandRecorder *` arguments implicitly convert to `ICommandObserver *` during the C1–C2 transition with zero flag-day breakage, and `description` is preserved losslessly for `CommandLogWidget` and exported sequences.
  * *Rejected:* Making `CommandRecorder` a `QObject` emitting Qt signals (violates Tier-2 zero-Qt boundary), or omitting `description` from `CommandDispatchInfo` (breaks `CommandLogWidget` description rendering and descriptor round-trips).
* **Exit Gate (`Phase C1`):** All existing `CommandRecorder.test.cpp`, `LoadConfigBuilder.test.cpp`, `DataManagerSnapshot.test.cpp`, and `TriageSession` tests pass; `CommandRecorder` attached solely via `ctx.observer` records top-level (`nesting_depth == 0`) commands including `description`, `ForEachKey` records once at depth `0`, and `addObserver` fires synchronously on `record()` and `clear()`.

---

### Phase C2: Reactive `CommandLogWidget` — Eliminating the 500 ms `QTimer` Poll (`Tier 3`) — ✅ Complete

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`WhiskerToolbox` (`Tier 3` — `src/WhiskerToolbox/CommandLog_Widget/UI/CommandLogWidget.hpp/.cpp`):** Owns Qt list rendering of `CommandRecorder::trace()` driven synchronously by `CommandRecorder::addObserver` (`ObserverData::CallbackID` unregistered in `~CommandLogWidget()`). `refresh()` handles both incremental appends (`current_size > _last_known_size`) and external clears (`current_size < _last_known_size`).
* **Lifetime Invariant:** `MainWindow::~MainWindow()` explicitly deletes `_m_DockManager` (destroying all docked widgets, including `CommandLogWidget`) before destroying `_command_recorder`, guaranteeing `_recorder->removeObserver(_recorder_cb_id)` never dereferences a freed recorder at shutdown.
* **Non-Goals / Forbidden Knowledge:** Deletes `<QTimer>` polling completely; `CommandRecorder` (`Tier 2`) remains unaware of Qt widgets.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `WhiskerToolbox` (`CommandLog_Widget`) | `Tier 3` | `CommandLogWidget.hpp`: explicit `~CommandLogWidget() override` + `ObserverData::CallbackID _recorder_cb_id{0}`; remove `<QTimer>` from `CommandLogWidget.cpp` | `None` | `CommandLogWidget.cpp` leaf TU only |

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

    /// Synchronizes _command_list with _recorder->trace() (handles both append and clear).
    void refresh();

private:
    commands::CommandRecorder * _recorder{nullptr};
    ObserverData::CallbackID _recorder_cb_id{0};
    // ... existing widgets & _last_known_size ...
};
```

#### 4. Exit Gate (`Phase C2`)
* Zero `QTimer` instances in `CommandLogWidget`; executing or clearing commands (including external `_recorder->clear()`) updates `CommandLogWidget` synchronously within the same call; destroying `CommandLogWidget` before `MainWindow`'s `CommandRecorder` unregisters `_recorder_cb_id` cleanly.

---

### Phase C3: Session `CommandDispatcher` Across `KeymapCommandBridge` & GUI Widgets + Removing `ctx.recorder` (`Tier 2` + `Tier 3`) — ✅ Complete

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/Core/CommandDispatcher.hpp/.cpp`, `CommandContext.hpp`, `SequenceExecution.hpp/.cpp`):**
    * Owns a Qt-free session dispatch facade holding `std::shared_ptr<DataManager>`, optional `TimeController *`, a `CommandObserverHub`, and an optional top-level undo-command sink (`std::function<void(std::unique_ptr<ICommand>)>`) so callers (`dispatchSingle` / `dispatchSequence`) automatically populate runtime frame variables (`current_frame`, `current_time_key`), notify all session observers, and forward top-level undoable `ICommand` instances to a future `CommandStack` instead of discarding them.
    * Removes the deprecated `CommandContext::recorder` member and the 4th `CommandRecorder *` parameter on `executeSequence()`, migrating all remaining callers and `CommandRecorder.test.cpp` cases onto `ctx.observer` / `CommandDispatcher`.
  * **`KeymapSystem`, `DataViews`, & `WhiskerToolbox` (`Tier 3`):**
    * Route hotkey sequences (`KeymapManager` / `KeymapCommandBridge`), `TriageSessionProperties_Widget` (both `commit()` via `&dispatcher->observerHub()` and sequence-slot dispatches via `KeymapCommandBridge`), and all command-executing widgets (`GenericDataImport_Widget`, `GenericDataSaver_Widget`, `DataSynthesizerProperties_Widget`, all 8 `BaseInspector` subclasses, `CommandLogWidget` replay, `MainWindow::_loadJSONFromFile`) through the shared `CommandDispatcher *`.
    * **`DataImport_Widget` & `ExportLoadConfigDialog`:** `DataImport_Widget` takes `commands::CommandDispatcher *` (forwarded to `GenericDataImport_Widget`) plus an optional `std::function<void()> on_export_load_config` callback wired in `MainWindow::_registerEditorTypes()` to `[this]() { openExportLoadConfigDialog(); }`. This removes `CommandRecorder` from `DataImport_Widget` and `DataImportWidgetRegistration`, removes duplicate `ExportLoadConfigDialog` construction, and confines `CommandRecorder` strictly to the three places that own or inspect traces (`MainWindow`, `CommandLogWidget`, and `ExportLoadConfigDialog`).
* **Non-Goals / Forbidden Knowledge:** Individual command-executing widgets never know whether a session has a `CommandRecorder`, `CommandLogWidget`, `WorkspaceCommandObserver`, `ActionJournal`, `CommandStack`, or test `CommandContractGuard` attached.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | **ADD:** `Core/CommandDispatcher.hpp`; **MODIFY:** `Core/CommandContext.hpp` (remove `recorder`), `Core/SequenceExecution.hpp` (remove 4th `CommandRecorder *` param) | `None` | `Commands` + `executeSequence` callers |
| `KeymapSystem` | `Tier 3` | **MODIFY:** `KeymapManager.hpp` & `KeymapCommandBridge.hpp` to accept/store optional `commands::CommandDispatcher *` | `None` (`Commands` already linked) | `KeymapSystem` + `MainWindow` + `TriageSession_Widget` |
| `DataViews` & `WhiskerToolbox` | `Tier 3` | Replace `setCommandRecorder(CommandRecorder *)` across `BaseInspector` (8 subclasses), `GenericDataImport_Widget`, `GenericDataSaver_Widget`, `DataSynthesizerProperties_Widget`, `TriageSessionProperties_Widget`, and `CommandLogWidget` replay with `commands::CommandDispatcher *`; replace `DataImport_Widget`'s recorder pointer with `CommandDispatcher *` + `std::function<void()> on_export_load_config` | `None` | Widget registration & inspector TUs |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Commands/Core/CommandDispatcher.hpp
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "Commands/Core/SequenceExecution.hpp"

#include <functional>
#include <map>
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

    /// Register/unregister non-owning session observers (CommandRecorder,
    /// WorkspaceCommandObserver, future ActionJournal, or test guards).
    void addObserver(ICommandObserver * observer);
    void removeObserver(ICommandObserver * observer) noexcept;

    /// Access the underlying hub (e.g. for TriageSession::commit() or custom contexts).
    [[nodiscard]] ICommandObserver * observerHub() noexcept { return &_observer_hub; }

    /// Build a CommandContext pre-populated with data_manager, time_controller,
    /// runtime_variables ("current_frame", "current_time_key"), and observerHub().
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

// MODIFY: src/WhiskerToolbox/DataImport_Widget/DataImport_Widget.hpp
class DataImport_Widget : public QWidget, public DataFocusAware {
    Q_OBJECT
public:
    explicit DataImport_Widget(
            std::shared_ptr<DataImportWidgetState> state,
            std::shared_ptr<DataManager> data_manager,
            SelectionContext * selection_context,
            QWidget * parent = nullptr,
            commands::CommandDispatcher * dispatcher = nullptr,
            std::function<void()> on_export_load_config = {});

    void setCommandDispatcher(commands::CommandDispatcher * dispatcher);
};
```

#### 4. Alternatives Considered & Exit Gate
* **Alternatives Considered:**
  * *Selected:* Qt-free Tier-2 `CommandDispatcher` owned by `MainWindow` (or test fixtures) and injected into `KeymapManager` and widget registrations; `DataImport_Widget` receives an `on_export_load_config` callback delegating to `MainWindow::openExportLoadConfigDialog()`; `ctx.recorder` and the 4th `executeSequence` parameter are retired once all call sites move to `ctx.observer` / `CommandDispatcher`.
  * *Rejected:* Global singleton `CommandObserverHub` (breaks parallel multi-thread fuzzing with independent `DataManager` sessions); passing `CommandRecorder const *` alongside `CommandDispatcher *` into `DataImport_Widget` (keeps unnecessary coupling to `CommandRecorder` and duplicates dialog launch logic).
* **Exit Gate (`Phase C3`):** Hotkey-triggered commands via `KeymapCommandBridge` and `TriageSessionProperties_Widget` sequence slots appear immediately in `CommandRecorder` / `CommandLogWidget` and forward undoable `ICommand` handles to the undo sink; `CommandContext::recorder` and `setCommandRecorder` boilerplate across widgets are completely removed; all unit, widget, and end-to-end tests pass.

---

### Phase C4: Command Mutability Self-Classification, `WorkspaceCommandObserver`, & `JsonPipelineRunner` Telemetry (`Tier 2` + `Tier 3`)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Commands` (`Tier 2` — `src/Commands/Core/ICommand.hpp`, `CommandInfo.hpp`, `SequenceExecution.cpp`, `register_core_commands.cpp`, `ForEachKey.hpp/.cpp`, `SaveData.hpp`, `AdvanceFrame.hpp`):**
    * Each command self-classifies whether it mutates session data via `virtual bool ICommand::isMutating() const` (default `true`, fail-safe; overridden to `false` by read-only commands `SaveData` and `AdvanceFrame`; overridden by `ForEachKey` to return `std::ranges::any_of(_executed_commands, isMutating)`), mirrored in static `CommandInfo::is_mutating` metadata for UI pickers and future `CommandStack` / `ActionJournal` filtering.
    * `SequenceExecution.cpp` pairs `isMutating()` with two `O(1)` debug invariants: asserting `!cmd->isMutating()` implies `cmd_result.affected_keys.empty()` and `!cmd->isUndoable()`, and opening `CommandGuard` in read-only mode when `!cmd->isMutating()`.
  * **`DataManager` (`Tier 2` — `src/DataManager/Commands/MutationGuard.hpp/.cpp`, `src/DataManager/JsonPipeline/JsonPipelineRunner.hpp/.cpp`):**
    * Generalizes `MutationGuard`'s debug `thread_local` flag from `bool` to a 3-state scope (`OutsideCommand`, `InsideMutatingCommand`, `InsideReadOnlyCommand`): `OutsideCommand` retains the warning for legacy non-command UI paths, while `InsideReadOnlyCommand` fires a hard `assert` in debug builds if a declared read-only command calls a `DataManager` mutator (`setData`, `deleteData`, `reviseDataInPlace`, `reset`)—even when nested inside `ForEachKey`.
    * Adds `commands::ICommandObserver * m_command_observer = nullptr;` to `Neuralyzer::DataManagerPipeline::JsonPipelineOptions` (forward-declared in the public header; `DataManager` already links `PRIVATE Commands`), forwarded into both `executeCommands()` (`executeSequence`) and `executeSaves()` (`executeSingleCommand("SaveData", ...)`), covering both `runJsonPipeline()` and `runJsonPipelineFile()` with zero function-signature churn.
  * **`StateManagement` (`Tier 3` — `src/WhiskerToolbox/StateManagement/WorkspaceCommandObserver.hpp/.cpp`):**
    * Owns a thin `WorkspaceCommandObserver` (`final : public commands::ICommandObserver`) registered on `MainWindow`'s `CommandDispatcher` (and unregistered cleanly in `MainWindow::~MainWindow()`). Marks `WorkspaceManager` dirty on successful top-level (`info.nesting_depth == 0`) commands where `command.isMutating()` is `true`, and on successful top-level undos (`afterUndo`).
* **Non-Goals / Forbidden Knowledge:** `Commands` (`Tier 2`) and `DataManager` (`Tier 2`) remain unaware of `WorkspaceManager`, `.wtb` files, and `ActionJournal`. `WorkspaceCommandObserver` never maintains a hardcoded list of read-only command names.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Commands` | `Tier 2` | `Core/ICommand.hpp`: `virtual bool isMutating() const { return true; }`; `Core/CommandInfo.hpp`: `bool is_mutating = true;`; `SaveData.hpp`, `AdvanceFrame.hpp`, `ForEachKey.hpp`: override `isMutating()` | `None` | `Commands` + consumers |
| `DataManager` | `Tier 2` | `Commands/MutationGuard.hpp`: `explicit CommandGuard(bool allow_mutations = true)` + 3-state debug guard; `JsonPipeline/JsonPipelineRunner.hpp`: forward-declare `commands::ICommandObserver` and add `m_command_observer` to `JsonPipelineOptions` | `None` (`DataManager` already links `PRIVATE Commands`) | `DataManager` + `JsonPipelineRunner` callers |
| `StateManagement` | `Tier 3` | **ADD:** `StateManagement/WorkspaceCommandObserver.hpp` (`final : public commands::ICommandObserver`) wired in `MainWindow` | `+ PUBLIC Commands` (strictly downward `Tier 3 -> Tier 2`) | `StateManagement` + `MainWindow.cpp` |

* **DAG & Memory Check:** `Tier 3 (StateManagement) -> Tier 2 (Commands)` strictly downward; `0` `tests/` vocabulary in `src/`; `0 B` release-build overhead on `MutationGuard` and `0 B` per-element data-object impact.

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/Commands/Core/ICommand.hpp
namespace commands {
class ICommand {
public:
    /// Report whether this command mutates DataManager / session state.
    /// Defaults to true (fail-safe); read-only commands (SaveData, AdvanceFrame) return false,
    /// and composite commands (ForEachKey) report whether any executed sub-command mutated state.
    [[nodiscard]] virtual bool isMutating() const { return true; }
};
} // namespace commands

// MODIFY: src/Commands/Core/CommandInfo.hpp
namespace commands {
struct CommandInfo {
    // ... existing fields ...
    /// True if the command mutates DataManager / session state (mirrors ICommand::isMutating()).
    bool is_mutating = true;
};
} // namespace commands

// MODIFY: src/DataManager/Commands/MutationGuard.hpp
namespace commands {
#ifndef NDEBUG
class CommandGuard {
public:
    /// @param allow_mutations When false, DataManager mutators assert in debug builds.
    explicit CommandGuard(bool allow_mutations = true);
    ~CommandGuard();
    // ... non-copyable / non-movable ...
};
#else
class [[maybe_unused]] CommandGuard {
public:
    explicit CommandGuard(bool /*allow_mutations*/ = true) {}
};
#endif
} // namespace commands

// MODIFY: src/DataManager/JsonPipeline/JsonPipelineRunner.hpp
namespace commands {
class ICommandObserver;
} // namespace commands

namespace Neuralyzer::DataManagerPipeline {
struct JsonPipelineOptions {
    // ... existing fields ...
    /// Optional non-owning command lifecycle observer forwarded to command and save phases.
    commands::ICommandObserver * m_command_observer = nullptr;
};
} // namespace Neuralyzer::DataManagerPipeline

// NEW: src/WhiskerToolbox/StateManagement/WorkspaceCommandObserver.hpp
#include "Commands/Core/ICommandObserver.hpp"

namespace StateManagement {
class WorkspaceManager;

/// Marks WorkspaceManager dirty on successful top-level (nesting_depth == 0)
/// mutating commands and undos.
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
```

#### 4. Alternatives Considered & Exit Gate
* **Alternatives Considered:**
  * *Selected:* Command self-classification via `ICommand::isMutating()` + `CommandInfo::is_mutating`, enforced in debug builds by the 3-state `CommandGuard` and `O(1)` post-execution `assert`s in `SequenceExecution.cpp`; `m_command_observer` on `JsonPipelineOptions`.
  * *Rejected:* Hardcoded read-only command skip-list inside `WorkspaceCommandObserver` (splits command semantics out of `Commands` and silently rots when new read-only commands are added); relying solely on `!result.affected_keys.empty()` (cannot enforce read-only contracts during execution via `CommandGuard` and conflates no-op mutations with read-only commands); adding a new `executeJsonPipeline(...)` overload instead of extending `JsonPipelineOptions` (duplicates both `runJsonPipeline` and `runJsonPipelineFile`).
* **Exit Gate (`Phase C4`):** Executing any mutating command via widget, hotkey, or JSON replay marks `WorkspaceManager` dirty automatically without ad-hoc post-call hooks, while read-only `SaveData` and `AdvanceFrame` (and read-only `ForEachKey` loops) leave clean workspaces clean; a declared read-only command calling a `DataManager` mutator triggers the debug guard; attaching an `ICommandObserver` via `JsonPipelineOptions::m_command_observer` observes both `commands[]` and `saves[]` steps in `runJsonPipeline()` / `runJsonPipelineFile()`.

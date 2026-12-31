# Workspace JSON Config Loading (`JsonConfigLoading`) Refactoring Roadmap

> **Scope:** Tier-1 `DataObjects/*` (uniform 0-overhead `storageTimeBounds()` query across the 6 container roots), `CoreUtilities` (`loading_utils.hpp` cleanup), `DataManagerIO` (`IFormatLoader.hpp`, `CSVLoader.cpp`, `Point_Data_CSV.{hpp,cpp}`, optional `LoaderRegistry.cpp`), `DataManager` (`DataManager.{hpp,cpp}` `StorageTimeBounds` / `getStorageTimeBounds`, `utils/DerivedTimeFrame.{hpp,cpp}`, `IO/JsonConfigLoading.{hpp,cpp}`, `JsonPipeline/*`, `CMakeLists.txt`), `Commands` (`Core/VariableSubstitution.{hpp,cpp}`, `Core/Validation.{hpp,cpp}`, `Core/CommandContext.hpp`, `Core/SequenceExecution.{hpp,cpp}`, `Core/CommandDispatcher.{hpp,cpp}`, `IO/LoadData.{hpp,cpp}`, `IO/SaveData.cpp`, `IO/LoadConfigBuilder.{hpp,cpp}`, new `TimeFrame` commands), new Tier-2c `JsonPipeline` library (`src/JsonPipeline/`), `TransformsV2` (`register_transformsv2_commands.cpp`), `tools/static_analysis/check_architecture_layers.py`, `WhiskerToolbox` (`Main_Window/mainwindow.cpp`, `utils/DataLoadUtils.cpp`), `benchmark/adhoc/`, and `tests/`.  
> **Goal:** Eliminate all dead legacy-loader scaffolding in `JsonConfigLoading.cpp`, break the accidental `DataManager ↔ Commands` circular static-library link by moving workspace JSON loading strictly **above** `DataManager` and `Commands`, and lower legacy `"data": [...]` JSON configs into standard `commands::CommandSequenceDescriptor` execution (`DeclareTimeFrame`, `CreateLinearTimeFrame`, `LoadData`, `CreateMaxValueTimeFrame`, `CreateDerivedTimeFrame`) — yielding a single `LoaderRegistry → DataManager` code path, `MutationGuard` compliance, atomic undo/recording support, fail-fast CLI error reporting, and order-independent `TimeFrame` resolution.  
> **Prerequisites Completed:**  
> 1. `MediaData` → `MediaStorageWrapper` + `DM_DataType::Media` + `LoaderRegistry` migration ([media_storage_wrapper_roadmap.md](../../DataObjects/Media/media_storage_wrapper_roadmap.md)). All file-backed data types (including `MediaData` and `TimeFrame`) now load through `LoaderRegistry` and `commands::LoadData`.  
> 2. Tier-1 `ClockTicks` public-interface migrations across [`RaggedTimeSeries`](../../DataObjects/RaggedTimeSeries/RaggedStorage.qmd#physical-clockticks-interface--unbound-builder), [`DigitalTimeSeries`](../../DataObjects/DigitalTimeSeries/Digital_Interval_Series.qmd#physical-clockticks-public-surface-digitaleventseries--digitalintervalseries), and [`AnalogTimeSeries`](../../TimeFrame/temporal_gap_semantics.qmd#tier-1-temporal-container-clockticks-interface-summary). All 8 temporal container types now take physical `ClockTicks` / `ClockTicksInterval` on live query, range, view, and mutation APIs (with naked `TimeFrameIndex` mutators/queries privatized), leaving explicit storage-index seams (`getStoredEvent`, `getStoredInterval`, `TimeIndexStorage::getTimeFrameIndexAt`, `RaggedTimeSeries::elements`) strictly for persistence and clock synthesis.  
> **Synergy:** Deleting `JsonConfigLoading.cpp`'s bespoke `LoadedDataVariant` / `setData<T>` ladders eliminates another `DataTypeVariant` consumer ahead of [data_type_variant_refactor_roadmap.md](../data_type_variant_refactor_roadmap.md), and introducing uniform `T::storageTimeBounds()` + `DataManager::getStorageTimeBounds()` maps directly onto a single `ContainerOps::storage_time_bounds` function-pointer slot (eliminating 9-arm `DataObject` switches and keeping `CreateMaxValueTimeFrame` free of `DataObject` headers); consolidating `commands::normalizeJsonNumbers`, `"format": "linear"` (`CreateLinearTimeFrame`), general `"max_value"`, and `load_errors_out` directly implements the JSON/clock portion of [Diagnostics `Step 1.5a`](../../architecture/uncertainty_and_diagnostics_roadmap.md#step-15a-specification-headless-tutorial-cli--io-quick-wins-python---datamanagerpipelinerunner---parquetcsv), while enrolling all 4 new `TimeFrame` commands in `CommandFuzzCatalog` keeps [`ShadowOracle` v2](../../Entity/shadow_oracle_v2_roadmap.md) at 100% `CommandRegistry` completeness (`31 / 31` core commands).  
> **Related Code:** `src/DataManager/IO/JsonConfigLoading.{hpp,cpp}` · `src/DataManager/JsonPipeline/` · `src/DataManager/Commands/MutationGuard.hpp` · `src/DataManager/utils/DerivedTimeFrame.{hpp,cpp}` · `src/Commands/IO/LoadData.{hpp,cpp}` · `src/Commands/Core/SequenceExecution.{hpp,cpp}` · `src/Commands/Core/CommandDispatcher.{hpp,cpp}` · `src/WhiskerToolbox/Main_Window/mainwindow.cpp`

---

## 1. Codebase Audit & Root Causes

### 1.1 Why `DataManager` Currently Links `Commands` (Accidental Cycle)

Core `DataManager` **does not depend on `src/Commands` at all**:
- `#include "Commands/MutationGuard.hpp"` in `src/DataManager/DataManager.hpp:19` resolves to `src/DataManager/Commands/MutationGuard.hpp` (a debug-only thread-local guard owned inside `DataManager`).
- The **sole** reason `src/DataManager/CMakeLists.txt:268` links `Commands` is **`src/DataManager/JsonPipeline/`** (`JsonPipelineRunner.cpp`, `JsonPipelineValidator.cpp`, `JsonPipelineIO.cpp`) — a higher-level orchestrator that drives both `DataManager` and `Commands`, currently compiled inside the `DataManager` target.
- Outside `IO/JsonConfigLoading.cpp` and `JsonPipeline/JsonPipelineValidator.cpp`, `DataManager`'s only reference to `DataManagerIO` is a convenience `registerAllLoaders()` call in `DataManager::DataManager()` (`src/DataManager/DataManager.cpp:212`).
- `load_data_from_json_config(...)` is already a free function never called by core `DataManager`. Every production caller (`WhiskerToolbox`, `DataManagerPipelineRunner`, `test_data_manager`, `test_TransformsV2`, `benchmark/adhoc`) already sits above **both** `DataManager` and `Commands`. (And `TransformsV2` only includes `JsonPipelineRunner.hpp` for a single sub-pipeline validator hook that cleanly belongs in `Commands/Core/Validation.hpp`.)
- `DataManager::writeData` / `setData` calls `commands::warnIfOutsideCommand("setData")` (`DataManager.cpp:1074`), meaning `DataManager` already assumes mutations execute **inside `Commands`**.

### 1.2 Structural Redundancy in `src/DataManager/IO/JsonConfigLoading.cpp` (1,126 LOC)

| Location | Current Pattern | Why It Is Redundant / Obsolete |
| :--- | :--- | :--- |
| `tryRegistryThenLegacyLoad` (`L111–213`) | 8-arm `switch (data_type)` unwrapping `LoadedDataVariant` to call `dm->setData<T>()`; logs `"falling back to legacy loader"` on error | **Zero legacy loaders remain.** Every arm in `L880–1011` immediately logs failure on `false`. `commands::LoadData` (`src/Commands/IO/LoadData.cpp`) already performs registry loading, `std::visit` conversion, `writeData`, and `FileOriginRecord` registration with zero concrete `DataObject` headers. |
| `tryBatchLoadFromRegistry` (`L215–343`) | CSV-specific JSON pre-filters (`L235–249`) + duplicate 4-arm `switch` (`L282–338`) | `LoaderRegistry::tryLoadBatch` (`src/IO/core/LoaderRegistry.cpp:104–155`) and `commands::LoadData` (`LoadData.cpp:222–285`) already dispatch batch loading without CSV-specific pre-filters. `CSVLoader::loadBatch` inspects `all_columns`, `multi_file`, `identifier_column`, `label_column`, and `all_bodyparts` internally. |
| Main loop `switch (data_type)` (`L880–1011`) | 9-arm switch with bespoke `Media`, bespoke `dlc_csv`, batch+single, and single-only arms | All 9 `DM_DataType`s (plus file-backed `Time`) now load through `commands::LoadData` once legacy Media format inference runs during JSON normalization. |
| `DM_DataType::Media` branch (`L881–920`) | Bespoke `registry.tryLoad`, redundant `item.value("name", "media")`, manual `DataInfo` | Only the ~10-line legacy format inference (`"data_type": "video"/"images"` omitting `"format"`) and `saw_video_in_config` flag are Media-specific. `OpenCVFormatLoader` already accepts `"images"`. |
| `dlc_csv` bypass (`L14`, `L922–933`, `L1023`) | Direct `#include "IO/formats/CSV/points/Point_Data_CSV.hpp"` + `load_multiple_PointData_from_dlc` + `skip_base_key` hack | Only remaining concrete format header in `JsonConfigLoading.cpp`. `CSVLoader` already supports `("dlc_csv", DM_DataType::Points)` via `loadPointDataDLCBatch`. |
| Inline synthetic `TimeFrame` blocks (`L674–855`) | 180 lines of inline JSON parsing and loop arithmetic for `format: "derived"` and `format: "max_value"` | Both belong in first-class undoable `Commands` (`CreateDerivedTimeFrame`, `CreateMaxValueTimeFrame`, plus `CreateLinearTimeFrame`), with `CreateMaxValueTimeFrame` querying `DataManager::getStorageTimeBounds` + `createLinearTimeFrame` (`0` `DataObject` headers in `src/Commands/`). |
| Deferred `clock_mappings` (`L82–109`, `L597`, `L1013–1029`, `L1044–1051`) | Temporarily registers data on `"time"`, tracks a deferred map, patches via `dm->setTimeKey` after the loop | `DataManager::setTime(..., overwrite=true)` (`DataManager.cpp:401–420`) automatically updates `x->setTimeFrame(new_tf)` on every container already bound to `clock_id`. Pre-declaring synthetic/explicit clocks removes `clock_mappings` completely. |

### 1.3 Concrete Bugs & Pre-Existing Hazards to Fix During Migration

1. **Wrong `ContainerOrigin` on JSON-loaded containers (`JsonConfigLoading.cpp:132` et al.):** Calls `dm->setData<T>(...)` (`ContainerOrigin::ManualInMemory`) instead of `ContainerOrigin::LoadedFromFile` (which `commands::LoadData` already stamps at `LoadData.cpp:211`).
2. **Missing `FileOriginRecord` for file-loaded `TimeFrame`s (`JsonConfigLoading.cpp:196`):** Does not stamp `FileOriginRecord` on the clock's `EntityId` (which `commands::LoadData` already does at `LoadData.cpp:153–161`).
3. **Broken multi-channel `Spike2PythonFormatLoader` for `DigitalEvent` / `DigitalInterval` (`JsonConfigLoading.cpp:235–249`):** CSV-only pre-filters bail out of batch loading and drop all channels after the first.
4. **Silently dropped deferred clock bindings on `dlc_csv` (`JsonConfigLoading.cpp:922–933, 1023`):** Bypassing batch loading left `batch_loaded_keys` empty while `skip_base_key` skipped `name`.
5. **`rfl::Generic` integer-to-float (`0` → `0.0`) widening in `LoadData::execute` (`LoadData.cpp:80–91`) & `SaveData::execute` (`SaveData.cpp:102–115`), plus `INT64_MAX` UB in `LoadConfigBuilder.cpp:55`:** Both `LoadData::execute` and `SaveData::execute` parse `rfl::json::write(*_params.format_options)` without calling `commands::normalizeJsonNumbers(...)` (which already exists in `src/Commands/Core/VariableSubstitution.hpp:40`), causing strict integer validators (e.g., `CapnProtoFormatLoader.cpp:76–84`) and saver options to receive floats after any `CommandDescriptor` round-trip. Meanwhile, `LoadConfigBuilder.cpp:55`'s duplicate `normalizeJsonNumbers(nlohmann::json &)` compares `d <= static_cast<double>(INT64_MAX)` (which rounds *up* to $2^{63}$, causing UB on cast).
6. **Silent `source_timeframe`, relative-time exception, & out-of-bounds bugs in `DerivedTimeFrame.cpp`, plus `ClockTicks` `view()` / $O(N)$ allocation bugs in `max_value` (`JsonConfigLoading.cpp:794, 807`):**
   - Post-`ClockTicks` migration, `DigitalIntervalSeries::view()` and `DigitalEventSeries::view()` project through `_time_frame` into `ClockTicksInterval` / `ClockTicks` (asserting `_time_frame != nullptr` and emitting `ClockTicks(0)` on 0-frame stub clocks), whereas `AnalogTimeSeries::view()` remains index-space (`TimeValuePoint`) while `AnalogTimeSeries::viewInRange` yields `ClockTicksValuePoint`.
   - `DerivedTimeFrame.cpp:28–36` iterates `interval_series->view()` (mapping through `interval_series->getTimeFrame()` and ignoring `options.source_timeframe`!) instead of `interval_series->getStoredInterval(i)` + `options.source_timeframe->getTimeAtIndex(...)` like the event overload (`L64–66`). Meanwhile, the event overload calls `event_series->getStoredEvent(i)` **without** checking `!event_series->storesRelativeTimes()` — even though `DigitalEventSeries::getStoredEvent()` (`Digital_Event_Series.hpp:248–253`) throws `std::runtime_error` on relative-time series (violating Tier-2's no-exception contract). Furthermore, **neither** overload bounds-checks `stored_index` against `options.source_timeframe->getTotalFrameCount()` — and because `TimeFrame::getTimeAtIndex` (`TimeFrame.cpp:89–95`) prints to `std::cout` and returns `ClockTicks(0)` out of range, an empty/stub or too-short `source_timeframe` silently fabricates a corrupt `[0, 0, ...]` clock instead of failing cleanly.
   - Legacy `max_value` calls `digital_event->view()` (broken when `"time"` has 0 frames or when `digital_event` is bound to a non-identity clock!), calls `analog_series->getTimeSeries().back()` (which materializes an entire $O(N)$ `std::vector<TimeFrameIndex>` copy — hundreds of MB on dense/mmap recordings — instead of guarding `getNumSamples() > 0` and reading $O(1)$ `getTimeStorage()->getTimeFrameIndexAt(n - 1)`), builds `std::vector<int>` via `for (int i = ...; i <= static_cast<int>(max_index); ++i)` instead of `std::vector<ClockTicks>` (risking signed `int` overflow UB and unbounded allocation), ignores `DigitalIntervalSeries` and `PointData` / spatial `RaggedTimeSeries` sources, and lacks a zero-file declarative `"format": "linear"` clock (`t_k = start_tick + k * step_ticks`) for headless CLI pipelines ([Diagnostics `Step 1.5a`](../../architecture/uncertainty_and_diagnostics_roadmap.md#step-15a-specification-headless-tutorial-cli--io-quick-wins-python---datamanagerpipelinerunner---parquetcsv)).
7. **Broken wildcard `*` glob resolution in `processFilePath` (`JsonConfigLoading.cpp:346–374`) & `{loop}` / glob path handling in `JsonPipelineResolver` / `JsonPipelineIO`:** `processFilePath` converts relative paths to `std::regex` *before* joining `base_path`, only scans `base` (breaking subdirectory globs like `"Points/*.csv"`), leaves regex metacharacters and Windows `\` unescaped (throwing `std::regex_error`), throws `filesystem_error` on missing dirs, and returns non-deterministic `directory_iterator` order. Meanwhile, `JsonPipelineResolver::resolvePipelinePaths` (`JsonPipelineResolver.cpp:379–395`) bakes `base_path` onto `data[].filepath` *before* `expandDataArrayLoops` (corrupting leading `{loop_var}` placeholders that expand to absolute paths, and skipping `"derived"` at `L388` while omitting `"max_value"`), and `describeJsonPipelineIO` (`JsonPipelineIO.cpp:167`) records `*`/`?` glob paths in concrete `m_inputs` with `m_dynamic_io = false`.
8. **Partial-failure undo, failed-command retention, & missing undo-suppression policy in `SequenceExecution` / `CommandDispatcher` (`SequenceExecution.cpp:221–231`, `CommandDispatcher.cpp:68–79`):** Under `stop_on_error = false`, `SequenceExecution` pushes failed `ICommand` instances onto `executed_commands` and sets `seq_result.result.success = false`; `CommandDispatcher` checks `if (seq_result.result.success && _undo_sink)` and drops *all* successfully executed undoable commands (or would try to undo failed ones if forwarded), and lacks a 3-state `SequenceUndoPolicy` (`PerCommand`, `AtomicComposite`, `Suppress`) to distinguish interactive composite undo from non-interactive workspace restore.
9. **`DataManager::removeTime` (`DataManager.cpp:474–490`):** Does not call `_notifyObservers()`. *(Note: `LoadData.test.cpp:424–438` intentionally tests `load_tf.undo(ctx)` while a data key is still bound to that clock, so keeping `removeTime` permissive while checking live container refs specifically in `DeclareTimeFrame::undo()` preserves existing `LoadData` tests.)*
10. **Null `"time"` dereference (`JsonConfigLoading.cpp:1089` & `mainwindow.cpp:790–796`)** and **dead `displayOptions().has<T>(key_q)` color bug (`mainwindow.cpp:755–771`):** `processLoadedData` checks `PointData || MaskData || LineData`, but line 764 only handles `LineDisplayOptions` *and* guards on `media_state->displayOptions().has<LineDisplayOptions>(key_q)`. Because `MediaWidgetState` / `Media_Window::add*DataToScene` (`Media_Window.cpp:253–271`) only creates `DisplayOptionsRegistry` entries lazily when a user enables a feature checkbox, `has<T>(key_q)` is **`false` for all newly loaded keys** (silently dropping explicit JSON `"color"` for Lines, Points, and Masks alike unless a default `T` with `is_visible = false` is inserted).
11. **GUI drift, observer side-effects, & dead plumbing:**
    - `MainWindow` workspace restore/recovery/recent-workspaces (`mainwindow.cpp:1294, 1438, 1541`) replays `"json_config"` entries via legacy `loadDataAndBroadcastConfig` even though `_loadJSONFromFile` (`L718`) also records `"commands": [...]` JSONs under `"json_config"`. Because `_command_dispatcher` permanently notifies `_command_recorder` and `_workspace_command_observer` (`mainwindow.cpp:148–149`), unified non-interactive replay must also suppress `recordJsonConfigLoad`, clear `_command_recorder` before workspace replay, and preserve clean `markRestored` dirty-flag state.
    - `MainWindow::_loadJSONFromFile` (`L681–723`) skips `ensureDefaultTimeFrameFallback` and `loadData()` media refresh on `"commands"`-only configs.
    - `DataLoadUtils.cpp:67–170` writes a `QTemporaryFile` instead of calling the in-memory `nlohmann::json` overload, and `L98` rejects object-root configs (`{"clocks": ..., "loops": ..., "data": ...}`) in `BatchProcessingState`.
    - `EditorRegistry::applyDataDisplayConfig` (`EditorRegistry.hpp:524`) has **zero connected slots** across the repository, and `change_image_size_json` in Tier-0 `src/CoreUtilities/include/CoreUtilities/loading_utils.hpp:30–52` uses bitwise `&` and passes `-1` dimensions when only one `scaled_*` field is set (its sole remaining caller is `Point_Data_CSV.cpp:350`).
12. **Post-`ClockTicks` ordering bug between V1 `"transformations"` and `ensureDefaultTimeFrameFallback` (`JsonConfigLoading.cpp:1057–1088`):** `JsonConfigLoading.cpp` executes V1 `TransformPipeline` (`L1057`) *before* `ensureDefaultTimeFrameFallback(*dm)` (`L1088`). Now that live container range/point queries and mutators (`AnalogTimeSeries::getTimeValueSpanInRange`, `Digital*Series::viewInRange`, `RaggedTimeSeries::getAtTime(ClockTicks)`, etc.) resolve `ClockTicks` through `_time_frame` and return `std::nullopt` / empty whenever a bound `_time_frame` has `0` frames, any config that relies on `MediaData` (video/images) rather than an explicit `"time"` entry to populate `"time"` enters V1 `"transformations"` with a 0-frame `"time"` clock and silently yields empty transform outputs unless `ensureDefaultTimeFrameFallback(*dm)` runs **after `validateDeclaredClocks` and before `runV1Transformations`**.

---

## 2. Locked-In Design Decisions

1. **Strict Acyclic Tier-2 Layering (No `TransformsV2 → JsonPipeline` Inversion):**
   ```
   Tier 1:   TimeFrame, Entity, DataObjects/*
                  ▲
   Tier 2a:  DataManager (pure store, EntityRegistry, MutationGuard, DerivedTimeFrame — ZERO Commands)
             DataManagerIO (LoaderRegistry + format plugins — ZERO DataManager)
                  ▲                       ▲
                  └───────────┬───────────┘
   Tier 2b:  Commands (LoadData, SaveData, DeclareTimeFrame, CreateLinearTimeFrame,
                       CreateDerivedTimeFrame, CreateMaxValueTimeFrame, UpsampleTimeFrame,
                       CommandDispatcher, LoadConfigBuilder, Validation + SubPipelineValidationHook)
                  ▲
        ┌─────────┴──────────┐
   Tier 2b/c: TransformsV2   JsonPipeline (JsonConfigCompiler, JsonConfigLoading,
              (registers     JsonDataLoadExpansion, JsonPipelineRunner,
               validator      JsonPipelineValidator, JsonPipelineIO)
               in Commands)         ▲
                                    │
   Tier 3:                    WhiskerToolbox GUI (MainWindow, DataLoadUtils, DataImport_Widget)
   ```
   - `DataManager` deletes `target_link_libraries(DataManager PRIVATE Commands)`.
   - Moving the tiny `TransformsV2SubPipelineValidator` `std::function` hook into `src/Commands/Core/Validation.hpp` (which both `TransformsV2` and `JsonPipeline` already link) gives **`TransformsV2` zero dependency on `JsonPipeline`** — eliminating the Tier-2b → Tier-2c inversion and avoiding macOS `-force_load` private-link failures on `TransformsV2` consumers.
   - `src/JsonPipeline/` keeps `namespace Neuralyzer::DataManagerPipeline` for source compatibility with `JsonPipelineRunner` callers, and exposes **only** `$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>` as `PUBLIC` (`${CMAKE_CURRENT_SOURCE_DIR}` `PRIVATE`) so external `#include`s must be written `"JsonPipeline/..."` and are deterministically checked by `check_architecture_layers.py`.

2. **Safe Stub Pre-Declaration + 3-State `SequenceUndoPolicy` (Safe Under Partial Failures):**
   - **Never emit `DeclareTimeFrame` for `file_time` or `"format": "linear"` entries.** Both `LoadData(Time)` and `CreateLinearTimeFrame` have zero upstream container dependencies and already execute *before* `LoadData(data)`; stubbing them would make `undo()` snapshot a 0-frame stub and leave zombie stubs on invalid/missing entries.
   - Emit `DeclareTimeFrame` **only** for: (a) explicit `"clocks"` entries (`reject_if_populated = true`), and (b) `synthetic_time` outputs (`max_value` / `derived`) referenced by data entries and not already in `"clocks"` (`reject_if_populated = false`).
   - **`DeclareTimeFrame::execute()` no-op contract & post-load stub check:**
     - When `ctx.data_manager->hasTime(time_key)` is already `true`: if `reject_if_populated` is `true` and `getTotalFrameCount() > 0`, fail with an error; otherwise **leave the existing `TimeFrame` untouched with `_created_stub = false`** (never overwriting a populated clock with an empty stub before `Create*TimeFrame` snapshots `_previous_tf`!).
     - Post-execution validation checks **both** `plan.explicit_clocks` (aborting before V1 transforms if unpopulated, matching existing `test_default_timeframe_fallback.test.cpp:290–314`) **and** `plan.auto_declared_clocks` (logging an error diagnostic if any auto-declared synthetic clock remains at 0 frames because an upstream command failed under `stop_on_error = false`).
   - **0-Frame Stub `TimeFrame` ↔ `ClockTicks` Resolution Invariant:**
     - Post-`ClockTicks` migration, unbound containers (`_time_frame == nullptr`) fall back 1:1 (`TimeFrameIndex{ticks.getValue()}`), **whereas containers bound in `DataManager` (`_time_frame != nullptr`) to a 0-frame `TimeFrame` (`DeclareTimeFrame` stub or unpopulated `"time"`) return `std::nullopt` / empty on all `ClockTicks` queries and live mutators** (`TimeFrame::resolveIndexAtTime` / `_resolveClockTicksRange`).
     - Pre-declaring 0-frame `DeclareTimeFrame` stubs remains completely safe because our compiled stage order upholds four strict invariants: (1) all `IFormatLoader` plugins construct containers **unbound** in storage `TimeFrameIndex` space (`Derived::builder()`, bulk `std::vector<TimeFrameIndex>` / `std::vector<TimeFrameInterval>` ctors, `AnalogTimeSeries` ctors) before `LoadData` binds the 0-frame stub `TimeFrame`; (2) follow-up `ChangeImageSize` mutates SoA spatial geometry directly (`changeImageSize` / `setImageSize`) with zero `ClockTicks` queries; (3) `CreateMaxValueTimeFrame` and `CreateDerivedTimeFrame` read only explicit storage-index seams (`DataManager::getStorageTimeBounds` -> `T::storageTimeBounds()`, `getStoredEvent`, `getStoredInterval`) and overwrite every stub via `DataManager::setTime(..., overwrite=true)` (propagating the populated `TimeFrame` to all bound containers); and (4) `validateDeclaredClocks` + `ensureDefaultTimeFrameFallback` execute **before** V1 `transformations` and `JsonPipelineRunner`'s `commands[]` phase, guaranteeing every declared, synthetic, and media-fallback clock is populated before any `ClockTicks` transform or command runs.
   - **Fix `SequenceExecution` + 3-state `SequenceUndoPolicy` in `CommandDispatcher`:**
     - In `SequenceExecution.cpp`, push a command onto `seq_result.executed_commands` **only when `cmd_result.success` is `true`** (never push failed commands that cannot be undone!).
     - In `CommandDispatcher::dispatchSequence(..., SequenceUndoPolicy undo_policy = SequenceUndoPolicy::PerCommand)`:
       - `PerCommand` (default): preserves existing per-command `_undo_sink` forwarding when `seq_result.result.success` is `true`.
       - `AtomicComposite` (interactive JSON loads): wraps all undoable commands from `executed_commands` into one LIFO `CompositeUndoCommand` and forwards it to `_undo_sink` whenever `!undoable_cmds.empty()` — **even when `stop_on_error == false` encountered skipped/failed entries**!
       - `Suppress` (**Open Workspace**, **Crash Recovery**, and **Recent Workspaces** at `mainwindow.cpp:1294, 1438, 1541`): never forwards commands to `_undo_sink` (unlike a boolean `false`, which would push N individual commands!).
   - **Guard `DeclareTimeFrame::undo()` + full undo snapshots & multi-input `ProvenanceDag` lineage:**
     - `DeclareTimeFrame::undo()` is a no-op when `!_created_stub`, and refuses with an error if any live container still references `_declared_clock_id` before calling `removeTime(_declared_clock_id)`.
     - `CreateDerivedTimeFrame` and `CreateMaxValueTimeFrame` store `_output_clock_id`, `_previous_tf`, `_previous_origin`, and `_previous_file_origin` (mirroring `LoadData.hpp:72–77`) and commit `ProvenanceDag` `OpNode`s with `ContainerOrigin::Derived`: `CreateDerivedTimeFrame` records **2** `OpInputEdge`s (`OpInputKind::TimeFrameClock` for `source_time_key` + `OpInputKind::DataContainer` for `source_series_key`), and `CreateMaxValueTimeFrame` records **1** `OpInputKind::DataContainer` `OpInputEdge` (`source_data_key`).

3. **Exact Normalization, Whole-Root Single-Pass Substitution, Missing-File / Fail-Fast Reporting, Globs, & Cancellation:**
   - **Consolidate `normalizeJsonNumbers` in `Commands/Core/VariableSubstitution.{hpp,cpp}`:** Add `void normalizeJsonNumbers(nlohmann::json & root)` alongside existing `std::string normalizeJsonNumbers(std::string const &)` (using strict `d < 9223372036854775808.0` to avoid `INT64_MAX` double-rounding UB), call `normalizeJsonNumbers(config)` in **both** `LoadData::execute` and `SaveData::execute` on `format_options` (and make it available to `RunTransformsV2Pipeline::inline_pipeline` and `BuildTensorDesign::inline_design` in `Diagnostics Step 1.5a`), and delete `LoadConfigBuilder.cpp`'s private duplicate.
   - **Whole-root single `${variable}` substitution pass (covering `"python"`, `"clocks"`, `"loops"`, `"data"`, and V1 `"transformations"`):**
     - `CompileJsonConfigOptions` exposes `bool resolve_variables{true}` and `bool allow_env_fallback{true}`.
     - When `resolve_variables == true` (standalone `load_data_from_json_config` / GUI), `JsonConfigCompiler` runs `resolveJsonPipeline` across the **entire root JSON** (with `m_base_path = ""`, `m_fail_on_missing_vars = false`, `m_allow_env_fallback = options.allow_env_fallback`) *before* extracting `plan.python_config`, `"clocks"`, `"loops"` → `expandDataArrayLoops`, `"data"`, and V1 `"transformations"` (preserving `transformations.metadata.variables` local precedence and `${var}` inside `"python"` as tested in `JsonPipelineRunner.test.cpp:996–1025`), leaving `command_sequence.variables = std::nullopt`. `load_data_from_json_config` then invokes the Python configurator on `plan.python_config` *before* `executeSequence`.
     - When called from `JsonPipelineRunner` (which already ran `resolveJsonPipeline` with the caller's `m_allow_env_fallback` and `m_fail_on_missing_vars`), pass `resolve_variables = false` so unresolved variables are never leaked to `std::getenv` and literal `${...}` values are never double-substituted.
     - Fix `JsonPipelineResolver::resolvePipelinePaths` to skip `data[].filepath` strings containing `{...}` brace loop placeholders (resolved after loop expansion instead) and skip `format == "max_value"` and `format == "linear"` alongside `"derived"`; update `describeJsonPipelineIO` to classify `*`/`?` glob paths under `m_dynamic_patterns` (`m_dynamic_io = true`).
   - **Skip missing files at compile time when `probe_filesystem == true`, while reporting `load_errors_out` for fail-fast CLI pipelines:** Because `CSVLoader` for `PointData`/`LineData`/`MaskData` returns an empty container (`success = true`) for non-existent paths (`LoadData.test.cpp:209–231`), `resolveEntryFilePath` MUST check `std::filesystem::exists(full_path, ec)`, record a diagnostic in `CompiledJsonLoadPlan::non_fatal_errors`, and omit missing entries rather than emitting ghost `LoadData` commands. `load_data_from_json_config` exposes optional `std::vector<std::string> * load_errors_out = nullptr` collecting compile skips, command failures, and unpopulated-clock errors — keeping interactive GUI workspace loads resilient (`stop_on_error = false`) while `JsonPipelineRunner` fails fast in `JsonPipelinePhase::LoadAndTransform` when `options.m_stop_on_error` is `true` ([Diagnostics `Step 1.5a`](../../architecture/uncertainty_and_diagnostics_roadmap.md#step-15a-specification-headless-tutorial-cli--io-quick-wins-python---datamanagerpipelinerunner---parquetcsv)).
   - **Deterministic, exception-free glob matching:** Join relative path with `base_path` first, split `(parent_dir, filename_pattern)`, match `*`/`?` directly without `std::regex`, iterate with `std::error_code`, and sort matches lexicographically.
   - **Call `commands::register_core_commands()` at entry of `load_data_from_json_config`** so standalone callers (benchmarks, tests without `RegisterCommandsListener`) never hit `"Unknown command 'LoadData'"`.
   - **First-class cancellation in `SequenceExecution`:** Add `std::function<bool()> should_cancel;` to `CommandContext` (checked before each command in `SequenceExecution.cpp`) so `JsonLoadProgressCallback` returning `false` cleanly aborts mid-sequence.

4. **Confirmed Batch Naming, `DataInfo` Filtering/Color, & Image Rescaling Policies:**
   - **1-file `multi_file` & 1-bodypart `dlc_csv` suffixing (confirmed test contract):** `digital_event_csv_integration.test.cpp:553–575` asserts a 1-file `multi_file` directory registers as `"spikes_0"`. Add `bool always_suffix_keys = false;` to `BatchLoadResult` (`src/IO/core/IFormatLoader.hpp`), set `true` by `CSVLoader`'s multi-file directory and `all_bodyparts` DLC batch loaders. `LoadData.cpp:231` checks `!batch.always_suffix_keys && batch.results.size() == 1 && batch.results[0].name != "__tensor__"`.
   - **Tensor-backed binary analog (`__tensor__`):** Add optional `std::optional<std::string> tensor_key;` on `LoadDataParams` (defaulting to `data_key + "_tensor"` when absent or empty, preserving `LoadData.test.cpp:473`; `JsonConfigCompiler` sets `tensor_key = name` **only** when `use_tensor_backed == true` for `analog_binary_tensor_backed.test.cpp:370` so ordinary binary analog loads stay free of extra JSON fields), marked `is_hidden = true` in `CommandUIHints.hpp`.
   - **Spatial rescaling (`scaled_width` / `scaled_height`):**
     - For single-key spatial entries specifying positive `scaled_width` and `scaled_height`, `JsonConfigCompiler` strips `scaled_width`/`scaled_height` from `format_options` and emits a follow-up `ChangeImageSize` command **including `original_width` / `original_height` populated from `width`/`image_width` and `height`/`image_height`** (ensuring formats like HDF5 that do not stamp `ImageSize` during `LoadData` still rescale coordinates rather than merely setting canvas metadata).
     - For `dlc_csv` (**Locked-In Policy:** retire `scaled_width`/`scaled_height` on legacy JSON `dlc_csv` entries): keep `DLCPointLoadFormat` uniform with all other spatial loaders (`width`/`height` canvas dimensions only, avoiding duplicate scaling controls above `Scaling_Widget` in `GenericDataImport_Widget`; `git grep` confirms zero JSON tests or docs use `scaled_width`/`scaled_height` on `dlc_csv`).
   - **`DataInfo` projection & progress filtering:**
     - Preserve `color = ""` when `"color"` is omitted (replacing legacy hardcoded `"0000FF"`/`"#0000FF"` defaults so `Media_Window` auto-color assignment works uniformly across all spatial types). Key explicit colors by **command index** (`std::map<std::size_t, std::string>`).
     - The internal `ICommandObserver` (`afterExecute`) in `load_data_from_json_config` emits `DataInfo` **only** for `LoadData` commands whose `data_type != Time` (never for `DeclareTimeFrame`, `LoadData(TimeFrame)`, `Create*TimeFrame`, or follow-up `ChangeImageSize`), querying live `dm->getType(key)` per `affected_key` (and `MediaData::getMediaType()` to emit `"ImageData"` vs. `"VideoData"`, while accurately distinguishing `TensorData` vs. `AnalogTimeSeries` keys on tensor-backed loads). *(Intentional improvement: non-spatial `LoadData` entries such as `AnalogTimeSeries`, `Digital*`, and `TensorData` are now also reflected in `DataInfo` / `JsonPipelineResult::m_loaded_data`.)* It increments `JsonLoadProgressCallback`'s counter only for user-visible entries (`LoadData` + `Create*TimeFrame`, excluding internal `DeclareTimeFrame` and `ChangeImageSize`).
   - **Preserve `JsonPipelineOptions::m_command_observer` scope:** Keep `m_command_observer` scoped to explicit `commands[]` + `saves[]` (do not forward into internal `load_data_from_json_config`) so `JsonPipelineRunner.test.cpp:1541–1574` remains green.

---

## 3. Architecture Specification (Parnas + LLVM + Google Style)

### 3.1 Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

- **Tier-1 `DataObjects/*` (`Tier 1` — 6 container roots covering all 9 `DM_DataType`s):**
  - **Owns:** One uniform read-only storage-extent query `[[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const;` (`0 B` added, `0` new dependencies — every Tier-1 container already includes `TimeFrame/interval_data.hpp`). Each container encapsulates its own internal storage representation (`RaggedTimeSeries` `_storage.timeRanges()` covering `PointData`/`LineData`/`MaskData`/`RaggedAnalogTimeSeries`; `AnalogTimeSeries` `_time_storage`; `DigitalEventSeries` `!storesRelativeTimes()`; `DigitalIntervalSeries` `Disjoint` vs. `Overlapping` `_prefix_max_end`; `MediaData` `getTotalFrameCount()`; `TensorData` exhaustive `RowDescriptor` `TimeFrameIndex`/`Interval` vs. `std::nullopt` on `Ordinal`/`EntityId`).
- **`DataManagerIO` (`Tier 2a` — `src/IO/`):**
  - **Owns:** Format-plugin loaders, `LoaderRegistry`, and `BatchLoadResult` (`always_suffix_keys`).
  - **Non-Goals:** Never depends on `DataManager` or `Commands`.
- **`DataManager` (`Tier 2a` — `src/DataManager/`):**
  - **Owns:** In-memory payload/clock residency, `EntityRegistry` coordination, `MutationGuard`, `StorageTimeBounds` + branchless `getStorageTimeBounds(EntityId / std::string_view)` (pairing `TimeFrameInterval index_bounds` with `std::shared_ptr<TimeFrame> time_frame` so naked `TimeFrameIndex` values never cross `DataManager` boundaries), and pure in-memory `DerivedTimeFrame.{hpp,cpp}` builders (`createDerivedTimeFrame`, `createUpsampledTimeFrame`, `createLinearTimeFrame`).
  - **Design Secret:** Live container/clock storage and automatic `TimeFrame` propagation on `setTime(..., overwrite=true)`.
  - **Non-Goals / Forbidden Knowledge:** Zero dependency on `Commands`, `JsonPipeline`, or workspace JSON schemas. (Phase 3b optionally removes `DataManagerIO` via lazy self-registration in `LoaderRegistry::getInstance()`.)
- **`Commands` (`Tier 2b` — `src/Commands/`):**
  - **Owns:** All atomic/composite undoable session mutations (`LoadData`, `SaveData`, `DeclareTimeFrame`, `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, `CreateMaxValueTimeFrame`, plus non-undoable `UpsampleTimeFrame`), `VariableSubstitution` + `normalizeJsonNumbers`, `CommandDispatcher` (`SequenceUndoPolicy`), `SequenceExecution` (`should_cancel`), `Validation` + `TransformsV2SubPipelineValidator` hook, and `LoadConfigBuilder`.
  - **Design Secret:** How `LoaderRegistry::tryLoadBatch` results write into `DataManager` with normalized JSON numbers, `ContainerOrigin::LoadedFromFile`, `FileOriginRecord`, `MutationGuard`, `ProvenanceDag` `OpNode`s, and undo snapshots.
  - **Non-Goals / Forbidden Knowledge:** Zero knowledge of legacy `"data": [...]` JSON envelopes, `"loops"` expansion, wildcard `*` globs, legacy `"data_type": "video"/"images"` format inference, `DataInfo`, or V1 `TransformPipeline`.
- **`JsonPipeline` (`Tier 2c` — `src/JsonPipeline/`, `namespace Neuralyzer::DataManagerPipeline`):**
  - **Owns:** `JsonConfigCompiler`, `JsonConfigLoading` compatibility facade + `ensureDefaultTimeFrameFallback`, `JsonDataLoadExpansion`, and `JsonPipelineRunner` / `JsonPipelineValidator` / `JsonPipelineIO`.
  - **Design Secret:** How legacy array/object workspace JSON schemas normalize, resolve typed variables, expand loops, match globs, topologically order synthetic clocks, and compile onto `Commands`.
  - **Non-Goals / Forbidden Knowledge:** Zero direct `LoaderRegistry::tryLoad`/`tryLoadBatch` calls (validation calls `validateLoadConfig` only), zero concrete format-plugin headers (`Point_Data_CSV.hpp`), zero `dm->setData<T>` calls, and zero Qt6 dependencies.
- **`WhiskerToolbox` (`Tier 3` — `src/WhiskerToolbox/`):**
  - **Owns:** Unified `MainWindow` JSON load/restore helper routing both `"data"` and `"commands"` configs through `_command_dispatcher` + `ProgressCommandObserver` + V1 transform fallback + `ensureDefaultTimeFrameFallback` + fixed `Point/Mask/Line` color display application, and in-memory `DataLoadUtils`.
- **Explicit Non-Goals (Untouched Layers):**
  - **Tier 0 (`DataTypeEnum`, `DataTypeTraits`, `TimeFrame`, `ParameterSchema`, …) & Tier 1 `Entity`:** Zero new types, fields, or upward concepts (`0 B` overhead; `TimeFrame` stays 100% untouched); the only Tier-0 touch is optionally deleting dead buggy `change_image_size_json` from `CoreUtilities/include/CoreUtilities/loading_utils.hpp` in Phase 4 once `load_multiple_PointData_from_dlc` is removed.
  - **V1 `TransformPipeline` deletion:** Out of scope; isolated behind `runV1Transformations` inside `JsonPipeline` until V1 transforms are retired.

### 3.2 Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| Tier-0 libs (`DataTypeEnum`, `TimeFrame`, `ParameterSchema`, `CoreUtilities`, …) | `0` | `None` added (**Phase 4 opt:** delete dead `change_image_size_json` from `CoreUtilities/include/CoreUtilities/loading_utils.hpp`) | `None` | **0 files** (Phases 1–3) |
| Tier-1 `DataObjects/*` (`RaggedTimeSeries`, `AnalogTimeSeries`, `DigitalTimeSeries`, `MediaData`, `TensorData`) | `1` | **Phase 1a:** `[[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const;` on the 6 container roots (`0 B` overhead, `0` new includes; `Entity` untouched) | `None` | Tier-1 container consumers (Phase 1a only) |
| `DataManagerIO` (`src/IO`) | `2a` | **Phase 1b:** `core/IFormatLoader.hpp` adds `bool always_suffix_keys = false;` on `BatchLoadResult`. **Phase 3b (opt):** `LoaderRegistry::getInstance()` lazy-registers loaders directly. **Phase 4 (opt):** remove `load_multiple_PointData_from_dlc` from `Point_Data_CSV.{hpp,cpp}`. | `None` | `DataManagerIO` + `Commands` (Phase 1b) |
| `DataManager` (`src/DataManager`) | `2a` | **Phase 1a:** `DataManager.hpp` adds `StorageTimeBounds` + `getStorageTimeBounds(EntityId / std::string_view)` (3-line `std::visit` in `DataManager.cpp`, later 1 slot in `ContainerOps`); `utils/DerivedTimeFrame.hpp` adds `LinearTimeFrameOptions` + `createLinearTimeFrame(...)` (`0` new `DataObject` forward decls!), fixes `createDerivedTimeFrame(Intervals)` (`getStoredInterval` + `source_timeframe`), guards `!event_series->storesRelativeTimes()`, and bounds-checks `stored_index`; `DataManager::removeTime` notifies observers. **Phase 3:** moves `IO/JsonConfigLoading.*`, `utils/JsonDataLoadExpansion.*`, and `JsonPipeline/*` out to `JsonPipeline`. | **Phase 3:** `- Commands` *(breaks cycle!)*; **Phase 3b (opt):** `- DataManagerIO` | `DataManager` in Phase 1a & Phase 3 |
| `Commands` (`src/Commands`) | `2b` | **Phase 1:** `Core/VariableSubstitution.hpp` adds `normalizeJsonNumbers(nlohmann::json &)` (used in `LoadData.cpp`, `SaveData.cpp`, `LoadConfigBuilder.cpp`); `Core/Validation.hpp` hosts `SubPipelineValidationResult` / `setTransformsV2SubPipelineValidator` hook; `Core/CommandContext.hpp` adds `should_cancel`; `Core/CommandDispatcher.hpp` adds `SequenceUndoPolicy`; `IO/LoadData.hpp` adds optional `tensor_key`; add `DeclareTimeFrame.hpp`, `CreateLinearTimeFrame.hpp`, `CreateDerivedTimeFrame.hpp`, `CreateMaxValueTimeFrame.hpp`. | `None` (`DataManager`, `DataManagerIO` already linked) | `Commands` + downstream command tests |
| `TransformsV2` (`src/TransformsV2`) | `2b` | `None` (`register_transformsv2_commands.cpp` includes `Commands/Core/Validation.hpp` instead of `JsonPipelineRunner.hpp`) | `None` (**zero** dependency on `JsonPipeline`!) | Single `.cpp` TU |
| `JsonPipeline` *(NEW in Phase 3, `src/JsonPipeline/`)* | `2c` | Owns `JsonConfigCompiler.hpp`, `JsonConfigLoading.hpp`, `JsonDataLoadExpansion.hpp`, `JsonPipelineRunner.hpp` (no `<rfl/json.hpp>` in public headers; `PUBLIC` include dir is `$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>` only so external includes use `"JsonPipeline/..."`). | `+ PUBLIC DataManager, Commands, nlohmann_json; PRIVATE DataManagerIO, reflectcpp, spdlog` | Leaf Tier-2 orchestrator; linked by ~7 targets below |
| `DataManagerPipelineRunner` (`src/DataManagerPipelineRunner`) | `2` | `None` | **Phase 3:** `+ PRIVATE JsonPipeline` | Leaf CLI executable |
| `WhiskerToolbox` (`src/WhiskerToolbox`) | `3` | `None` (`.cpp` edits in `Main_Window/mainwindow.cpp`, `utils/DataLoadUtils.cpp`, `Spike2LoaderRegistration.cpp`) | **Phase 3:** `+ PRIVATE JsonPipeline` | Leaf GUI TUs |
| `benchmark/adhoc` | `Bench` | `None` (`tensor_car_memory_profile.cpp` include path update) | **Phase 3:** `+ PRIVATE JsonPipeline` | Single benchmark target |
| `tests/*` | `Test` | New tests for `DeclareTimeFrame`, `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, `CreateMaxValueTimeFrame` (+ `CommandFuzzCatalog` & `RegistryCommandFuzzer.test.cpp` `31 / 31` core enrollment in `test_entity_state_machine`), `LoadData`/`SaveData` normalization & `always_suffix_keys`, `JsonConfigCompiler`, `SequenceUndoPolicy` (incl. partial failure & `Suppress`), `load_errors_out` fail-fast `JsonPipelineRunner` handling, C++ mock multi-channel non-CSV `DigitalEvent`/`DigitalInterval` JSON batch loader in `test_data_manager`, and `test_default_timeframe_fallback.test.cpp`. | **Phase 3:** `+ PRIVATE JsonPipeline` on `test_data_manager`, `test_TransformsV2`, `fuzz_json_pipeline_resolver`, `EndToEndIORecordReplay`, `ExportLoadConfigDialog` (and `test_spike2_python_loader` if adding JSON-level SonPy test) | Test targets only |
| `tools/static_analysis/check_architecture_layers.py` | `Tool` | **Phase 3:** register `"JsonPipeline": 2` in `CMAKE_TARGET_TIERS` and `"JsonPipeline/"` in `tier2_roots`. | N/A | Static analysis gate |

**Layering & Hygiene Verification:**
1. Strict downward DAG restored (`Tier 3 → Tier 2c (JsonPipeline) → Tier 2b (Commands) → Tier 2a (DataManager, DataManagerIO) → Tier 1 → Tier 0`); **eliminates** the `DataManager ↔ Commands` circular link and avoids any `TransformsV2 → JsonPipeline` inversion.
2. Zero `tests/` or `benchmark/` vocabulary inside `src/`.
3. `0 B` added to any Tier-1 `DataObject` or `Entity` buffer.
4. Every new `.hpp` carries the required `arch-gate` Doxygen contract (`@file`, `@brief`, mental-model paragraph, `@note` boundary, zero ephemeral phase/roadmap labels).

### 3.3 Literal C++ Header Sketches Grouped by Exact File Path (Google Style)

```cpp
// MODIFY (Phase 1): src/IO/core/IFormatLoader.hpp
struct BatchLoadResult {
    std::vector<LoadResult> results;///< One LoadResult per loaded data object
    bool success = false;           ///< True if at least one object was loaded successfully
    std::string error_message;      ///< Error message if loading failed
    /// When true, callers must suffix keys with result.name (or index) even when results.size() == 1
    /// (e.g., multi-file directory loads or all-bodyparts DLC files).
    bool always_suffix_keys = false;
};
```

```cpp
// MODIFY (Phase 1a): Tier-1 container roots (6 definitions cover all 9 DM_DataTypes; 0 B overhead)
//   - src/DataObjects/RaggedTimeSeries/include/RaggedTimeSeries/RaggedTimeSeries.hpp
//       (PointData, LineData, MaskData, RaggedAnalogTimeSeries):
//       O(1) `{ranges.front().first, ranges.back().first}` from sorted `_storage.timeRanges()`
//   - src/DataObjects/AnalogTimeSeries/Analog_Time_Series.hpp:
//       O(1) `{_time_storage->getTimeFrameIndexAt(0), _time_storage->getTimeFrameIndexAt(n - 1)}`
//   - src/DataObjects/DigitalTimeSeries/Digital_Event_Series.hpp:
//       returns std::nullopt when `storesRelativeTimes() || size() == 0`, else O(1) `{getStoredEvent(0), getStoredEvent(n - 1)}`
//   - src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.hpp:
//       O(1) `{front.start, back.end}` when Disjoint; O(1) via private `_prefix_max_end` cache when Overlapping
//   - src/DataObjects/Media/Media_Data.hpp:
//       O(1) `{TimeFrameIndex{0}, TimeFrameIndex{count - 1}}` when `getTotalFrameCount() > 0`
//   - src/DataObjects/Tensors/RowDescriptor.hpp & TensorData.hpp (exhaustive -Werror=switch on RowType):
//       RowType::TimeFrameIndex -> O(1) `{ts.getTimeFrameIndexAt(0), ts.getTimeFrameIndexAt(n - 1)}`
//       RowType::Interval       -> `{min_i iv[i].start, max_i iv[i].end}` across rows().intervals()
//       RowType::Ordinal        -> std::nullopt (non-temporal 0..N-1 rows, e.g. 3D [K,N,C] cubes)
//       RowType::EntityId       -> std::nullopt (foreign-key entity tables)
[[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const;
```

```cpp
// MODIFY (Phase 1a): src/DataManager/DataManager.hpp
// Pairs storage TimeFrameInterval with its bound TimeFrame (nullptr if unbound; 0 frames if stub)
// so naked TimeFrameIndex values never cross DataManager object boundaries unanchored.
struct StorageTimeBounds {
    TimeFrameInterval index_bounds;          ///< Inclusive [min, max] internal storage TimeFrameIndex offsets
    std::shared_ptr<TimeFrame> time_frame{}; ///< Bound TimeFrame (nullptr if unbound; 0 frames if unpopulated stub)
};

class DataManager : public IPayloadProvider {
public:
    // ... existing API ...
    /// Branchless 3-line std::visit over ptr->storageTimeBounds() + ptr->getTimeFrame()
    /// (maps to 1 function-pointer slot in ContainerOps under DataObjectHandle).
    [[nodiscard]] std::optional<StorageTimeBounds> getStorageTimeBounds(EntityId container_id) const;
    [[nodiscard]] std::optional<StorageTimeBounds> getStorageTimeBounds(std::string_view key) const;
};
```

```cpp
// MODIFY (Phase 1a): src/DataManager/utils/DerivedTimeFrame.hpp
// Pure TimeFrame synthesis math — ZERO new DataObject forward declarations!
// (CreateMaxValueTimeFrame queries DataManager::getStorageTimeBounds() and calls createLinearTimeFrame directly.)
struct LinearTimeFrameOptions {
    int64_t count = 0;       ///< Total number of clock samples (> 0 and <= 10'000'000)
    int64_t start_tick = 0;  ///< Tick timestamp at TimeFrameIndex(0)
    int64_t step_ticks = 1;  ///< Strictly positive tick step per sample (> 0)
};

/// Build a uniform monotonic TimeFrame `t_k = start_tick + k * step_ticks` for `k in [0, count)`.
/// Returns nullptr (never throws) on `count <= 0`, `count > 10'000'000`, `step_ticks <= 0`, or int64_t overflow.
/// (Both createDerivedTimeFrame overloads in this file also validate 0 <= stored_index < totalFrames,
/// and the event overload guards !event_series->storesRelativeTimes() before calling getStoredEvent.)
[[nodiscard]] std::shared_ptr<TimeFrame> createLinearTimeFrame(
        LinearTimeFrameOptions const & options);
```

```cpp
// MODIFY (Phase 1): src/Commands/Core/VariableSubstitution.hpp
// Consolidates string-level and nlohmann::json-level integer normalization in one place,
// fixing rfl::Generic float widening in LoadData and INT64_MAX rounding UB in LoadConfigBuilder.
#include <nlohmann/json_fwd.hpp>

namespace commands {
// Existing: std::string normalizeJsonNumbers(std::string const & json);

/// Recursively convert exact integral JSON doubles in [-2^63, 2^63) back to int64_t in place.
void normalizeJsonNumbers(nlohmann::json & root);
} // namespace commands
```

```cpp
// MODIFY (Phase 1c): src/Commands/Core/Validation.hpp
// Command-agnostic per-command sub-payload static validator sidecar registry so TransformsV2
// (and any other command provider) registers into Commands and JsonPipelineValidator queries it
// privately without leaking TransformsV2 vocabulary into Commands or Commands headers into DataManager.
#include "DataTypeEnum/DM_DataType.hpp"
#include <cstdint>
#include <functional>
#include <optional>

namespace commands {

struct SubPayloadValidationResult {
    bool valid = false;                    ///< Fail-closed default
    std::vector<std::string> errors;
    std::optional<DM_DataType> output_type;
};

enum class SubPayloadSourceKind : std::uint8_t { FilePath, InlineJson };

using CommandSubPayloadValidator = std::function<SubPayloadValidationResult(
        SubPayloadSourceKind source_kind,
        std::string const & payload,
        std::optional<DM_DataType> input_type)>;

void registerCommandSubPayloadValidator(
        std::string command_name,
        CommandSubPayloadValidator validator);
[[nodiscard]] CommandSubPayloadValidator const * findCommandSubPayloadValidator(
        std::string const & command_name);

} // namespace commands
```

```cpp
// MODIFY (Phase 1): src/Commands/Core/CommandContext.hpp & CommandDispatcher.hpp
struct CommandContext {
    // ... existing fields ...
    /// Optional cancellation predicate polled before each command in executeSequence().
    /// Returning true stops the sequence cleanly with a cancelled error result.
    std::function<bool()> should_cancel;
};

enum class SequenceUndoPolicy : std::uint8_t {
    PerCommand,      ///< Default: forward each undoable command individually when sequence succeeds
    AtomicComposite, ///< Wrap all succeeded undoable commands into one LIFO CompositeUndoCommand (even on partial failure under stop_on_error == false)
    Suppress,        ///< Do not forward any commands to _undo_sink (e.g., non-interactive workspace restore / crash recovery)
};

class CommandDispatcher {
public:
    SequenceResult dispatchSequence(
            CommandSequenceDescriptor const & seq,
            bool stop_on_error = true,
            std::map<std::string, std::string> extra_runtime_vars = {},
            SequenceUndoPolicy undo_policy = SequenceUndoPolicy::PerCommand);
};
```

```cpp
// NEW (Phase 1): src/Commands/DeclareTimeFrame.hpp
// Undoable command registering an empty placeholder TimeFrame stub for explicit or
// synthetic forward-declared clocks.
// Invariant: when hasTime(time_key) is already true, execute() fails if
// (reject_if_populated && getTotalFrameCount() > 0) and otherwise leaves the existing
// TimeFrame untouched with _created_stub = false (so Create*TimeFrame snapshots the real
// pre-existing clock and DeclareTimeFrame::undo() is a no-op). When _created_stub is true,
// undo() refuses if live containers still reference _declared_clock_id.
#ifndef DECLARE_TIME_FRAME_COMMAND_HPP
#define DECLARE_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"

#include <optional>
#include <string>

namespace commands {

struct DeclareTimeFrameParams {
    std::string time_key;                    ///< Clock name to pre-declare
    std::optional<bool> reject_if_populated; ///< True for explicit JSON "clocks" (default: false)
};

class DeclareTimeFrame : public ICommand {
public:
    explicit DeclareTimeFrame(DeclareTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    DeclareTimeFrameParams _params;
    bool _created_stub = false;
    EntityId _declared_clock_id{0};
};

} // namespace commands

#endif // DECLARE_TIME_FRAME_COMMAND_HPP
```

```cpp
// NEW (Phase 1): src/Commands/CreateLinearTimeFrame.hpp
// Undoable command synthesizing a uniform linear TimeFrame `t_k = start_tick + k * step_ticks`
// (for JSON `"format": "linear"` clocks; zero upstream container dependencies, ContainerOrigin::Derived).
#ifndef CREATE_LINEAR_TIME_FRAME_COMMAND_HPP
#define CREATE_LINEAR_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class TimeFrame;

namespace commands {

struct CreateLinearTimeFrameParams {
    std::string output_time_key;
    std::int64_t count = 0;                  ///< Number of clock frames (> 0)
    std::optional<std::int64_t> start_tick;  ///< Defaults to 0
    std::optional<std::int64_t> step_ticks;  ///< Defaults to 1 (> 0)
    std::optional<bool> overwrite;           ///< Defaults to true
};

class CreateLinearTimeFrame : public ICommand {
public:
    explicit CreateLinearTimeFrame(CreateLinearTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    CreateLinearTimeFrameParams _params;
    bool _executed = false;
    EntityId _output_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_tf;
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin;
};

} // namespace commands

#endif // CREATE_LINEAR_TIME_FRAME_COMMAND_HPP
```

```cpp
// NEW (Phase 1): src/Commands/CreateDerivedTimeFrame.hpp
// Undoable command deriving a TimeFrame from a source clock + interval/event series.
// Commits a 2-input ProvenanceDag OpNode (OpInputKind::TimeFrameClock for source_time_key +
// OpInputKind::DataContainer for source_series_key; ContainerOrigin::Derived) and captures full clock undo state.
#ifndef CREATE_DERIVED_TIME_FRAME_COMMAND_HPP
#define CREATE_DERIVED_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <memory>
#include <optional>
#include <string>

class TimeFrame;

namespace commands {

struct CreateDerivedTimeFrameParams {
    std::string output_time_key;
    std::string source_time_key;
    std::string source_series_key;        ///< Key of DigitalIntervalSeries or DigitalEventSeries
    std::string source_type;              ///< "interval" | "interval_series" | "event" | "event_series"
    std::optional<std::string> edge;      ///< "start" (default) or "end" (intervals only)
    std::optional<bool> overwrite;        ///< Defaults to true
};

class CreateDerivedTimeFrame : public ICommand {
public:
    explicit CreateDerivedTimeFrame(CreateDerivedTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    CreateDerivedTimeFrameParams _params;
    bool _executed = false;
    EntityId _output_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_tf;
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin;
};

} // namespace commands

#endif // CREATE_DERIVED_TIME_FRAME_COMMAND_HPP
```

```cpp
// NEW (Phase 1): src/Commands/CreateMaxValueTimeFrame.hpp
// Undoable command synthesizing an identity TimeFrame [start_value .. max_index] from ANY
// frame-indexed DataManager container via ctx.data_manager->getStorageTimeBounds(src_id) +
// createLinearTimeFrame(...) — requiring ZERO DataObject headers in CreateMaxValueTimeFrame.cpp
// and committing a 1-input ProvenanceDag OpNode (OpInputKind::DataContainer; ContainerOrigin::Derived).
#ifndef CREATE_MAX_VALUE_TIME_FRAME_COMMAND_HPP
#define CREATE_MAX_VALUE_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class TimeFrame;

namespace commands {

struct CreateMaxValueTimeFrameParams {
    std::string output_time_key;
    std::string source_data_key;             ///< Any frame-indexed DataManager key (all 9 types queried uniformly via getStorageTimeBounds)
    std::optional<std::int64_t> start_value; ///< Defaults to 0
    std::optional<bool> overwrite;           ///< Defaults to true
};

class CreateMaxValueTimeFrame : public ICommand {
public:
    explicit CreateMaxValueTimeFrame(CreateMaxValueTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    CreateMaxValueTimeFrameParams _params;
    bool _executed = false;
    EntityId _output_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_tf;
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin;
};

} // namespace commands

#endif // CREATE_MAX_VALUE_TIME_FRAME_COMMAND_HPP
```

```cpp
// MODIFY (Phase 1): src/Commands/IO/LoadData.hpp
struct LoadDataParams {
    std::string data_key;                      ///< Key (or base prefix for batch loads) in DataManager
    std::string data_type;                     ///< e.g., "PointData", "LineData", "MediaData", "TimeFrame"
    std::string filepath;                      ///< Input file or directory path
    std::string format;                        ///< e.g., "csv", "binary", "video", "dlc_csv"
    std::optional<rfl::Generic> format_options;///< Format-specific options (optional)
    std::optional<std::string> time_key;       ///< Target TimeKey (defaults to "time"; unused for TimeFrame)
    std::optional<bool> overwrite;             ///< Allow overwriting an existing TimeFrame (defaults to true)
    std::optional<std::string> tensor_key;     ///< Optional non-empty key override for "__tensor__" (defaults to data_key + "_tensor"; is_hidden = true in CommandUIHints)
};
```

```cpp
// NEW (Phase 2, moved to src/JsonPipeline/ in Phase 3): JsonConfigCompiler.hpp
// Compiles legacy array-root or object-root workspace JSON configs into a concrete,
// ordered CommandSequenceDescriptor. Never mutates DataManager or invokes format loaders.
#ifndef NEURALYZER_JSON_PIPELINE_JSON_CONFIG_COMPILER_HPP
#define NEURALYZER_JSON_PIPELINE_JSON_CONFIG_COMPILER_HPP

#include "Commands/Core/CommandDescriptor.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace Neuralyzer::DataManagerPipeline {

struct CompileJsonConfigOptions {
    /// When true, verify file existence, resolve relative/glob paths on disk (omitting missing
    /// files cleanly), and probe directories for legacy Media format inference.
    /// Set false for zero-I/O static validation / cycle checking.
    bool probe_filesystem{true};

    /// When true, resolve top-level "variables" across the entire root JSON (including "python",
    /// "clocks", "loops", "data", and V1 "transformations" with local metadata.variables scoping)
    /// via resolveJsonPipeline() before loop expansion. Set false when the caller (e.g.,
    /// JsonPipelineRunner) already ran resolveJsonPipeline() to prevent double substitution or
    /// std::getenv leakage.
    bool resolve_variables{true};

    /// Passed to variable resolution when resolve_variables is true.
    bool allow_env_fallback{true};
};

struct CompiledJsonLoadPlan {
    bool success{false};
    std::string error_message;

    /// Optional variable-resolved top-level "python" block to pass to JsonPythonEnvironmentConfigurator
    /// before executing command_sequence.
    std::optional<nlohmann::json> python_config;

    /// Ordered commands (command_sequence.variables is always nullopt):
    ///   1. DeclareTimeFrame (explicit "clocks" + referenced synthetic_time clocks ONLY; never file_time or "linear")
    ///   2. LoadData(Time) + CreateLinearTimeFrame ("format": "linear")
    ///   3. LoadData(data) (+ optional ChangeImageSize with original_width/height if scaled_width/height on single-key entries)
    ///   4. Topologically sorted CreateMaxValueTimeFrame / CreateDerivedTimeFrame
    commands::CommandSequenceDescriptor command_sequence;

    /// Non-fatal compile-time diagnostics (e.g. skipped missing files or malformed entries when
    /// probe_filesystem == true), forwarded to load_errors_out for fail-fast CLI callers.
    std::vector<std::string> non_fatal_errors;

    /// Explicit clock names from top-level "clocks" (validated populated post-execution before V1 transforms).
    std::vector<std::string> explicit_clocks;

    /// Synthetic clock names auto-predeclared because data entries referenced them without "clocks"
    /// (checked post-execution to log a clear error if an upstream failure left a 0-frame stub).
    std::vector<std::string> auto_declared_clocks;

    /// Explicit "color" strings indexed by 0-based command index in command_sequence.commands.
    /// Absent when "color" was omitted so GUI auto-color assignment stays intact.
    std::map<std::size_t, std::string> color_hints_by_command_index;

    /// Legacy V1 "transformations" objects preserved for post-load execution.
    std::vector<nlohmann::json> v1_transformations;

    /// True if any compiled entry targets format == "video" (for empty-time diagnostic).
    bool saw_video_in_config{false};

    /// Count of user-visible loadable items (LoadData + Create*TimeFrame; excludes DeclareTimeFrame
    /// and follow-up ChangeImageSize) for progress reporting.
    int total_load_items{0};
};

[[nodiscard]] CompiledJsonLoadPlan compileJsonConfigToCommands(
        nlohmann::json const & root_json,
        std::string const & base_path,
        CompileJsonConfigOptions const & options = {});

// MODIFY (Phase 2, moved to src/JsonPipeline/ in Phase 3): JsonConfigLoading.hpp
// Optional load_errors_out lets JsonPipelineRunner fail fast in JsonPipelinePhase::LoadAndTransform
// when m_stop_on_error is true while preserving non-fatal resilience for interactive GUI callers.
std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        nlohmann::json const & j,
        std::string const & base_path,
        JsonLoadProgressCallback const & progress_callback = nullptr,
        std::vector<std::string> * load_errors_out = nullptr);

} // namespace Neuralyzer::DataManagerPipeline

#endif // NEURALYZER_JSON_PIPELINE_JSON_CONFIG_COMPILER_HPP
```

### 3.4 Alternatives Considered

| Option | Pros | Cons / Why Rejected or Chosen |
| :--- | :--- | :--- |
| **1. Keep `JsonConfigLoading` inside `DataManager` with a lower-level `DataEntryIngestion` seam below `Commands`** | Avoids moving files between CMake targets. | **Rejected:** Leaves the `DataManager ↔ Commands` circular link intact, keeps `load_data_from_json_config` mutating `DataManager` outside `Commands` (violating `MutationGuard`), and misses atomic undo / `CommandRecorder` / `LoadConfigBuilder` unification. |
| **2. Extract Tier-2c `JsonPipeline` strictly above `DataManager` & `Commands`, compiling `"data": [...]` into `CommandSequenceDescriptor` *(Chosen)*** | Breaks the `DataManager ↔ Commands` cycle; single `LoaderRegistry → DataManager` path (`commands::LoadData`); satisfies `MutationGuard`; unlocks atomic undo, `CommandRecorder` export, and unified GUI dispatch via `CommandDispatcher`. | Requires consolidating `normalizeJsonNumbers`, adding 3-state `SequenceUndoPolicy` (with partial-failure composite undo), adding 3 small `TimeFrame` commands, moving the `TransformsV2SubPipelineValidator` hook into `Commands/Core/Validation.hpp`, and updating ~7 `CMakeLists.txt` files + ~45 test `#include` paths in Phase 3. |
| **3. Link `JsonPipeline` `PRIVATE` into `TransformsV2` for `setTransformsV2SubPipelineValidator`** | Keeps validator hook in `JsonPipelineRunner.hpp`. | **Rejected:** Inverts `Tier 2c → Tier 2b`, pulls `JsonPipeline` into every `--whole-archive TransformsV2` consumer, and breaks macOS `-Wl,-force_load,$<TARGET_FILE:TransformsV2>` builds that bypass CMake private link propagation. Hosting the hook in `Commands/Core/Validation.hpp` avoids the link completely. |
| **4. Place `JsonConfigLoading` + `JsonPipeline` inside the `Commands` target** | Zero new CMake library target. | **Alternative (viable if preferred):** Avoids updating ~7 `CMakeLists.txt` files, but pulls V1 `TransformPipeline`, globs, `{loop}` expansion, and `JsonPipelineValidator` into `Commands`, widening rebuilds for `KeymapSystem` and `TriageSession`. |
| **5. Pre-declare `file_time` clocks alongside `synthetic_time` clocks** | Uniform pre-declaration rule for all `time` entries. | **Rejected:** `LoadData(Time)` already runs before `LoadData(data)`; stubbing `file_time` corrupts `LoadData(Time)::undo()` (restores a 0-frame stub) and leaves zombie stubs on missing files under `stop_on_error = false`. |
| **6. Let `LoadData` detect `multi_file` / `dlc_csv` by inspecting JSON keys** | Avoids adding `always_suffix_keys` to `BatchLoadResult`. | **Rejected:** Leaks CSV-format knowledge into generic `Commands`; putting `bool always_suffix_keys` on `BatchLoadResult` keeps format semantics inside each `IFormatLoader`. |
| **7. Multi-pointer `MaxValueTimeFrameOptions` or 9-arm `switch (dm.getType(key))` in `DataManager/utils/` vs. uniform Tier-1 `T::storageTimeBounds()` + `DataManager::getStorageTimeBounds()` *(Chosen)*** | Uniform `storageTimeBounds()` hides per-container storage quirks (`storesRelativeTimes()`, `Overlapping` `_prefix_max_end`, `_storage.timeRanges()`, `RowDescriptor` `RowType`) inside each Tier-1 container, collapses `DataManager::getStorageTimeBounds` to a 3-line `std::visit` (and 1 `ContainerOps` slot), pairs `index_bounds` with `time_frame` (`StorageTimeBounds`) at the `DataManager` boundary, and lets `CreateMaxValueTimeFrame` call `createLinearTimeFrame` with **zero** `DataObject` headers. | Multi-pointer options or external switches **rejected**: leaks private Tier-1 representation traps into Tier-2 utilities/commands, blocks $O(1)$ access to `DigitalIntervalSeries`'s private `_prefix_max_end` cache, and forces `Commands` or `DerivedTimeFrame.hpp` to couple to every `DataObject` type. |

---

## 4. Step-by-Step Execution Plan

Every phase leaves the workspace cleanly buildable, `clang-format` / `clang-tidy` / `arch-reviewer` clean, and green under `ctest`.

### Phase 1 — Complete Atomic `TimeFrame` Commands, `LoadData`/`SaveData` Hardening, & Sequence Infrastructure
- **Goal:** Give `Commands` 100% parity (and zero known hazards) for every primitive needed by workspace JSON configs before modifying `JsonConfigLoading.cpp`.
- **Changes:**
  1. **Add uniform `storageTimeBounds()`, `DataManager::getStorageTimeBounds()`, & fix `DerivedTimeFrame.{hpp,cpp}`:**
     - Add `[[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const` across the 6 Tier-1 container roots (`RaggedTimeSeries` covering `PointData`/`LineData`/`MaskData`/`RaggedAnalogTimeSeries` in $O(1)$ via `_storage.timeRanges()`, `AnalogTimeSeries` in $O(1)$ via `_time_storage`, `DigitalEventSeries` returning `std::nullopt` when `storesRelativeTimes() || size() == 0`, `DigitalIntervalSeries` using `_prefix_max_end` in $O(1)$ when `Overlapping`, `MediaData` via `getTotalFrameCount()`, and `TensorData`/`RowDescriptor` covering `RowType::TimeFrameIndex` in $O(1)` and `RowType::Interval` while returning `std::nullopt` for `RowType::Ordinal` and `RowType::EntityId`).
     - Add `StorageTimeBounds { TimeFrameInterval index_bounds; std::shared_ptr<TimeFrame> time_frame{}; }` and `DataManager::getStorageTimeBounds(EntityId / std::string_view)` via a 3-line branchless `std::visit` in `DataManager.cpp`.
     - Add overflow-safe, non-throwing `createLinearTimeFrame(LinearTimeFrameOptions)` (`t_k = start_tick + k * step_ticks`, `0 < count <= 10'000'000`, `step_ticks > 0`, constructing `TimeFrame(std::vector<ClockTicks>)` directly) in `DerivedTimeFrame.{hpp,cpp}` (`0` new `DataObject` forward declarations — `CreateMaxValueTimeFrame` reuses `getStorageTimeBounds` + `createLinearTimeFrame` directly).
     - Fix pre-existing bugs in `createDerivedTimeFrame` (`DerivedTimeFrame.cpp:28–36, 64–67`): in the interval overload, read `interval_series->getStoredInterval(i)` instead of `ClockTicks`-projected `view()`; in the event overload, guard `!event_series->storesRelativeTimes()` (returning `nullptr` with `spdlog::error` instead of letting `getStoredEvent` throw `std::runtime_error`); and in **both** interval and event overloads, validate `0 <= stored_index.getValue() < options.source_timeframe->getTotalFrameCount()` and return `nullptr` (with `spdlog::error`) rather than letting `TimeFrame::getTimeAtIndex` silently return `ClockTicks(0)`.
  2. **Fix `DataManager::removeTime` observer notification:** Call `_notifyObservers()` on successful removal in `src/DataManager/DataManager.cpp:474–490` (keeping `removeTime` itself compatible with `LoadData.test.cpp:424–438`, while enforcing the live-container guard inside `DeclareTimeFrame::undo()`).
  3. **Consolidate `normalizeJsonNumbers` & fix `LoadData` / `SaveData` integer widening:**
     - Add `void normalizeJsonNumbers(nlohmann::json & root)` in `src/Commands/Core/VariableSubstitution.{hpp,cpp}` alongside the existing `std::string` overload (using strict `d < 9223372036854775808.0` to eliminate `INT64_MAX` UB).
     - Call `normalizeJsonNumbers(config)` in **both** `src/Commands/IO/LoadData.cpp:80–91` and `src/Commands/IO/SaveData.cpp:102–115` after parsing `format_options`, and replace `LoadConfigBuilder.cpp`'s private copy with the shared helper.
  4. **Add `BatchLoadResult::always_suffix_keys` & retire `dlc_csv` `scaled_width`/`scaled_height`:**
     - Add `bool always_suffix_keys = false;` to `BatchLoadResult` (`src/IO/core/IFormatLoader.hpp`).
     - Set `always_suffix_keys = true` in `CSVLoader::loadDigitalEventCSVBatch` (when `is_multi_file`) and `CSVLoader::loadPointDataDLCBatch` (`all_bodyparts && bodypart.empty()`).
     - Retire `scaled_width`/`scaled_height` on legacy JSON `dlc_csv` entries (keeping `DLCPointLoadFormat` uniform with all other spatial loaders and avoiding duplicate scaling controls in `GenericDataImport_Widget`).
     - Update `LoadData.cpp:231` to `bool const single_result = !batch.always_suffix_keys && batch.results.size() == 1 && batch.results[0].name != "__tensor__";`.
     - Add optional `tensor_key` on `LoadDataParams` (`is_hidden = true` in `CommandUIHints.hpp`), falling back to `_params.data_key + "_tensor"` when absent or empty.
  5. **Fix `SequenceExecution` partial-failure retention, add cancellation, & add `SequenceUndoPolicy`:**
     - Add `std::function<bool()> should_cancel;` to `CommandContext` (`CommandContext.hpp`) and check it before each command in `SequenceExecution.cpp:141`.
     - In `SequenceExecution.cpp:214–231`, push `cmd` onto `seq_result.executed_commands` **only when `cmd_result.success` is `true`** (never retain failed `ICommand` instances that fail on `undo()`).
     - Add `SequenceUndoPolicy undo_policy = SequenceUndoPolicy::PerCommand` (`PerCommand`, `AtomicComposite`, `Suppress`) to `CommandDispatcher::dispatchSequence` (`CommandDispatcher.{hpp,cpp}`). Under `AtomicComposite`, wrap all undoable commands in `executed_commands` into a single LIFO `CompositeUndoCommand` forwarded to `_undo_sink` whenever non-empty (including partial-success runs under `stop_on_error == false`); under `Suppress`, do not invoke `_undo_sink`.
  6. **Add command-agnostic `CommandSubPayloadValidator` sidecar registry in `Commands/Core/Validation.{hpp,cpp}`:**
     - Host `SubPayloadValidationResult` (fail-closed `bool valid = false;`), `SubPayloadSourceKind` (`FilePath`, `InlineJson`), `CommandSubPayloadValidator`, `registerCommandSubPayloadValidator`, and `findCommandSubPayloadValidator` in `src/Commands/Core/Validation.{hpp,cpp}` (zero `TransformsV2` vocabulary in `Commands`, and zero `#include "Commands/..."` leaked in `JsonPipelineRunner.hpp`).
     - Register `"RunTransformsV2Pipeline"` and `"RunTransformsV2PipelineAtTime"` validators in `src/TransformsV2/register_transformsv2_commands.cpp` and query `commands::findCommandSubPayloadValidator(cmd_name)` privately in `src/DataManager/JsonPipeline/JsonPipelineValidator.cpp` (eliminating all `JsonPipeline` includes from `TransformsV2`).
  7. **Add 4 undoable `TimeFrame` commands in `src/Commands/` & enroll in `ShadowOracle` `CommandFuzzCatalog`:**
     - `DeclareTimeFrame.{hpp,cpp}`: when `hasTime(time_key)` is already true, fail if `reject_if_populated && getTotalFrameCount() > 0`, else no-op with `_created_stub = false`; when `_created_stub` is true, `undo()` verifies no live container in `DataManager` references `_declared_clock_id` before calling `removeTime`.
     - `CreateLinearTimeFrame.{hpp,cpp}`: synthesizes uniform `TimeFrame` (`count`, `start_tick`, `step_ticks`, `overwrite = true`) with full rename-safe undo snapshots (`_output_clock_id` / `_previous_tf` / `_previous_origin` / `_previous_file_origin`) and `ContainerOrigin::Derived`.
     - `CreateDerivedTimeFrame.{hpp,cpp}` and `CreateMaxValueTimeFrame.{hpp,cpp}` (`CreateMaxValueTimeFrame.cpp` includes **zero** `DataObject` headers, calling `ctx.data_manager->getStorageTimeBounds(src_id)` + `createLinearTimeFrame`): full rename-safe undo snapshots (`_output_clock_id` / `_previous_tf` / `_previous_origin` / `_previous_file_origin`), `ContainerOrigin::Derived`, and `ProvenanceDag` `OpNode` commit (2 `OpInputEdge`s — `TimeFrameClock` + `DataContainer` — for `CreateDerivedTimeFrame`; 1 `DataContainer` `OpInputEdge` for `CreateMaxValueTimeFrame`).
     - Register all four in `src/Commands/register_core_commands.cpp`, add non-empty parameter tooltips in `CommandUIHints.hpp` (enforced by `RegistryCommandFuzzer.test.cpp:180`!), add static checks in `src/Commands/Core/Validation.cpp`, and enroll all four in `tests/Entity/oracle_v2/CommandFuzzCatalog.cpp` + `RegistryCommandFuzzer.test.cpp` (`31 / 31` core commands, `ContractScopeKind::SingleClock`: `DeclareTimeFrame` uses `PureMint` / `IdentityInvariant` when existing; `CreateLinearTimeFrame`, `CreateDerivedTimeFrame`, and `CreateMaxValueTimeFrame` use `PureMint` / `InPlaceValueMutation` when overwriting, with `MonotonicTombstone` / `InPlaceValueMutation` on `undo()`).
  8. **Update `LoadConfigBuilder` & `JsonPipelineValidator` (post-dedup topological tiering!):**
     - `LoadConfigBuilder.cpp`: ignore raw `DeclareTimeFrame` trace entries during the `recorder.trace()` deduplication scan into `tracked`; **after** trace deduplication (so reloads/redefinitions of a `source_time_key` never misclassify downstream clocks), partition and topologically sort clocks into **Tier 0** (`LoadData(TimeFrame)` and `CreateLinearTimeFrame`), **Tier 1** (`UpsampleTimeFrame` chains depending solely on Tier-0 clocks or `"time"`, *preserving `LoadConfigBuilder.test.cpp:173–185`!*), **Tier 2** (`LoadData(data)`), and **Tier 3** (topologically sorted `CreateMaxValueTimeFrame` / `CreateDerivedTimeFrame` + any `UpsampleTimeFrame` transitively depending on a data container). In `buildLoadConfigSequence`, automatically prepend `DeclareTimeFrame(clock, reject_if_populated=false)` **only** when a `selected` Tier-2 `LoadData` binds to a clock produced by a `selected` Tier-3 item.
     - `JsonPipelineValidator.cpp`: handle `DeclareTimeFrame` (`m_known_clocks` + `m_declared_clocks` only — *not* `m_populated_clocks`) and `CreateLinearTimeFrame` / `CreateDerivedTimeFrame` / `CreateMaxValueTimeFrame` (`m_known_clocks` + `m_populated_clocks`).
- **Verification:** Add unit + undo + provenance tests for all 4 new commands (including `DeclareTimeFrame` no-op on already-populated clocks), `T::storageTimeBounds()` + `DataManager::getStorageTimeBounds()` across all 9 `DM_DataType`s (including `Overlapping` `DigitalIntervalSeries` $O(1)$ `_prefix_max_end`, relative-time `DigitalEventSeries` → `std::nullopt`, and all 4 `TensorData` `RowType`s where `TimeFrameIndex`/`Interval` return bounds and `Ordinal`/`EntityId` return `std::nullopt`), `createLinearTimeFrame` bounds/overflow guards, `createDerivedTimeFrame` interval clock mapping, out-of-bounds rejection, & relative-time `DigitalEventSeries` rejection (returning `nullptr` without throwing), `LoadData` & `SaveData` integer normalization, `always_suffix_keys` (1-file `multi_file` → `spikes_0`), `tensor_key`, `should_cancel`, `SequenceUndoPolicy` (`PerCommand`, `AtomicComposite` with partial failure, and `Suppress`), `LoadConfigBuilder` Tier 0–3 replay (including `CreateLinearTimeFrame`, deselected Tier-3 items, and reloaded `source_time_key`s), and `test_entity_state_machine` (`31 / 31` `ShadowOracle` command fuzzer & `Law A1` undo parity); run `ctest` for `Commands`, `DataManager`, and `Entity`. *(Post-`ClockTicks` test rule for Phases 1–4: never call privatized naked `TimeFrameIndex` / `TimeFrameInterval` mutators or queries — construct unbound fixtures via `DigitalEventSeries(std::vector<TimeFrameIndex>{...})`, `DigitalIntervalSeries(std::vector<TimeFrameInterval>{...})`, or `Derived::builder()`, or populate the target `TimeFrame` before calling `ClockTicks` mutators/queries.)*

### Phase 2 — Implement `JsonConfigCompiler` & Rewrite `JsonConfigLoading.cpp` onto `Commands`
- **Goal:** Replace the 1,126-line `JsonConfigLoading.cpp` monolith with `JsonConfigCompiler` + `commands::executeSequence`, deleting all legacy/bespoke loading code and fixing all provenance/batch/glob/variable bugs.
- **Changes:**
  1. **Implement `JsonConfigCompiler.{hpp,cpp}` & harden `JsonPipelineResolver` / `JsonPipelineIO`** (initially in `src/DataManager/JsonPipeline/`, moved in Phase 3):
     - Fix `JsonPipelineResolver::resolvePipelinePaths` (`JsonPipelineResolver.cpp:379–395`) to skip `data[].filepath` strings containing `{...}` brace placeholders (resolved after loop expansion) and skip `format == "max_value"` and `format == "linear"` alongside `"derived"`; update `describeJsonPipelineIO` (`JsonPipelineIO.cpp:167`) to classify `*`/`?` glob paths as `m_dynamic_patterns` (`m_dynamic_io = true`).
     - Honor `CompileJsonConfigOptions`:
        - When `resolve_variables == true`, run `resolveJsonPipeline` across the **entire root JSON** (with `m_base_path = ""`, `m_fail_on_missing_vars = false`, `m_allow_env_fallback = options.allow_env_fallback`) *before* extracting `plan.python_config`, `"clocks"`, `"loops"` → `expandDataArrayLoops`, `"data"`, and V1 `"transformations"` (preserving `${var}` in `"python"`, `"clocks"`, and local `transformations.metadata.variables`), leaving `command_sequence.variables = std::nullopt`.
        - When `probe_filesystem == true`, resolve relative paths and `*`/`?` globs via deterministic, exception-free `resolveEntryFilePath` (join `base / raw` before splitting `(parent_dir, pattern)`, `std::error_code` iteration, lexicographically sorted matches), **verify `std::filesystem::exists(full_path, ec)` and omit missing entries** (recording each diagnostic in `plan.non_fatal_errors` and logging via `spdlog::warn`/`error`) so `CSVLoader` never creates ghost empty containers while fail-fast CLI callers still see every missing/malformed `data[]` error.
     - Normalize legacy Media `"data_type": "video"/"images"` → `("MediaData", inferred_format)`; lower `{ "data_type": "time", "format": "linear", "name": ..., "count": ..., "start_tick": ..., "step_ticks": ... }` into `CreateLinearTimeFrame`; strip envelope fields (`data_type`, `name`, `filepath`, `format`, `clock`, `color`, plus `scaled_width`/`scaled_height` on single-key spatial entries) into `LoadDataParams::format_options`; set `tensor_key = name` **only** on binary analog entries with `use_tensor_backed == true`; emit follow-up `ChangeImageSize` (including `original_width` / `original_height` populated from `width`/`image_width` and `height`/`image_height`) when positive `scaled_width`/`scaled_height` are present on single-key spatial entries.
     - Emit ordered `CommandSequenceDescriptor`:
        1. `DeclareTimeFrame` for explicit `"clocks"` (`reject_if_populated = true`, recorded in `plan.explicit_clocks`) + referenced `synthetic_time` (`max_value` / `derived`) outputs not in `"clocks"` (`reject_if_populated = false`, recorded in `plan.auto_declared_clocks`) — **never** for `file_time` or `"format": "linear"`.
        2. `LoadData(Time)` for `file_time` entries + `CreateLinearTimeFrame` for `"format": "linear"` entries.
        3. `LoadData(data)` for all `file_data` entries (including `Media` and `dlc_csv`).
        4. Topologically sorted (Kahn's algorithm) `CreateMaxValueTimeFrame` / `CreateDerivedTimeFrame` commands, rejecting dependency cycles with a crisp error.
     - Record explicit `"color"` hints (omitting when absent!) in `color_hints_by_command_index`.
  2. **Rewrite `JsonConfigLoading.cpp` (~1,126 LOC → ~200 LOC):**
     - **Delete:** `tryRegistryThenLegacyLoad`, `tryBatchLoadFromRegistry` (including CSV pre-filters), the 9-arm `switch (data_type)`, the `dlc_csv` bypass (`#include "IO/formats/CSV/points/Point_Data_CSV.hpp"` + `skip_base_key`), the bespoke `MediaData` block, `clock_mappings`, `resolveRegistrationTimeKey`, `isDeclaredClockAvailable`, and all concrete `DataObject` headers except `Media_Data.hpp` (for `ensureDefaultTimeFrameFallback` + `"ImageData"`/`"VideoData"` `DataInfo` label).
     - `load_data_from_json_config(...)` runs:
        1. Call `commands::register_core_commands()` at entry (protecting standalone callers and benchmarks).
        2. `compileJsonConfigToCommands(j, base_path, opts)` (with an internal overload letting `JsonPipelineRunner` pass `resolve_variables = false`).
        3. Optional `python` configurator hook consuming `plan.python_config` (already variable-resolved!).
        4. Execute `plan.command_sequence` via `commands::executeSequence` with `ctx.should_cancel` and an internal `ICommandObserver` that:
           - Projects `std::vector<DataInfo>` **only** from `LoadData` commands where `data_type != Time` (explicitly excluding `DeclareTimeFrame`, `LoadData(TimeFrame)`, `Create*TimeFrame`, and follow-up `ChangeImageSize`), querying live `dm->getType(key)` per `affected_key` (and `MediaData::getMediaType()` for `"ImageData"` vs. `"VideoData"`, while accurately labeling `TensorData` vs. `AnalogTimeSeries` keys) and preserving `color = ""` when absent from `color_hints_by_command_index`.
           - Increments `JsonLoadProgressCallback` **only** for user-visible entries (`LoadData` + `Create*TimeFrame`).
           - Fails early on `DeclareTimeFrame` explicit-clock collisions; keeps `stop_on_error = false` for non-fatal file skips while appending any command error (and `plan.non_fatal_errors`) into `*load_errors_out` when provided (`JsonPipelineRunner.cpp` passes `&load_errors` and fails fast in `JsonPipelinePhase::LoadAndTransform` whenever `options.m_stop_on_error && !load_errors.empty()`).
           - Does **not** forward `JsonPipelineOptions::m_command_observer` into this internal call (preserving `JsonPipelineRunner.test.cpp:1541–1574`).
        5. `validateDeclaredClocks(*dm, plan.explicit_clocks)` (aborting before `ensureDefaultTimeFrameFallback` and V1 transforms on unpopulated explicit clocks, plus logging an error diagnostic if any clock in `plan.auto_declared_clocks` remained at 0 frames).
        6. `ensureDefaultTimeFrameFallback(*dm)` + null-safe `saw_video_in_config` warning via `spdlog` — **executed before `runV1Transformations`** so configs relying on `MediaData` to populate `"time"` enter `ClockTicks`-based V1 transforms (and subsequent `JsonPipelineRunner` `commands[]`) with a populated `"time"` clock rather than a 0-frame stub.
        7. Isolated `runV1Transformations(dm, plan.v1_transformations)`.
     - Replace all remaining `std::cout`/`std::cerr` calls with `spdlog`.
  3. **Update docs:** Update `docs/developer/DataManager/IO/JsonConfigLoading.qmd`.
- **Verification:**
  - Add regression tests in `tests/DataManager/test_default_timeframe_fallback.test.cpp` (plus a C++ mock multi-channel `IFormatLoader` test in `test_data_manager` covering non-CSV `DigitalEvent`/`DigitalInterval` JSON batch loading — avoiding linking `DataManagerIO_Spike2SonPy` / embedded CPython into ASan-checked `test_data_manager`) verifying:
    - Order-independent `file_time` / `"format": "linear"` after `file_data`, and `file_data` before `derived`/`max_value` clocks (including `PointData` & `DigitalIntervalSeries` `max_value` sources) without `"clocks"`.
    - Chained synthetic clocks (`max_value` → `derived`), cycle rejection, missing `file_time` leaving no zombie stub, failed synthetic clock diagnostic on `auto_declared_clocks`, fail-fast `JsonPipelinePhase::LoadAndTransform` reporting via `load_errors_out` under `m_stop_on_error = true`, and `MediaData`-populated `"time"` fallback running *before* a `ClockTicks`-based V1 `"transformations"` pipeline.
    - Standalone `${var}` substitution inside `"python"`, `"clocks"`, `"loops"`, `"data"`, and V1 `"transformations"` (`metadata.variables` precedence), plus `{loop}` paths and `*` glob reporting in `describeJsonPipelineIO`.
    - Missing CSV files omitted (no ghost empty containers), and `scaled_width`/`scaled_height` rescaling with `original_width`/`original_height` forwarded to `ChangeImageSize`.
    - `ContainerOrigin::LoadedFromFile` on all JSON-loaded containers + `FileOriginRecord` on file-loaded `TimeFrame`s.
    - Deferred clock binding on `dlc_csv` multi-bodypart loads, accurate `DataInfo::data_class` on Media & tensor-backed binary analog loads, and empty `DataInfo::color` preserved when `"color"` is omitted.
    - Subdirectory globs (`"Points/*.csv"`), Windows-safe glob chars, and deterministic sorted glob selection.
    - Multi-channel non-CSV `DigitalEvent` and `DigitalInterval` JSON batch loading.
    - Mid-load cancellation via `JsonLoadProgressCallback` returning `false`, and `JsonPipelineRunner` with `m_allow_env_fallback = false`.
    - Zero `MutationGuard` warnings in debug builds.
  - Run full `DataManager`, `Commands`, `IO`, `JsonPipelineRunner`, and `TransformsV2` `ctest` suites.

### Phase 3 — Break the `DataManager ↔ Commands` Cycle (Extract Tier-2c `JsonPipeline` Library)
- **Goal:** Make `DataManager` a pure Tier-2a store with zero dependency on `Commands`, placing workspace JSON loading and `JsonPipeline` strictly above both `DataManager` and `Commands` (with zero dependency from `TransformsV2` onto `JsonPipeline`).
- **Changes:**
  1. Create `src/JsonPipeline/CMakeLists.txt` defining static library `JsonPipeline` linking `PUBLIC DataManager Commands nlohmann_json::nlohmann_json` and `PRIVATE DataManagerIO reflectcpp::reflectcpp spdlog::spdlog`, exposing **only** `$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>` as `PUBLIC` (`${CMAKE_CURRENT_SOURCE_DIR}` `PRIVATE` so all external includes are `"JsonPipeline/..."`), and register `add_subdirectory(JsonPipeline)` in `src/CMakeLists.txt`.
  2. Move:
     - `src/DataManager/IO/JsonConfigLoading.{hpp,cpp}` → `src/JsonPipeline/`
     - `src/DataManager/utils/JsonDataLoadExpansion.{hpp,cpp}` → `src/JsonPipeline/`
     - `src/DataManager/JsonPipeline/*` (including `JsonConfigCompiler.{hpp,cpp}`) → `src/JsonPipeline/`
     - Update ~45 `#include` paths to `"JsonPipeline/..."` (including 22 V1 transform `.test.cpp` files under `src/DataManager/transforms/**` and ~18 IO tests under `tests/DataManager/IO/**`) and remove any transitional forwarding headers before closing Phase 3.
  3. **Delete `target_link_libraries(DataManager PRIVATE Commands)`** from `src/DataManager/CMakeLists.txt:268`.
  4. Add `JsonPipeline` to `target_link_libraries` of every direct consumer (notice `TransformsV2` is **not** in this list!):
     - `src/DataManagerPipelineRunner/CMakeLists.txt`
     - `src/WhiskerToolbox/CMakeLists.txt`
     - `benchmark/adhoc/CMakeLists.txt` (`tensor_car_memory_profile.cpp`)
     - `tests/DataManager/CMakeLists.txt`, `tests/TransformsV2/CMakeLists.txt`, `tests/fuzz/unit/DataManager/JsonPipeline/CMakeLists.txt`, and `tests/WhiskerToolbox/DataImport_Widget/CMakeLists.txt` (`EndToEndIORecordReplay`, `ExportLoadConfigDialog`).
  5. **Update architectural gate & docs:**
     - Add `"JsonPipeline": 2` to `CMAKE_TARGET_TIERS` and `"JsonPipeline/"` to `tier2_roots` in `tools/static_analysis/check_architecture_layers.py`.
     - Add `JsonPipeline` under Tier 2 in `AGENTS.md`.
     - Update/register `docs/developer/JsonPipeline/*.qmd` entries in `docs/_quarto.yml`.
  6. *(Optional Phase 3b — Decouple `DataManager` from `DataManagerIO`):* Move automatic loader registration out of `DataManager::DataManager()` (`DataManager.cpp:210–214`) into `LoaderRegistry::getInstance()` (calling `registerInternalLoaders(instance)` + `registerExternalLoaders(instance)` directly on the local static `instance` to avoid re-entrancy), then delete `target_link_libraries(DataManager PRIVATE DataManagerIO)` from `src/DataManager/CMakeLists.txt:260`.
- **Verification:** Full clean configure + build (`cmake --preset ...` & `cmake --build --preset ...`), `check_architecture_layers.py` + `arch-reviewer` gate clean, and full `ctest` pass across all targets.

### Phase 4 — Unify GUI JSON Loading & Clean Up Dead Glue (`WhiskerToolbox` + `DataManagerIO` + `CoreUtilities`)
- **Goal:** Route **all** GUI JSON loads and workspace restores (`"data": [...]` and `"commands": [...]`) through `_command_dispatcher`, eliminating duplicate GUI load paths, lazy `DisplayOptionsRegistry` color-drop bugs, and temp-file workarounds.
- **Changes:**
  1. **`src/WhiskerToolbox/Main_Window/mainwindow.cpp`:**
     - Extract one unified helper `_loadWorkspaceJsonFile(filename, bool interactive)` used by `_loadJSONFromFile` (`L621`, `interactive = true`) **and** all three workspace restore / crash-recovery / recent-workspaces sites (`L1294`, `L1438`, `L1541`, `interactive = false`; clear `_command_recorder` before workspace replay so prior-session commands do not leak into `ExportLoadConfigDialog`).
     - Compile legacy `"data": [...]` / array-root configs via `compileJsonConfigToCommands(...)`, run `plan.python_config` if present, dispatch `plan.command_sequence` through `_command_dispatcher->dispatchSequence(seq, /*stop_on_error=*/false, {}, interactive ? SequenceUndoPolicy::AtomicComposite : SequenceUndoPolicy::Suppress)` (with `stop_on_error = true` for explicit `"commands": [...]` sequences), **validate `plan.explicit_clocks` (and check `plan.auto_declared_clocks`), run `ensureDefaultTimeFrameFallback(*_data_manager)`, and *then* execute `runV1Transformations(*_data_manager, plan.v1_transformations)`** (matching Phase 2's post-`ClockTicks` clock-population order!), record `workspace()->recordJsonConfigLoad(filename)` **only when `interactive == true`** (preventing duplicate `data_loads` entries and keeping `markRestored` dirty tracking clean after `_workspace_command_observer`), apply explicit `DataInfo` color hints, and refresh media widgets uniformly for both `"data"` and `"commands"` loads.
     - Fix `MainWindow::processLoadedData` (`L750–772`) for `PointDisplayOptions`, `MaskDisplayOptions`, **and** `LineDisplayOptions`: normalize bare 6-hex-digit colors (`"0000FF"` → `"#0000FF"`), and when `!media_state->displayOptions().has<T>(key_q)`, **insert a default `T` (`is_visible = false`, `hex_color = color`)** so lazy `Media_Window::add*DataToScene` preserves the configured color instead of overwriting it. Also null-check `_data_manager->getTime(TimeKey("time"))` in `_updateFrameCount()` (`L790–796`).
  2. **`src/WhiskerToolbox/utils/DataLoadUtils.cpp`:**
     - Rewrite `loadDataFromJsonContentAndBroadcast` (`L67–170`) to accept `jsonDoc.isArray() || jsonDoc.isObject()` (unlocking object-root configs in `BatchProcessingState`), parse into `nlohmann::json`, and call the in-memory `load_data_from_json_config` overload directly (deleting the `QTemporaryFile` round-trip).
     - Audit `EditorRegistry::applyDataDisplayConfig` (`EditorRegistry.hpp:524`) — remove if confirmed unused, or wire `MediaWidget` display color application to it so `MainWindow::processLoadedData` shrinks.
  3. **`src/IO/formats/CSV/points/Point_Data_CSV.{hpp,cpp}` & `src/CoreUtilities/include/CoreUtilities/loading_utils.hpp` (optional cleanup):**
     - Migrate `tests/DataManager/IO/formats/CSV/points/point_csv_unit.test.cpp` tests for `load_multiple_PointData_from_dlc` to `CSVLoader::loadBatch`, then delete `load_multiple_PointData_from_dlc` from `Point_Data_CSV.{hpp,cpp}` and delete dead buggy `change_image_size_json` from `CoreUtilities/include/CoreUtilities/loading_utils.hpp`.
- **Verification:** Run `WhiskerToolbox` GUI/import/replay tests (`DataImport_Widget`, `EndToEndIORecordReplay`, `ExportLoadConfigDialog`, `WorkspaceManager`, `MediaWidgetState`), `point_csv_unit`, and full `ctest` suite.

---

## 5. Tracking Checklist

- [x] **Phase 1a:** Add uniform `T::storageTimeBounds()` across the 6 Tier-1 container roots (covering all 9 `DM_DataType`s in $O(1)$ except unsorted `RowType::Interval` rows, returning `std::nullopt` for relative-time events and `Ordinal`/`EntityId` tensors), add `StorageTimeBounds` + branchless `DataManager::getStorageTimeBounds(EntityId / std::string_view)`, add overflow-safe `createLinearTimeFrame` (`TimeFrame(std::vector<ClockTicks>)`) in `DerivedTimeFrame.{hpp,cpp}`, fix `createDerivedTimeFrame(Intervals)` (`getStoredInterval` + `source_timeframe`), guard `!storesRelativeTimes()` in `createDerivedTimeFrame(Events)`, bounds-check `stored_index` in both `createDerivedTimeFrame` overloads, and add `_notifyObservers()` to `DataManager::removeTime`
- [x] **Phase 1b:** Consolidate `normalizeJsonNumbers(nlohmann::json &)` in `Commands/Core/VariableSubstitution.{hpp,cpp}` (fixing `INT64_MAX` UB) and call in **both** `LoadData::execute` and `SaveData::execute` (also shared with `Diagnostics Step 1.5a` `inline_pipeline` / `inline_design`); add `BatchLoadResult::always_suffix_keys` + optional empty-safe `LoadDataParams::tensor_key`; retire `dlc_csv` `scaled_width`/`scaled_height` in legacy JSON configs
- [x] **Phase 1c:** Add `CommandContext::should_cancel` and fix `SequenceExecution` to retain only succeeded commands; add 3-state `SequenceUndoPolicy` (`PerCommand`, `AtomicComposite`, `Suppress`) in `CommandDispatcher::dispatchSequence`; add command-agnostic `CommandSubPayloadValidator` sidecar registry (`valid = false` default) in `Commands/Core/Validation.{hpp,cpp}` and decouple `TransformsV2` from `JsonPipelineRunner.hpp`
- [x] **Phase 1d:** Add undoable `DeclareTimeFrame` (no-op when already present & `!reject_if_populated`), `CreateLinearTimeFrame`, `CreateDerivedTimeFrame` (2-input `OpNode`), and `CreateMaxValueTimeFrame` (1-`DataContainer` `OpNode`) commands; wire `register_core_commands`, non-empty `CommandUIHints` tooltips, `Validation`, `ShadowOracle` `CommandFuzzCatalog` (`31 / 31` core commands), `LoadConfigBuilder` (post-dedup topological Tier 0–3 classification + `DeclareTimeFrame` synthesis when both consumer & Tier-3 producer are selected), and `JsonPipelineValidator`
- [ ] **Phase 2a:** Harden `JsonPipelineResolver::resolvePipelinePaths` (`{loop}` placeholders + `"max_value"` / `"linear"`) and `JsonPipelineIO` (`*`/`?` globs as dynamic); implement `JsonConfigCompiler` (whole-root `resolveJsonPipeline` covering `"python"`, `"clocks"`, `"loops"`, `"data"`, and V1 `"transformations"`, regex-free glob resolver omitting missing files & recording `non_fatal_errors` when `probe_filesystem=true`, `CreateLinearTimeFrame` lowering, `tensor_key` only when `use_tensor_backed=true`, `ChangeImageSize` with `original_width`/`height`, no `file_time`/`linear` stubbing, topo-sorted synthetic clocks, command-indexed explicit color hints)
- [ ] **Phase 2b:** Rewrite `JsonConfigLoading.cpp` onto `commands::register_core_commands()` + `JsonConfigCompiler` + `plan.python_config` + `commands::executeSequence` (per-key `dm->getType` / `MediaType` `DataInfo` projection, `load_errors_out` fail-fast forwarding for `JsonPipelineRunner`, `explicit_clocks` + `auto_declared_clocks` validation → `ensureDefaultTimeFrameFallback` → V1 transforms, preserving `m_command_observer` scope); delete legacy loader/switch/CSV-prefilter/`dlc_csv`/`clock_mappings` scaffolding; update `JsonConfigLoading.qmd` & add regression tests (with C++ mock multi-channel non-CSV loader in `test_data_manager`)
- [ ] **Phase 3a:** Extract Tier-2c `JsonPipeline` library (`src/JsonPipeline/`, `PUBLIC` parent include dir only), delete `DataManager → Commands` link, update ~7 consumer `CMakeLists.txt` (incl. `benchmark/adhoc`, excluding `TransformsV2`) + ~45 `#include` paths to `"JsonPipeline/..."`, update `check_architecture_layers.py`, `AGENTS.md`, and `docs/_quarto.yml`
- [ ] **Phase 3b (Optional):** Lazy-register loaders directly inside `LoaderRegistry::getInstance()` and delete `DataManager → DataManagerIO` link
- [ ] **Phase 4:** Unify all 4 `MainWindow` JSON load/restore sites onto `_command_dispatcher` (`AtomicComposite` vs. `Suppress`, `recordJsonConfigLoad` & `_command_recorder->clear()` gated on `interactive`, clock validation + `ensureDefaultTimeFrameFallback` *before* V1 `"transformations"`, insert default `Point/Mask/LineDisplayOptions` when `!has<T>(key_q)`, null-safe `_updateFrameCount`, and `"commands"` fallback refresh), fix `DataLoadUtils` (drop temp file + allow object-root), audit `applyDataDisplayConfig`, and retire `load_multiple_PointData_from_dlc` + `CoreUtilities` `change_image_size_json`

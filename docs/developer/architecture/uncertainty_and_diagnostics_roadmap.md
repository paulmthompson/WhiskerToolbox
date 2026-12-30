# Propagated Uncertainty & Diagnostics — 5-Level Strategy/Variant Roadmap

> **Status:** Active implementation plan for [Uncertainty Quantification & Pre-Analytical Diagnostics](../../concepts/uncertainty_and_diagnostics.qmd) and [Uncertainty Quantification, Experimental Gotchas, & Diagnostics](experimental_gotchas_and_uncertainty.qmd), co-scheduled alongside [Entity & Lineage System v2 (`Phase 6`)](../Entity/entity_lineage_v2_roadmap.md) and [`ShadowOracle` v2 (`Phase S5`; `Phases S1–S4` complete)](../Entity/shadow_oracle_v2_roadmap.md).  
> **Completed Foundation (`Archived` in [entity_lineage_v2_completed.md](../Entity/entity_lineage_v2_completed.md)):**
> - [x] **Entity Track A (`Phases 0–3`), Track B `Phases 4–5` (`Steps 4.1–4.2, 5.1–5.4e`), Tier-1/`GatherResult` `ClockTicks` Interface Migration, & `ShadowOracle` v2 (`Phases S1–S4`: `27 / 27` core `CommandRegistry` completeness + `ICommandObserver` + 100% `ElementRegistry` metamorphic lineage coverage)** — `12 B` `EntitySlot` arena, `ContainerIdentity` + `bindDetachedPreview`, `IPayloadProvider` & `OverlayPayloadProvider`, `LazyEntityIdIndex`, `<= 4 KB` CoW views (`withTimeFrame`), compile-time `ClockTicks` / `ClockTicksInterval` queries/views/mutators across `RaggedTimeSeries` / `DigitalTimeSeries` / `AnalogTimeSeries` / `GatherResult` (privatizing naked `TimeFrameIndex` overloads), compact `IndexMappings` + `CouplingStencil` + `@defgroup EntityMutationReceipts` (`SortedSpliceReceipt`, `RemovalReceipt`, `TransferReceipt`, `CopyReceipt`), zero-copy `owning*Span()` retirement/revisions, bipartite `ProvenanceDag` `OpNode` arena (`EntityRegistry::findProducerOp`, `OpInputKind`, `mapping_input_slot`, `merkle_hash`), batched `TypedParamExecutor::executeBatch`, `CloneData` + `CopyByEntityIds`, and Mermaid/DOT/JSON DAG exporters.
> - [x] **Tier-2 `Diagnostics/Sampling/` (`SobolSequence`, `ParameterPerturbation`, `TransformSensitivityRegistry`)** — Live in `src/Diagnostics/Sampling/` above Tier-0 `FieldAnnotations` & intrinsic `FieldTypes.hpp` (`SampleRateHz`, `PositiveDouble`, `ChannelIndex`, `RandomSeed`).
> - [x] **Tier-1 3D `TensorData` (`ArmadilloTensorStorage` `arma::fcube`) + 2D/3D IO (`.npy`, `.csv`, `.parquet`)** — Live in `src/DataObjects/Tensors/TensorData.hpp` and `src/IO/formats/{Numpy,CSV,Parquet}/` (full N-D C-order `.npy`, rank-guarded + opt-in long-form 3D `.csv`, Snappy 2D/3D `.parquet`).
> - [x] **Level-1 Core Propagation Stack (`DiagnosticsContracts`, `UncertaintyConsumers`, `CompiledShadowDag`, `GaussianPerturbation`, `CoordinateShiftPerturbation`, `MonteCarloPropagator`, `DeltaIntervalPropagator`, & `PropagateUncertainty` CLI command; Gate-4 `UncertaintyStore` sidecar scheduled for retirement in `Step 1.6`)** — Live in `src/Diagnostics/` and wired into `DataManagerPipelineRunner` (verified end-to-end across a 2-hop `BuildTensorDesign -> TensorThreePointAngle` DAG on $N = 50{,}000$ frames with `0` `EntityRegistry` slot allocations, `RenameData` invariance, `10.48×` Delta-interval speedup, and clear nonlinear boundary contrast at $2^\circ$). See [3-Keypoint Angle Uncertainty Pilot](keypoint_angle_uncertainty_pilot_roadmap.md) for receipts.
> - [x] **Command Observer `Phases C1–C4` ([command_observer_roadmap.md](../Commands/command_observer_roadmap.md))** — Implemented; widget migration tracked in [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).  
> **Active Next Milestones (`🟢 Zero Conflict With Entity Phase 6 / ShadowOracle S5 / Widget Routing`):**
> 1. **Finish & Harden Level 1 (`Steps 1.5–1.7`):** Complete Gate 6 (`cross_step_measurement_propagation.qmd` Before-vs-After figure), land Level-1 propagation guardrails (`Step 1.6`: `CouplingStencil` `PointwiseCoupling` guard on `DeltaIntervalPropagator`, `shared_offset_sd` for Concepts 3–4, `"PropagateUncertainty"` `OpNode` emission + `EntityRegistry::findConsumerOps` retiring `UncertaintyStore`, and `ShadowOracle` enrollment), and ship `SobolParameterPropagator` + `TransformsV2::SummarizeTensorEstimand` (`[N^(k), C] -> [1, P]`) (`Step 1.7` → `pipeline_parameter_sensitivity.qmd`, Gotcha 9).
> 2. **Pull [`Entity Phase 6A`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) & [`TensorDesign` v2 (`tensor_design_v2_refactor_roadmap.md`)](../TensorDesign/tensor_design_v2_refactor_roadmap.md) Ahead of Levels 2–4:** Land `EntityRegistry::findConsumerOps`, `AxisScale`, unified `IPayloadProvider`-backed `CompiledTensorDesignPlan` (with Entity/Ordinal/TimeFrameIndex Row DAGs and single-`ColumnSpec` `[N, K]` `TensorData` block steps `EventHistogramTensor` / `AnalogGridTensor` / `CountAndExposureTensor` / `PointXYTensor`), and `TransformsV2` trial-collapse / smoothing / IIR-filtering / interval-trim / subdivision / ACF transforms before Level 2 so **all 12 case studies across Levels 1–5** reuse `CompiledShadowDag` (`"TensorDesign"` + unary `TransformsV2` only!) + `PropagateUncertainty` end-to-end with zero new `OpNode` categories and zero bespoke per-tutorial CLI commands.  
> **`[STANDALONE-PREREQ]` Tag (Preparatory Refactoring / Trim-on-Merge):** Items tagged `` `[STANDALONE-PREREQ]` `` (`grep -rn "\[STANDALONE-PREREQ\]" docs/`) live inside existing subsystems (`DataManagerIO`, `TransformsV2`, `TensorDesign`, `MLCore`, `DataSynthesizer`, `CorePlotting`), have **zero blockers** on unfinished `Entity`/`Diagnostics` uncertainty work, and should have their spec blocks trimmed out of this roadmap as soon as they merge.

---

## 1. Core Architectural Insight: `Strategy → Variant (3D TensorData) → Consumer`

Any deterministic `ProvenanceDag` pipeline $F : X \mapsto Y$ is a **point-to-point map**:
* Push **1 point** through $F$ → nominal point estimate (zero uncertainty).
* Push **2–3 interval endpoints** through $F$ → cheap range output (`IntervalTensor`, ideal for interactive graphs, **cannot** estimate nonlinear bias).
* Push **$2d + 1$ weighted sigma points** through $F$ → Unscented Transform (`SigmaPointTensor`, cheap nonlinear variance **and** 2nd-order bias).
* Push **$K$ simulated / Sobol / bootstrap / surrogate draws** through $F$ → full empirical pushforward / sampling distribution (`EnsembleTensor`, captures arbitrary skew, bias, cliffs, and exports directly to R `brms::brm_multiple()`).

### Why Leverage 3D `TensorData` (`[K_slices, N_rows, C_features]`) Instead of Custom Uncertainty Containers

1. **Zero Fat Structs & Zero Parallel Container Duplication:**
   * `TensorData` already owns zero-copy `ArmadilloTensorStorage` (`arma::fcube(N_rows, C_features, K_slices)` exposed as shape `[K_slices, N_rows, C_features]`), named axes (`DimensionDescriptor`), feature names on the innermost axis (`axis 2`), and Armadillo vectorized reductions.
   * **Lock-free parallel writes:** Worker `k` writes draw `k` directly into its contiguous `[N_rows, C_features]` `cube.slice(k)`.
   * **One-line vectorized statistics:** `arma::mean(cube, 2)` and `arma::stddev(cube, 0, 2)` reduce across `K_slices` in one Armadillo call (and single-column / `AnalogTimeSeries` outputs collapse cleanly to `C_features == 1`).
   * **3D `RowDescriptor` metadata note:** `TensorData::createND` / `createFromArmadillo(arma::fcube, axes)` currently assigns `RowDescriptor::ordinal(K_slices)` because `RowDescriptor` is tied to axis 0. Both `EnsembleTensor` and `IntervalTensor` pair the 3D `[K, N, C]` cube (saved losslessly via shipped 3D `.npy`, `.parquet`, and opt-in long-form `.csv` savers) with `nominal` (`2D [N, C]`), preserving the authoritative `RowDescriptor` + `TimeFrame` with `0` Tier-1 changes.
2. **Honest Strategy–Capability Matching via `std::variant` + `std::visit`:**
   * Rather than stuffing every possible metric into one struct or defining a closed `QCCode` enum of mutually exclusive gotchas, each propagation strategy produces the exact variant alternative matching what it can mathematically support.
   * Consumers visit `PropagatedUncertainty` and return `std::optional` where a cheap strategy is insufficient (e.g., `estimateBias(IntervalTensor)` returns `std::nullopt`, honestly signaling that endpoint propagation cannot estimate nonlinear bias).
3. **First-Class `TensorData` Persistence in `DataManager` (`0 B` on Tier-1 `DataObject`s; Zero Parallel Session Sidecars):**
   * `PropagatedUncertainty` (`std::variant<EnsembleTensor, IntervalTensor>`) serves strictly as the **in-memory compute contract** connecting propagation strategies (`MonteCarloPropagator`, `DeltaIntervalPropagator`) to `UncertaintyConsumers` (`materializeSummaryTensor2D`).
   * Persistent session outputs are **ordinary 2D summary `TensorData` (`["nominal", "lower", "upper", "sd", ("bias")]`) and 3D cube `TensorData` (`[K, N, C]`) registered directly in `DataManager`** with a `"PropagateUncertainty"` `OpNode` in `EntityRegistry`. They automatically inherit `ContainerIdentity::version()`, `RowDescriptor`, `TimeFrame`, `AxisScale`, `TensorInspector` viewing, downstream `TransformsV2` composability (e.g., per-draw 3D Z-scoring), plot-widget discovery via `EntityRegistry`, and standard `.parquet`/`.npy`/`.csv` `SaveData` export—eliminating any need to thread a parallel `UncertaintyStore` pointer through `CommandContext`/`EditorRegistry` or build duplicate CSV formatters in `PlotDataExport`.
4. **Reproducible Case-Study Pages (`uv` + Python Plotting, R for Formal Stats):**
   * Each level delivers worked pages under `docs/learning-resources/uncertainty/` where transparent Python (`uv`) data generators feed CSVs into `DataManagerPipelineRunner`, and `matplotlib` renders Before-vs-After figures frozen via Quarto `execute: freeze: auto` (keeping [.github/workflows/docs.yml](../../../.github/workflows/docs.yml) fast with zero C++/Python/R builds in docs CI). Formal Bayesian/GLMM inference stays in R (`brms`, `mgcv`, `glmmTMB`, `ashr`).

```mermaid
flowchart LR
    subgraph D["0. Shared Strategy-Agnostic Replay Engine"]
        DAG["CompiledShadowDag\n(compile once + evaluateOnce(overlay)\n0 EntityRegistry allocations)"]
    end

    subgraph S["1. Perturbation + Propagation Strategy"]
        S1["CoordinateShiftPerturbation +\nDeltaIntervalPropagator\n(2d passes — ~10x faster)"]
        S2["UnscentedSigmaPointPropagator\n(2d+1 passes — Level 3)"]
        S3["GaussianPerturbation / Sobol / Surrogate +\nMonteCarloPropagator\n(K passes — full distribution)"]
    end

    subgraph V["2. PropagatedUncertainty (std::variant, 3D TensorData [K, N, C])"]
        V1["IntervalTensor [Shipped]\n[3, N, C]: nom, lo, hi"]
        V2["SigmaPointTensor [Level 3]\n[2d+1, N, C] + weights"]
        V3["EnsembleTensor [Shipped]\n[K, N, C] + nominal"]
    end

    subgraph C["3. std::visit Consumers (Honest Capabilities)"]
        C1["extractBounds() -> All\nextractStandardError() -> All\nestimateBias() -> nullopt on Interval;\n  mean(draws)-nominal on Ensemble\nmaterializeSummaryTensor2D() -> CSV / Parquet / NPY"]
    end

    DAG --> S1 --> V1 --> C1
    DAG --> S2 --> V2 --> C1
    DAG --> S3 --> V3 --> C1
```

---

## 2. 5-Level Cumulative Syllabus & Case-Study Map

Each level adds **one** capability to the propagation/consumer stack, and each documentation page isolates a scenario where that error mode is **dominant**:

| Level | Strategy / Representation / Consumer Capability Added | Dominant Error Mode(s) Illustrated | Target Case-Study Page (`docs/learning-resources/uncertainty/`) |
| :---: | :--- | :--- | :--- |
| **1** *(Core Shipped; Docs & Sobol Remaining)* | **Shared `CompiledShadowDag` + two input-perturbation strategies:** `DeltaIntervalPropagator` (`IntervalTensor`, coordinate-wise central differences) + `MonteCarloPropagator` (`EnsembleTensor`), `UncertaintyConsumers` (`extractBounds`, `extractStandardError`, `estimateBias`, `materializeSummaryTensor2D`), `PropagateUncertainty` CLI (`"PropagateUncertainty"` `OpNode`s + `EntityRegistry::findConsumerOps`, retiring `UncertaintyStore`), + remaining `SobolParameterPropagator` (`SobolSequence`) | Step-1 measurement noise lost in Step 2; cheap linearized `IntervalTensor` vs. `EnsembleTensor` on nonlinear steps (3-keypoint angle near $0^\circ$/$180^\circ$) & joint $\pm 10\%$ Sobol cliffs (Gotcha 9) | `cross_step_measurement_propagation.qmd` *(Gate 6)*<br>`pipeline_parameter_sensitivity.qmd` |
| **2** | **Within-observation autocorrelation:** $\tau_{\mathrm{ACF}}$ / $N_{\mathrm{eff}}$ & uncropped signal dispersion estimator + `CouplingStencil` DOF scaling + IAAFT upstream surrogate strategy producing a null `EnsembleTensor` | Slow-indicator baseline SD collapse (Gotcha 7); terminal row shuffling destroying ACF & overlap (Gotcha 2) | [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd)<br>`upstream_surrogate_nulls.qmd` |
| **3** | **End-to-end bias strategies:** `UnscentedSigmaPointStrategy` (`SigmaPointTensor`), SIMEX multi-scale extrapolation, bootstrap/jackknife bias on `EnsembleTensor`, and double-smoothing / split-at-$t=0$ counterfactuals | Kernel over-smoothing & acausal $t = 0$ bleed (Gotcha 6); nonlinear propagation shift (`arccos` near $0^\circ$) where `IntervalTensor` fails | [`psth_oversmoothing_bleed.qmd`](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd)<br>`nonlinear_propagation_bias.qmd` |
| **4** | **Typed generative source models (`UncertaintyRegistry`):** root noise specifications feeding straight into Level 1–3 strategies (Poisson counts & spike-sorting FP/FN/jitter; interval onset/offset timing jitter; **composite ML-classifier intervals combining timing jitter + FP/FN**) | Small-bin shot noise (Gotcha 5 `< LLOQ`); noisy trigger/boundary splaying vs. smoothing; ML-classifier state-boundary leakage (Gotcha 1) | `shot_noise_small_bins.qmd`<br>`timing_jitter_and_classifier_noise.qmd`<br>`state_boundary_leakage.qmd` |
| **5** | **Hierarchical & population consumers + GUI:** trial/condition variance decomposition (`[N_trials, T_bins]` `TensorData` + `Entity Phase 6B` `ConditionFactor`), `< 5 ms` Empirical Bayes deconvolution over `{nominal_i, sd_i}`, R `brms`/`ashr` export, & `CorePlotting` ribbon mapper | Double averaging & shape overfit (Gotcha 3); condition stereotypy (Gotcha 4); `p < 0.05` population counting (Gotcha 8) | `double_averaging_overfit.qmd`<br>`condition_stereotypy_confounding.qmd`<br>`population_mixture_deconvolution.qmd` |

---

## 3. Cumulative Implementation Plan (`Levels 1–5`)

### Level 1 (`Core Input-Propagation Shipped ✅`; Sobol Parameter Sweep & Case-Study Pages Remaining): `CompiledShadowDag`, `Perturbations/`, `Propagation/`, `UncertaintyConsumers`, & CLI

#### 1. Shipped Module Architecture & Secrets (Parnas)
* **Completed (`src/Diagnostics/`):**
  * **`DiagnosticsContracts` (`Tier 2` Static — `src/Diagnostics/Contracts/PropagatedUncertainty.{hpp,cpp}`):** Forward-declares `TensorData` (`PRIVATE WhiskerToolbox::TensorData`) so downstream headers pay zero `TensorData` include cost. Defines `PropagatedUncertainty = std::variant<EnsembleTensor, IntervalTensor>` (`SigmaPointTensor` deferred to Level 3).
  * **`Uncertainty/UncertaintyStore.{hpp,cpp}` *(Gate-4 Stepping Stone — Retiring in `Step 1.6`)*:** Temporary external `(VersionedEntityId, source_label) -> PropagatedUncertainty` sidecar; superseded once `PropagateUncertainty` commits `"PropagateUncertainty"` `OpNode`s onto 2D/3D `TensorData` in `DataManager` paired with `EntityRegistry::findConsumerOps`.
  * **`Consumers/UncertaintyConsumers.{hpp,cpp}`:** Contiguous Armadillo/Dense `std::visit` consumers (`extractBounds` with type-7 linear quantiles and Gaussian z-rescaling, `extractStandardError` with Welford `ddof = 1` / half-width SD, `estimateBias` returning `std::nullopt` for `IntervalTensor`, and `materializeSummaryTensor2D` emitting 4- or 5-column 2D `TensorData` preserving all 4 `RowType`s for direct `.csv`/`.parquet`/`.npy` export).
  * **`ShadowDag/CompiledShadowDag.{hpp,cpp}`:** PIMPL, strategy-agnostic, noise-agnostic subgraph compiler (`EntityRegistry::findProducerOp` iterative DFS) + single-pass `evaluateOnce(OverlayPayloadProvider &)` replaying slot-indexed `"TensorDesign"` and unary `TransformsV2` `OpNode`s with `0` `EntityRegistry` slot allocations.
  * **`Perturbations/`:** Focused per-container perturbation modules (`GaussianPerturbation.{hpp,cpp}` + `RootNoiseModel` variant; `CoordinateShiftPerturbation.{hpp,cpp}`).
  * **`Propagation/`:** Strategy modules driving `CompiledShadowDag` — `MonteCarloPropagator.{hpp,cpp}` (`EnsembleTensor`) and `DeltaIntervalPropagator.{hpp,cpp}` (`IntervalTensor`, first-order coordinate-wise central differences avoiding multi-input rigid-translation cancellation).
  * **`Commands/PropagateUncertainty.{hpp,cpp}` + `register_diagnostics_commands.{hpp,cpp}`:** Wired into `DataManagerPipelineRunner/main.cpp` (`strategy: "ensemble" | "interval"`, producing 2D summary + optional 3D draws/bounds tensors saved via standard `saves[]`).
* **Remaining Level-1 Sub-Steps (`Steps 1.5–1.7`):**
  * [x] **Steps 1.1–1.4 (Core Level-1 Input Propagation — *Completed via 3-Keypoint Pilot Phases 1–3*):** `DiagnosticsContracts`, `UncertaintyStore`, `UncertaintyConsumers`, `CompiledShadowDag`, `GaussianPerturbation`, `CoordinateShiftPerturbation`, `MonteCarloPropagator`, `DeltaIntervalPropagator`, `PropagateUncertainty` CLI command, and 2D/3D `.npy`/`.csv`/`.parquet` IO.
  * [ ] **Step 1.5 (`🟢 Next` — Level-1 Pilot Case Study, Headless CLI/IO Quick Wins, & Multi-Threading):** Execute the Batch-0 headless tutorial ergonomics below (`inline_pipeline` / `inline_design`, fail-fast `data[]` loading + `"format": "linear"` clocks, 2-column CSV analog auto-detection, and physical `ClockTicks` / `AxisScale` Parquet columns), complete Gate 6 (`docs/learning-resources/uncertainty/cross_step_measurement_propagation.qmd`, Before-vs-After figure contrasting Nominal vs. `IntervalTensor` vs. `EnsembleTensor` rendered via `uv` + `matplotlib` with Quarto `freeze: auto`), and optionally add thread-pool / `std::stop_token` parallelism to `MonteCarloPropagator` (each draw already writes to a disjoint slice).
  * [ ] **Step 1.6 (Level-1 Hardening: `CouplingStencil` Guard, Shared Step-1 Offset Noise, & `"PropagateUncertainty"` `OpNode` Continuity):** Specified below and paired with [`ShadowOracle` `Phase S4.3`](../Entity/shadow_oracle_v2_roadmap.md#phase-s43-cross-module-command-completeness-multi-input-tensordesign-lineage--metamorphic-uncertainty-laws-u1u4) *(blanket-catch removal completed in [`PipelineError.qmd`](../transforms_v2/PipelineError.qmd))*.
  * [ ] **Step 1.7 (`SobolParameterPropagator`, `[K, D_knobs]` Tornado Design Matrix, & `TransformsV2::SummarizeTensorEstimand` — Gotcha 9):** Specified below; unlocks `docs/learning-resources/uncertainty/pipeline_parameter_sensitivity.qmd` and variable-cardinality Level 2–4 workflows.

---

#### Step 1.5a Specification `[STANDALONE-PREREQ]`: Headless Tutorial CLI & IO Quick Wins (`Python -> DataManagerPipelineRunner -> Parquet/CSV`)

Running the 3-keypoint pilot through `Python synthetic generator -> DataManagerPipelineRunner -> Parquet/CSV -> Python/R plot` surfaced four small friction points that otherwise force boilerplate sidecar files or silent mis-loads across all 12 uncertainty tutorials:
1. `RunTransformsV2Pipeline` only accepts external `pipeline_path` files (and `BuildTensorDesign` only accepts string-escaped `inline_design_json`), preventing single-file tutorial configs and blocking `JsonPipelineResolver` `--var` numeric substitution (`"${bin_ms}" -> 2.0`) inside nested transform steps.
2. `load_data_from_json_config` silently `continue`s on missing/malformed `data[]` files (leaving `DataManagerPipelineRunner` to proceed into `commands[]` with missing data), lacks a declarative `"format": "linear"` clock (forcing Python scripts to dump multi-megabyte `clock.csv` files), and ignores `PointData` / `DigitalIntervalSeries` in `"format": "max_value"`.
3. `CSVAnalogLoadFormat` defaults `single_column_format = true`, whereas `CSVAnalogSaveFormat` writes 2-column `"Time,Data"` CSVs—so omitting `"single_column_format": false` on a standard 2-column CSV silently loads column-0 timestamps as signal values.
4. `Tensor_Data_Parquet.cpp` writes only raw `0..N-1` or internal `TimeFrameIndex` integers (`row`), forcing Python/R plotting scripts to re-join `clock.csv` out-of-band instead of reading physical `ClockTicks` or `AxisScale` coordinates directly.

1. **Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)**
   * **Owning Modules & Tiers:**
     * **`TransformsV2` & `TensorDesign` (`Tier 2` — `Commands/`):** Accept structured `std::optional<rfl::Generic>` (`inline_pipeline` / `inline_design`, matching `LoadDataParams::format_options` and `SaveDataParams::format_options`), calling shared `commands::normalizeJsonNumbers(nlohmann::json &)` (`Commands/Core/VariableSubstitution.hpp` from [JsonConfigLoading `Phase 1b`](../DataManager/IO/json_config_loading_refactor_roadmap.md)) after `rfl::Generic` round-trips before parsing `PipelineDescriptor` / `TensorDesignSpec`.
     * **`DataManager`, `Commands`, & `JsonPipeline` (`Tier 2` — co-implemented via [JsonConfigLoading `Phases 1–3`](../DataManager/IO/json_config_loading_refactor_roadmap.md)):** Synthesizes uniform linear `TimeFrame` clocks via `DerivedTimeFrame::createLinearTimeFrame` + undoable `CreateLinearTimeFrame` (`"format": "linear": t_k = start_tick + k * step_ticks`), generalizes `"format": "max_value"` (`CreateMaxValueTimeFrame`) across **all** frame-indexed `DataObject`s via uniform Tier-1 `T::storageTimeBounds()` + `DataManager::getStorageTimeBounds()` (`StorageTimeBounds { index_bounds, time_frame }`, returning `std::nullopt` on empty, relative-time `DigitalEventSeries`, or `RowType::Ordinal`/`EntityId` `TensorData`) + `createLinearTimeFrame` (`0` `DataObject` headers in `CreateMaxValueTimeFrame.cpp`), and exposes `load_errors_out` out to `JsonPipelineRunner` (`JsonPipelinePhase::LoadAndTransform` fails fast when `m_stop_on_error` is active; moves from `DataManager` into Tier-2c `src/JsonPipeline/` in `JsonConfigLoading Phase 3`).
     * **`DataManagerIO` (`Tier 2` — `CSV` & `Parquet`):** Auto-detects 1-column vs. $\ge 2$-column CSV analog layout on the first non-header row when `single_column_format` is omitted, and emits additive physical `clock_ticks` (`start_ticks` / `end_ticks` via `TimeFrame::getTimeAtIndex`) and `axis_coord` (`float64`, when `AxisDescriptor::scale` is populated) columns in `Tensor_Data_Parquet` while keeping the primary integer `row` column intact for lossless reload.
   * **Non-Goals / Forbidden Knowledge:** Zero Tier-0/Tier-1 edits (`ParameterSchema` and `TensorData` gain zero IO/CLI dependencies); `JsonPipelineResolver` does not mutate or recursively rewrite external files on disk.

2. **Layering & Build-Graph Delta Table (LLVM)**

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TransformsV2` | `Tier 2` | **MODIFY:** `Commands/RunTransformsV2Pipeline.hpp`, `Commands/RunTransformsV2PipelineAtTime.hpp` (`<optional>`, `<rfl/Generic.hpp>`) | `None` | 2 command `.cpp` files + `CommandFuzzCatalog` |
| `TensorDesign` | `Tier 2` | **MODIFY:** `Commands/BuildTensorDesign.hpp` (`<rfl/Generic.hpp>`) | `None` | `BuildTensorDesign.cpp` only |
| `DataObjects/*` / `DataManager` / `Commands` / `JsonPipeline` | `Tier 1–2` | **MODIFY / NEW ([JsonConfigLoading `Phases 1–3`](../DataManager/IO/json_config_loading_refactor_roadmap.md)):** `T::storageTimeBounds()`, `DataManager::getStorageTimeBounds()`, `DerivedTimeFrame.hpp` (`createLinearTimeFrame`), `Commands/CreateLinearTimeFrame.hpp`, `Commands/CreateMaxValueTimeFrame.hpp`, `JsonConfigLoading.hpp` (optional `std::vector<std::string> * load_errors_out = nullptr`, moved to `src/JsonPipeline/` in `Phase 3`) | `None` (per-phase delta in `json_config_loading_refactor_roadmap.md`) | `Commands` + `JsonConfigLoading` + `JsonPipelineRunner` |
| `DataManagerIO` | `Tier 2` | **MODIFY:** `formats/CSV/analogtimeseries/Analog_Time_Series_CSV.hpp`, `formats/Parquet/tensors/Tensor_Data_Parquet.hpp` | `None` | 2 format loader/saver `.cpp` files |

3. **Literal C++ Header Sketches Grouped by Exact File Path (Google)**

```cpp
// MODIFY: src/TransformsV2/Commands/RunTransformsV2Pipeline.hpp
// Enables single-file JSON pipelines and native JsonPipelineResolver --var numeric substitution.
#include <optional>
#include <rfl/Generic.hpp>

namespace commands {
struct RunTransformsV2PipelineParams {
    std::string input_key;
    std::string output_key;
    /// Path to an external TransformsV2 pipeline JSON file (mutually exclusive with inline_pipeline).
    std::optional<std::string> pipeline_path{};
    /// Structured inline PipelineDescriptor JSON object (mutually exclusive with pipeline_path).
    std::optional<rfl::Generic> inline_pipeline{};
    std::string output_time_key{};
};
} // namespace commands

// MODIFY: src/TensorDesign/Commands/BuildTensorDesign.hpp
#include <rfl/Generic.hpp>

namespace commands {
struct BuildTensorDesignParams {
    std::string output_key;
    std::optional<std::string> design_json_path{};
    std::optional<std::string> inline_design_json{};
    /// Structured inline TensorDesignSpec JSON object supporting typed --var substitution.
    std::optional<rfl::Generic> inline_design{};
    std::optional<std::string> output_time_key{};
    bool materialize = false;
};
} // namespace commands

// MODIFY (co-implemented in JsonConfigLoading Phases 1-3, moving to src/JsonPipeline/ in Phase 3):
// src/DataManager/IO/JsonConfigLoading.hpp
// Adds fail-fast error collection for JsonPipelineRunner; "format": "linear" lowers to CreateLinearTimeFrame
// ({ "data_type": "time", "name": "ephys_30k", "format": "linear", "count": 300000, "start_tick": 0, "step_ticks": 1 })
// and "format": "max_value" lowers to CreateMaxValueTimeFrame querying DataManager::getStorageTimeBounds()
// across all frame-indexed DataObjects (including PointData/LineData/MaskData, DigitalIntervalSeries, & TimeFrameIndex/Interval TensorData).
std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        nlohmann::json const & j,
        std::string const & base_path,
        JsonLoadProgressCallback const & progress_callback = nullptr,
        std::vector<std::string> * load_errors_out = nullptr);

// MODIFY: src/IO/formats/CSV/analogtimeseries/Analog_Time_Series_CSV.hpp
struct CSVAnalogLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};
    bool has_header = false;
    /// When nullopt, auto-detects 1-column (index=row) vs. >=2-column (time_column, data_column) on first data row.
    std::optional<bool> single_column_format{};
    parameter_schema::NonNegativeInt time_column{0};
    parameter_schema::NonNegativeInt data_column{1};
};

// MODIFY: src/IO/formats/Parquet/tensors/Tensor_Data_Parquet.hpp
struct ParquetTensorSaveFormat {
    std::string row_column = "row";
    std::string slice_column = "slice";
    ParquetCompression compression = ParquetCompression::Snappy;
    bool use_float64 = false;
    /// Emit physical ClockTicks column(s) ("clock_ticks" or "start_ticks"/"end_ticks") when TimeFrame is bound.
    bool include_clock_ticks = true;
    /// Emit physical float64 "axis_coord" column (+ "neuralyzer_axis_unit" metadata) when AxisDescriptor::scale is set.
    bool include_axis_coord = true;
};
```

4. **Alternatives Considered**
   * *Inline pipeline/design representation:* **Selected** `std::optional<rfl::Generic>` (reusing the exact pattern already shipped on `LoadDataParams::format_options` and `SaveDataParams::format_options`), which keeps public command headers decoupled from `PipelineDescriptor` / `TensorDesignSpec` while letting `JsonPipelineResolver` substitute typed numbers/booleans directly inside nested JSON objects. **Rejected** string-escaped JSON (`inline_pipeline_json` breaks numeric `--var` coercion and requires double-escaping in `.qmd` tutorials) and **rejected** teaching `JsonPipelineResolver` to mutate external files referenced by `pipeline_path`.
   * *Physical coordinates in Parquet exports:* **Selected** emitting additive `clock_ticks` and `axis_coord` columns alongside the integer `row` index column so `Tensor_Data_Parquet::load()` retains 100% lossless `RowDescriptor` round-trip while Python (`polars`/`pyarrow`) and R (`arrow::read_parquet`) plot physical units directly. **Rejected** replacing the integer `row` column with floating-point coordinates (which would break lossless `TimeFrameIndex` / `Ordinal` reload).

---

#### Step 1.6 Specification: Level-1 Propagation Guardrails, Shared Step-1 Noise, `UncertaintyStore` Retirement, & Provenance Continuity

1. **Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)**
   * **Owning Modules & Tiers:**
     * **`Entity` (`Tier 1` — `src/Entity/EntityRegistry.hpp`):** Adds `findConsumerOps(VersionedEntityId source, std::string_view operation_name = {})` returning live consumer `OpNode`s matching exact `(source.id, source.version)` whose outputs remain at their produced `edit_version` (giving plot widgets and exporters `O(deg)` forward discovery with automatic staleness rejection when `source` advances to a newer revision).
     * **`Diagnostics` (`Tier 2` — `src/Diagnostics/`):** Hides composed path-stencil validation inside `CompiledShadowDag` + `DeltaIntervalPropagator`, composes shared container-level offsets with per-element Gaussian draws inside `GaussianPerturbation`, commits `"PropagateUncertainty"` `OpNode`s to `EntityRegistry` onto the materialized 2D summary and 3D draw `TensorData` outputs registered in `DataManager`, and **deletes `src/Diagnostics/Uncertainty/UncertaintyStore.{hpp,cpp}`** *(14 blanket `catch (std::exception const &)` wrappers across `CompiledShadowDag.cpp`, `MonteCarloPropagator.cpp`, `DeltaIntervalPropagator.cpp`, and `Perturbations/*.cpp` already removed via [`PipelineError.qmd`](../transforms_v2/PipelineError.qmd))*.
   * **Non-Goals / Forbidden Knowledge:** `DataManager` (`Tier 2`), `Commands` (`Tier 2`), `DiagnosticsContracts` (`Tier 2`), and `DataObjects` (`Tier 1`) undergo **zero** edits (`0` new `CommandContext` fields; `DataManager` + `TensorData` + `EntityRegistry` `OpNode`s act as the sole persistent session store); `TransformsV2` (`Tier 2`) learns no new uncertainty flags (`CompiledShadowDag` reads the existing `OpOutputEdge::stencil` emitted from `TransformCouplingCatalog`).

2. **Layering & Build-Graph Delta Table (LLVM)**

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Entity` | `Tier 1` | **MODIFY:** `EntityRegistry.hpp` (`findConsumerOps(VersionedEntityId, std::string_view)`) | `None` | `EntityRegistry` + consumers |
| `Diagnostics` | `Tier 2` | **MODIFY:** `CompiledShadowDag.hpp`, `DeltaIntervalPropagator.hpp`, `GaussianPerturbation.hpp`, `PropagateUncertainty.hpp`<br>**DELETE:** `Uncertainty/UncertaintyStore.{hpp,cpp}` | `None` (already links `DiagnosticsContracts` & `Entity` `PUBLIC`) | `Diagnostics` + `DataManagerPipelineRunner` leaf |

3. **Literal C++ Header Sketches Grouped by Exact File Path (Google)**

```cpp
// MODIFY: src/Entity/EntityRegistry.hpp
// Forward discovery of live derived outputs (e.g. "PropagateUncertainty" summaries) with automatic edit_version staleness filtering.
[[nodiscard]] std::vector<Neuralyzer::Entity::Lineage::OpNode> findConsumerOps(
        VersionedEntityId source,
        std::string_view operation_name = {}) const;

// DELETE: src/Diagnostics/Uncertainty/UncertaintyStore.hpp (and UncertaintyStore.cpp)
// Superseded by DataManager-hosted 2D/3D TensorData + "PropagateUncertainty" OpNodes + EntityRegistry::findConsumerOps.

// MODIFY: src/Diagnostics/ShadowDag/CompiledShadowDag.hpp
#include "Entity/Lineage/CouplingStencil.hpp"

namespace Neuralyzer::Diagnostics {
class CompiledShadowDag {
public:
    // ... existing compile(), targetVid(), matchedRootVids(), nodeCount(), evaluateOnce() ...

    /// Composed temporal/global CouplingStencil across all compiled edges from matchedRootVids() to targetVid().
    [[nodiscard]] Entity::Lineage::CouplingStencil composedPathStencil() const noexcept;

    /// True when any compiled edge traverses WindowStencil (past/future > 0), IntervalWindowCoupling,
    /// or GlobalMomentCoupling (where uniform whole-series coordinate shifts cancel or mis-scale).
    [[nodiscard]] bool hasTemporalOrGlobalCoupling() const noexcept;
};
} // namespace Neuralyzer::Diagnostics

// MODIFY: src/Diagnostics/Propagation/DeltaIntervalPropagator.hpp
// Enforces @pre !dag.hasTemporalOrGlobalCoupling(): uniform whole-series ±h shifts are exact
// only for PointwiseCoupling subgraphs (finite differences & zero-DC filters would otherwise cancel to 0).
[[nodiscard]] std::expected<DeltaIntervalResult, std::string> propagateDeltaInterval(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        DeltaIntervalConfig const & config);

// MODIFY: src/Diagnostics/Perturbations/GaussianPerturbation.hpp
namespace Neuralyzer::Diagnostics {
struct IsotropicGaussianNoise {
    double sd = 0.0;               ///< Independent per-sample / per-frame coordinate SD (>= 0)
    double shared_offset_sd = 0.0; ///< Shared once-per-realization Step-1 offset SD broadcast across all frames (>= 0)
};

struct GaussianDrawParams {
    double sd = 0.0;
    double shared_offset_sd = 0.0; ///< Drawn once per axis per draw (powers Statistical Concepts 3 & 4)
    std::uint64_t seed = 0;
};
} // namespace Neuralyzer::Diagnostics

// MODIFY: src/Diagnostics/Commands/PropagateUncertainty.hpp
namespace commands {
struct RootUncertaintyInput {
    std::string data_key;
    double isotropic_sd = 0.0;
    double shared_offset_sd = 0.0; ///< Optional constant-across-session landmark/calibration SD
};

struct PropagateUncertaintyParams {
    // ... existing target_key, strategy, num_draws, seed, confidence_level, feature_col,
    //     root_uncertainties, output_key, output_draws_key ...
    /// Semantic uncertainty budget label recorded in the "PropagateUncertainty" OpNode StepRecipe
    /// (e.g. "input_measurement", "pipeline_parameters", "iaaft_null").
    std::string source_label = "input_measurement";
};
// PropagateUncertainty::execute() commits an EntityRegistry OpNode ("PropagateUncertainty")
// connecting target_vid + matchedRootVids() -> materialized output_key (2D TensorData) and
// output_draws_key (3D TensorData), so plot widgets, provenance exporters, TensorInspector,
// and SavePathResolver discover and trace uncertainty tensors directly inside DataManager.
} // namespace commands
```

4. **Alternatives Considered**
   * *Session persistence of propagated uncertainty:* **Selected** storing outputs solely as first-class 2D summary and 3D draw `TensorData` objects in `DataManager` linked to `target_vid` via a `"PropagateUncertainty"` `OpNode` in `EntityRegistry` + `findConsumerOps` (retiring `UncertaintyStore`, leaving `PropagatedUncertainty` as a pure in-memory compute value, and avoiding threading `UncertaintyStore *` through `CommandContext` / `EditorRegistry`). **Rejected** keeping `UncertaintyStore` alive alongside `DataManager` (re-invents version pruning, hides uncertainty tables from `TensorInspector` / `SaveData` / `TransformsV2`, and requires parallel lifetime plumbing).
   * *`DeltaIntervalPropagator` temporal safety:* **Selected** reading composed `OpOutputEdge::stencil`s on `CompiledShadowDag` and rejecting non-`PointwiseCoupling` subgraphs cleanly. **Rejected** per-frame $2 \times N \times d$ finite-difference passes at $N = 50{,}000$ ($100{,}000+$ DAG evaluations would be $1{,}500\times$ slower than `K = 64` `MonteCarloPropagator`).

---

#### Step 1.7 Specification: `SobolParameterPropagator`, `TransformsV2::SummarizeTensorEstimand`, & Variable-Cardinality Replay (Gotcha 9)

1. **Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)**
   * **Owning Modules & Tiers:**
     * **`TransformsV2` (`Tier 2` — `src/TransformsV2/algorithms/SummarizeTensorEstimand/`) `[STANDALONE-PREREQ]`:** Owns a pure, deterministic container transform (`TensorData [N^{(k)}, C] -> TensorData [1, P]`, zero `Diagnostics` dependency) computing closed-form / 5-step 1D IRLS summary functionals (`ColumnMoments`, `PairwiseCorrelation`, `ExcessVarianceCorrelation`, `LinearSlopeOLS`, `BinaryLogitSlope`), **always placing the primary scientific estimand in column `0`** (`slope` / `logit_slope` / `r_deattenuated`) so `feature_col = 0` summarizes the target effect rather than an intercept. Registered in `ElementRegistry` so `RunTransformsV2Pipeline`, `CompiledShadowDag`, and `TransformFuzzCatalog` replay and fuzz it automatically with zero special-case `OpNode` plumbing.
     * **`Diagnostics` (`Tier 2` — `src/Diagnostics/ShadowDag/`, `Consumers/`, & `Propagation/`):** Hides per-draw `StepRecipe` parameter re-binding, delegates `"TensorDesign"` replay to `TensorDesign::CompiledTensorDesignPlan` ([`tensor_design_v2_refactor_roadmap.md`](../TensorDesign/tensor_design_v2_refactor_roadmap.md), supporting unified Row DAGs, scalar & `[N, K]` `TensorData` column blocks, and cross-clock `ClockTicks` sampling with zero duplicate evaluation logic), relaxes intermediate cardinality (allowing intermediate `OpNode`s to emit arbitrary $N^{(k)}$ rows while enforcing fixed `[P_rows, C]` strictly at terminal `targetVid()`), adds `materializeAllFeaturesSummaryTensor2D` for `[1, P]` multi-estimand outputs, and computes Tornado attribution over the `[K_draws, D_knobs]` design matrix.
   * **Non-Goals / Forbidden Knowledge:** `ParameterSchema` (`Tier 0`) remains untouched; `SummarizeTensorEstimand` computes strictly deterministic summary statistics (hierarchical GLMMs, splines, and MCMC remain in R); `EnsembleTensor` (`DiagnosticsContracts`) stays a pure `[K, P_rows, C]` + `nominal` value contract.

2. **Layering & Build-Graph Delta Table (LLVM)**

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TransformsV2` | `Tier 2` | **NEW:** `algorithms/SummarizeTensorEstimand/SummarizeTensorEstimand.hpp` | `None` (already links `TensorData` & Armadillo) | `TransformsV2` only (`0` downstream `.hpp` churn) |
| `Diagnostics` | `Tier 2` | **MODIFY:** `CompiledShadowDag.hpp` (`StepParamOverride`, `DrawAlignmentPolicy`, `evaluateWithOverrides`), `UncertaintyConsumers.hpp` (`materializeAllFeaturesSummaryTensor2D`), `PropagateUncertainty.hpp`<br>**NEW:** `Propagation/SobolParameterPropagator.hpp` | `None` (already links `ParameterSchema`, `TransformsV2`, `TensorDesign`, `TensorData`) | `Diagnostics` + `DataManagerPipelineRunner` leaf |

3. **Literal C++ Header Sketches Grouped by Exact File Path (Google)**

```cpp
// NEW: src/TransformsV2/algorithms/SummarizeTensorEstimand/SummarizeTensorEstimand.hpp
// Pure container transform reducing variable-row [N^(k), C] TensorData into fixed [1, P] estimands
// so thresholded/interval-jittered pipelines stack directly into EnsembleTensor [K_draws, 1, P].
// Primary target estimand is ALWAYS placed in column 0 so feature_col == 0 defaults safely.
namespace Neuralyzer::Transforms::V2 {

enum class TensorEstimandKind : std::uint8_t {
    ColumnMoments = 0,             ///< [1, 2*C]: ["<col>_mean", "<col>_sd", ...]
    PairwiseCorrelation = 1,       ///< [1, 1]: ["r"] Pearson r(col_x, col_y) (Gotchas 2 & 4)
    ExcessVarianceCorrelation = 2, ///< [1, 2]: ["r_deattenuated", "r_raw"] (Gotcha 5; col 0 = primary)
    LinearSlopeOLS = 3,            ///< [1, 2]: ["slope", "intercept"] of col_y ~ col_x (col 0 = beta_1)
    BinaryLogitSlope = 4           ///< [1, 2]: ["logit_slope", "logit_intercept"] 5-step 1D IRLS (Gotcha 1; col 0 = beta_1)
};

struct SummarizeTensorEstimandParams {
    TensorEstimandKind estimand = TensorEstimandKind::ColumnMoments;
    std::size_t col_x = 0;
    std::size_t col_y = 1;
    double bin_width_sec = 0.02; ///< Used by ExcessVarianceCorrelation
};
} // namespace Neuralyzer::Transforms::V2

// MODIFY: src/Diagnostics/Consumers/UncertaintyConsumers.hpp
namespace Neuralyzer::Diagnostics {
/// Multi-feature summary materializer for [1, P] estimand tensors (`C_features > 1`):
/// emits column-prefixed `<feat>_nominal`, `<feat>_lower`, `<feat>_upper`, `<feat>_sd`[, `<feat>_bias`]
/// (or delegates to single-feature `["nominal", "lower", "upper", "sd", ("bias")]` when `C_features == 1`).
[[nodiscard]] std::optional<std::shared_ptr<TensorData>> materializeAllFeaturesSummaryTensor2D(
        PropagatedUncertainty const & uncertainty,
        double confidence_level = 0.95);
} // namespace Neuralyzer::Diagnostics

// MODIFY: src/Diagnostics/ShadowDag/CompiledShadowDag.hpp
namespace Neuralyzer::Diagnostics {

/// Per-node step parameter JSON override for hyperparameter sensitivity sweeps (Gotcha 9).
/// For "TransformsV2" OpNodes, `step_idx` indexes `op.steps`; for "TensorDesign" OpNodes,
/// `step_idx == 0` supplies the re-serialized `DesignSpec` JSON with perturbed nested step parameters
/// across `row_source.row_pipeline`, `columns[c].window_pipeline`, and `columns[c].pipeline`.
struct StepParamOverride {
    std::size_t compiled_node_idx = 0; ///< Index in [0, nodeCount())
    std::size_t step_idx = 0;          ///< Step index inside `op.steps` (`0` for `"TensorDesign"` `DesignSpec`)
    std::string params_json;           ///< Perturbed JSON produced by ParameterPerturbation
};

/// Terminal target alignment when targetVid() itself is a sparse time-indexed series (intermediate
/// OpNodes in CompiledShadowDag are always permitted to have draw-dependent row count N^(k)).
enum class DrawAlignmentPolicy : std::uint8_t {
    RequireExactNominalShape = 0, ///< Default: terminal targetVid() produces fixed [P_rows, C] (e.g. [T_bins, C] or [1, P])
    AlignToNominalRowTimes = 1    ///< Re-samples sparse terminal series at nominal RowDescriptor timestamps (NaN on gaps)
};

class CompiledShadowDag {
public:
    // ... existing API (delegates "TensorDesign" nodes to TensorDesign::CompiledTensorDesignPlan) ...

    /// Replay compiled subgraph substituting @p overrides without mutating the compiled baseline plan.
    [[nodiscard]] std::expected<void, std::string> evaluateWithOverrides(
            OverlayPayloadProvider & overlay,
            std::span<StepParamOverride const> overrides) const;
};
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Propagation/SobolParameterPropagator.hpp
#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Diagnostics/Sampling/ParameterPerturbation.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"
#include "Entity/EntityTypes.hpp"

namespace Neuralyzer::Diagnostics {

struct DiscoveredDagKnob {
    std::size_t compiled_node_idx = 0;
    std::size_t step_idx = 0;
    std::string operation_name;
    PerturbableKnobDescriptor descriptor; ///< Qualified path, baseline, [window_min, window_max], scale
};

struct KnobSensitivityRank {
    std::string qualified_knob_label; ///< e.g. "Bandpass.high_cut" or "Threshold.threshold x Bandpass.high_cut"
    double variance_fraction = 0.0;   ///< Standardized ridge-quadratic metamodel R^2 share in [0, 1]
    bool is_pairwise_interaction = false;
};

struct SobolParameterConfig {
    VersionedEntityId target{};
    std::vector<EntityId> upstream_scope_roots{}; ///< Empty = walk all ancestor OpNodes of `target`
    SobolPerturbationOptions sobol{.num_samples = 64};
    DrawAlignmentPolicy alignment = DrawAlignmentPolicy::RequireExactNominalShape;
    TransformSensitivityRegistry const * custom_registry = nullptr;
};

struct SobolParameterResult {
    PropagatedUncertainty uncertainty;                      ///< EnsembleTensor [K_draws, P_rows, C_features]
    std::vector<DiscoveredDagKnob> discovered_knobs;        ///< Length D_knobs
    std::shared_ptr<TensorData const> knob_design_matrix;   ///< 2D TensorData [K_draws, D_knobs] in physical units
    std::vector<KnobSensitivityRank> tornado_attribution;   ///< Sorted descending by variance_fraction
};

[[nodiscard]] std::expected<SobolParameterResult, std::string> propagateSobolParameters(
        IPayloadProvider const & base_payloads,
        SobolParameterConfig const & config);
} // namespace Neuralyzer::Diagnostics
```

4. **Alternatives Considered**
   * *Variable-cardinality estimands & `[1, P]` vs. tidy `[P, 1]` shape:* **Selected** reusable `TransformsV2` container transforms (`SummarizeTensorEstimand`: `[N^(k), C] -> [1, P]` with `RowDescriptor::Ordinal(1)` and primary slope/correlation at column `0`; `CollapseTrialTensor`: `[N_trials^(k), T_bins] -> [T_bins, 1]` with `RowDescriptor::Ordinal(T_bins)` and `AxisScale` promoted to Axis 0) over `TensorDesign` v2 `EventHistogramTensor` / `AnalogGridTensor` `[N_trials, T_bins]` `TensorData`, allowing intermediate `OpNode`s to vary freely in row count while keeping `CompiledShadowDag` strictly `"TensorDesign"` + unary `TransformsV2` (`0` new `OpNode` categories). **Explicitly tabled** tidy `[P, 1]` string-named rows because Tier-1 `RowDescriptor` intentionally carries only `TimeFrameIndex`, `Interval`, `Ordinal`, and `EntityId`. **Rejected** inventing tutorial-specific CLI commands (`EvaluatePeriEventAnalog`, `BuildPeriEventRate`, etc.) or non-`DataObject` rate wrappers.
   * *Orthogonal sibling uncertainty budgets vs. coupled `"joint"` draws:* **Selected** persisting and composing multiple uncertainty budgets (`source_label = "input_measurement"`, `"pipeline_parameters"`, `"iaaft_null"`, `"trial_bootstrap_smoothing"`) as orthogonal sibling `"PropagateUncertainty"` `OpNode`s on `target_vid` discovered via `EntityRegistry::findConsumerOps`. **Deferred** a coupled `"joint"` data-noise × parameter-knob draw mode until post-Level-1.7 empirical evaluation (`CompiledShadowDag::evaluateWithOverrides(overlay, overrides)` already accepts both simultaneously, so adding a joint CLI strategy later requires zero DAG rework).
   * *Tornado attribution at $K = 32\text{–}64$:* **Selected** retaining `[K_draws, D_knobs]` and fitting a fast Armadillo standardized quadratic/ridge metamodel. **Rejected** Saltelli $A/B$ cross-matrices ($K(D + 2)$ runs) as the default and **rejected** storing `[K, D_knobs]` inside `EnsembleTensor`.

---

### Pre-Level-2 Prerequisite Gate: `Entity Phase 6A`, `TensorDesign` v2, & Unified 12-Tutorial DAG Recipe Map

* **Pulled Ahead From Level 5 (`Steps 6A.1–6A.2` in [entity_lineage_v2_roadmap.md](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation)):**
  1. **`EntityRegistry::findConsumerOps`, `resolveBatchEditVersions`, & `AxisScale` (`Tier 1` `EntityRegistry.hpp`, `DimensionDescriptor.hpp`):** Forward `O(deg)` consumer `OpNode` discovery (replacing `UncertaintyStore`), single-lock batch row `edit_version` reads, and physical bin centers (e.g., `UniformAxisScale{-199.0, 2.0, "ms"}`) preserved through `TransformsV2` and `materializeSummaryTensor2D` directly into `.parquet` / `.csv` exports (`"axis_coord"`).
  2. **`TensorDesign` v2 & Unified `CompiledTensorDesignPlan` / `CompiledTensorDesignShadowOp` ([`tensor_design_v2_refactor_roadmap.md`](../TensorDesign/tensor_design_v2_refactor_roadmap.md) `[STANDALONE-PREREQ]`):** One shared `TensorDesign` engine (`detail::CompiledDesignCore`) over `RowSourceSpec` (`DataContainer` / `TimeFrame` / `EntityGroup` + optional `row_pipeline`, deriving output `EntityId`, `TimeFrameIndex`, or `Ordinal`) and `ColumnSpec`s (`{ name, source_key, window_pipeline, half_open, pipeline }`) terminating at either `float` (`[N, 1]`, including fast $O(N)$ bulk `ClockTicks` sampling on `-> AnalogTimeSeries` pipelines without `window_pipeline`) or `TensorData` (`[N, K]`, including row-query-driven block reductions `EventHistogramTensor`, `AnalogGridTensor`, `CountAndExposureTensor`, `PointXYTensor`), consumed by both `TensorDesignBuilder` and `CompiledShadowDag` (`CompiledTensorDesignShadowOp`) with **zero** duplicate replay code, **zero** bespoke `TensorDesignSpec` preset enums, and **zero** non-`DataObject` wrapper structs. *(Cross-cutting resolutions `Edges A–F, H–I` and open shadow-replay items in `Open Edge G`—`TimeFrameClock`/`ConditionFactor` backward DFS, `ComputeContext` forwarding in `executeTransformsV2Node`, and strict `PinnedRevision` staleness without silent `getLatestPayload` fallback on unperturbed base containers—are tracked in [`Cross-Cutting Hard Edges A–I`](../TensorDesign/tensor_design_v2_refactor_roadmap.md#5-cross-cutting-architectural-hard-edges-edges-ai).)*
  3. **Core `TransformsV2` Container Transforms + `DerivedPropertyCache` Tags (`Tier 2`):** `CollapseTrialTensor` (`[N_trials^(k), T_bins] -> [T_bins, 1]` `Ordinal` rows + `AxisScale`), `SmoothTensorAxis` (`Symmetric` / `SplitAtZero` / `CausalExponential`), `NormalizeTensorAxis`, `ResidualizeTensorByCondition` (`OpInputKind::ConditionFactor` demeaning for Gotcha 4), `AnalogFilter` (`FilterFactory.hpp`), `AdjustDigitalIntervals` & `SubdivideDigitalIntervals` (`ClockTicks` inward boundary trim + sub-binning for Gotchas 1, 2, & 5), and `Autocorrelation` (`-> TensorData [L_lags, 1]` `Ordinal` rows), plus `DerivedPropertyCache` tags (`SignalDispersionTag`, `EmpiricalNoiseFloorTag`, `AutocorrelationSummaryTag` in `src/DataManager/TimeSeriesPropertyTags.hpp`).

With **`Entity Phase 6A` + `TensorDesign` v2 + `TransformsV2::SummarizeTensorEstimand`**, `CompiledShadowDag` compiles **only `"TensorDesign"` and unary `TransformsV2` `OpNode`s**, and all 12 case studies across Levels 1–5 execute through the exact same 3 CLI verbs (`BuildTensorDesign`, `RunTransformsV2Pipeline`, `PropagateUncertainty` + `SaveData`):

| Level & Case Study | Upstream / Intermediate `"TensorDesign"` v2 & `TransformsV2` DAG (`N^(k)` May Vary) | Fixed-Shape Terminal `TransformsV2` Target (`[P_rows, C]`) | `PropagateUncertainty` Strategy |
| :--- | :--- | :--- | :--- |
| **L1:** `cross_step_measurement_propagation` | `TimeFrame("camera")` + `kp1..kp3` (`PointCoordinateReduction` bulk `ClockTicks` sample or `3x PointXYTensor`) $\to$ `BuildTensorDesign [N, 6]` | `TensorThreePointAngle` (`[N, 1]`, `TimeFrameIndex`) | `"interval"` vs. `"ensemble"` |
| **L1.7:** `pipeline_parameter_sensitivity` *(Gotcha 9)* | `AnalogFilter -> AnalogEventThreshold` $\to$ `BuildTensorDesign` (`1` `EventHistogramTensor` spec) `[N_trials, T_bins]` | `CollapseTrialTensor` (`[T_bins, 1]`, `Ordinal`) or `SummarizeTensorEstimand` (`[1, P]`) | `"sobol_params"` (`+ [K, D]` Tornado) |
| **L2:** `photometry_baseline_collapse` *(Gotcha 7)* | `RobustZScore(dff)` + `cues` $\to$ `BuildTensorDesign` (`1` `AnalogGridTensor` spec) `[N_trials, T_bins]` | `CollapseTrialTensor(MeanAnalog)` (`[T_bins, 1]`, `Ordinal` + `AxisScale`) | `"iaaft_null"` |
| **L2:** `upstream_surrogate_nulls` *(Gotcha 2)* | `AnalogFilter` + `BuildTensorDesign` (`bouts -> SubdivideDigitalIntervals`) `[N, 2]` | `SummarizeTensorEstimand(PairwiseCorrelation)` (`[1, 1]`, `Ordinal`) | `"iaaft_null"` |
| **L3:** `psth_oversmoothing_bleed` *(Gotcha 6)* | `spikes` + `stim_onsets` $\to$ `BuildTensorDesign` (`1` `EventHistogramTensor` spec) `[N_trials, T_bins]` | `CollapseTrialTensor -> SmoothTensorAxis` (`SplitAtZero` vs. `Symmetric`, `[T_bins, 1]`) | Trial bootstrap + double-smooth `bias` |
| **L3:** `nonlinear_propagation_bias` | `TimeFrame("camera")` + `kp1..kp3` near $0^\circ / 180^\circ$ $\to$ `BuildTensorDesign [N, 6]` | `TensorThreePointAngle` (`[N, 1]`, `TimeFrameIndex`) | `"interval"` vs. `"sigma_points"` vs. `"ensemble"` |
| **L4:** `shot_noise_small_bins` *(Gotcha 5)* | `TimeFrame("bins_20ms")` + `BuildTensorDesign` (`CountAndExposureTensor` + `kin`) `[N, 3]` | `SummarizeTensorEstimand(ExcessVarianceCorrelation)` (`[1, 2]`: $\hat{r}_{\mathrm{deatt}}, \hat{r}_{\mathrm{raw}}$) + `.parquet` to R | `"ensemble"` (`PointProcessErrorModel`) |
| **L4:** `timing_jitter_and_classifier_noise` | `IntervalBoundaryErrorModel` (*variable `N_trials^(k)`*) $\to$ `BuildTensorDesign` (`1` `EventHistogramTensor` spec) `[N_trials^(k), T_bins]` | `CollapseTrialTensor` (`[T_bins, 1]`, fixed `T_bins` `Ordinal` & `AxisScale`) | `"ensemble"` |
| **L4:** `state_boundary_leakage` *(Gotcha 1)* | `BuildTensorDesign` (`Contact -> AdjustDigitalIntervals -> SubdivideDigitalIntervals`, variable `N^(k)`) `[N^(k), 2]` | `SummarizeTensorEstimand(BinaryLogitSlope)` (`[1, 2]`: $\hat{\beta}_1, \hat{\beta}_0$, `Ordinal`) | `"ensemble"` / `"sobol_params"` |
| **L5:** `double_averaging_overfit` *(Gotcha 3)* | `BuildTensorDesign` (`MeanPointXYTensor` + `CountAndExposureTensor`) `[N_trials, 4]` | `Bin2DSpatialGrid [36, 4]` (`Ordinal`) + held-out trial LL summary (`[1, P]`) | Trial + input `"ensemble"` |
| **L5:** `condition_stereotypy_confounding` *(Gotcha 4)* | `BuildTensorDesign` (`trials` `EntityId` rows, `AnalogGridTensor [T]` \| `EventHistogramTensor [T]`) `[N_trials, 2*T]` | `ResidualizeTensorByCondition(factor) -> SummarizeTensorEstimand(BlockCorr)` (`[1, 1]`, `Ordinal`) | `"condition_trial_swap"` *(Type-S `+r -> -r` flip)* |
| **L5:** `population_mixture_deconvolution` *(Gotcha 8)* | `BuildTensorDesign` (`EntityGroup(cohort_400_units)`, `TrialEvokedRateContrast`) `[400, 1]` (`EntityId`) | `PropagateUncertainty [400, 5]` (`{nominal_i, sd_i}`) $\to$ `EmpiricalBayesShrinkage` (`[400, 4]`, `EntityId`) | Per-unit `"ensemble"` + R `ashr` *(cell-class ranking reversal)* |

> **Pedagogical Balance Across the 12 Tutorials (Constructive Result Changes, Not Just "Doom-and-Gloom" Nullification):** To counter the common intuition that better statistics merely chips away at $p$-values until an effect disappears, tutorials in Levels 3–5 explicitly showcase **Gelman Type-M (magnitude) rescues and Type-S (sign / timing / population-ranking) reversals** where propagating uncertainty *changes* the biological conclusion rather than nullifying it:
> - **Causal timing & peak-magnitude rescue (`L3` `psth_oversmoothing_bleed`):** Accounting for kernel bias flips apparent $t < 0$ "preparatory" bleed back into a sharp $t > 0$ sensory-evoked burst and restores ~40% of crushed peak firing rate.
> - **Sparse-coder de-attenuation (`L4` `shot_noise_small_bins`):** Propagating Poisson shot-noise variance rescues a strongly modulated $3\text{ Hz}$ neuron that raw $20\text{ ms}$ binned correlation buried beneath a weakly modulated $45\text{ Hz}$ unit.
> - **Type-S sign reversal (`L5` `condition_stereotypy_confounding`):** Ground truth pairs positive between-condition separation (`Lick Left` vs. `Lick Right`, $r_{\text{pooled}} = +0.42$) with *negative* single-trial inhibitory coupling ($r_{\text{within}} = -0.28$), so conditioning/surrogate propagation **flips the sign** rather than reducing $r$ to zero.
> - **400-neuron population ranking reversal (`L5` `population_mixture_deconvolution`):** Ground truth gives sparse Population A ($3\text{ Hz}$) strong true tuning and high-rate Population B ($45\text{ Hz}$) weak tuning; Empirical Bayes deconvolution over propagated $\{\text{nominal}_i, \text{sd}_i\}$ reverses naive `p < 0.05` rankings and shrinks Type-M / Type-S Winner's-Curse outliers among low-rate survivors.

---

### Level 2: Within-Observation Autocorrelation, Empirical Noise-Floor Calibration, & Upstream Surrogates

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`DataManager` (`Tier 2` — `src/DataManager/TimeSeriesPropertyTags.hpp`, pulled into `Entity Phase 6A`):** Owns pure statistical `DerivedPropertyCache` tags (`SignalDispersionTag` for whole-session `1.4826 * MAD` & empirical exceedance quantiles, `AutocorrelationSummaryTag` for integrated Geyer/Bartlett $\tau_{\mathrm{ACF}}$ & $N_{\mathrm{eff}}$, and `EmpiricalNoiseFloorTag` computing high-frequency second-difference MAD $\hat{\sigma}_{\mathrm{meas}} = 1.4826 \times \operatorname{MAD}(\Delta^2 x) / \sqrt{6}$ plus 2D/3D Euclidean-RMSE-to-per-axis converters so non-experts need not guess `isotropic_sd`). Hosting these tags in `DataManager` (alongside `GapSegmentsTag.hpp`, zero `Diagnostics` concepts) lets both `TransformsV2::NormalizeTensorAxis` and `Diagnostics` consume them without a `TransformsV2 ↔ Diagnostics` link cycle.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/Propagation/`):** Owns `SurrogateNullPropagator` replaying upstream IAAFT phase-randomized or bout-permuted surrogates through `CompiledShadowDag` into a null `EnsembleTensor` (`source_label = "iaaft_null"` / `"bout_null"`).
  * **`DataSynthesizer` (`Tier 2` — `src/DataSynthesizer/Surrogates/`):** Hosts stateless, pure-C++ surrogate math kernels (IAAFT, phase randomization, interval-bout permutation, local event jitter) shared directly by `Diagnostics` and standalone `SynthesizeData` generators without code duplication.
* **Non-Goals / Forbidden Knowledge:** Zero Tier-0/Tier-1 edits; `DataManager` (`Tier 2`) knows nothing about photometry or IAAFT (`DerivedPropertyCache` stores type-erased tag buckets); zero `"legacy_wrong_zscore"` modes added to C++ (`photometry_baseline_collapse.qmd` contrasts a 12-line naive Python snippet against Neuralyzer).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DataManager` | `Tier 2` | **NEW (`Entity Phase 6A`):** `TimeSeriesPropertyTags.hpp` (`SignalDispersionTag`, `AutocorrelationSummaryTag`, `EmpiricalNoiseFloorTag`) | `None` (alongside `GapSegmentsTag.hpp`) | Leaf consumers in `TransformsV2` + `Diagnostics` |
| `DataSynthesizer` | `Tier 2` | **NEW:** `Surrogates/SurrogateKernels.hpp` (stateless IAAFT, bout-swap, local event jitter) | `None` (already links Armadillo / FFT & `AnalogTimeSeries`) | `DataSynthesizer` + `Diagnostics` |
| `Diagnostics` | `Tier 2` | **NEW:** `Propagation/SurrogateNullPropagator.hpp`<br>**MODIFY:** `Commands/PropagateUncertainty.hpp` (`strategy: "iaaft_null" \| "bout_null"`) | `+ WhiskerToolbox::DataSynthesizer` (`PRIVATE`) | `Diagnostics` + `DataManagerPipelineRunner` leaf |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW [STANDALONE-PREREQ]: src/DataManager/TimeSeriesPropertyTags.hpp
// Zero-overhead DerivedPropertyCache tags memoized by (EntityId, clock_id, edit_version) in DataManager
// (alongside GapSegmentsTag.hpp so both TransformsV2 and Diagnostics consume them without circular links).
#include "DataManager/DerivedPropertyCache.hpp"
#include "TimeFrame/ClockTicks.hpp"

namespace Neuralyzer {

struct SignalDispersionSummary {
    double median = 0.0;
    double robust_sd_mad = 0.0;   ///< 1.4826 * MAD(whole_session) — immune to quiet-hold ITI censorship (Gotcha 7)
    double sample_sd = 0.0;
    double q05 = 0.0;
    double q95 = 0.0;
};

struct SignalDispersionTag {
    struct Params { bool operator==(Params const &) const = default; };
    using Result = SignalDispersionSummary;
    static constexpr bool depends_on_clock = false;
    static Result compute(AnalogTimeSeries const & series, Params const & params);
};

struct AutocorrelationSummary {
    ClockTicks tau_acf_ticks{0};  ///< Geyer positive-sequence integrated autocorrelation time in physical ClockTicks
    double n_effective = 0.0;     ///< Effective independent degrees of freedom (N_eff <= N)
    double lag1_r = 0.0;
};

struct AutocorrelationSummaryTag {
    struct Params { bool operator==(Params const &) const = default; };
    using Result = AutocorrelationSummary;
    static constexpr bool depends_on_clock = true;
    static Result compute(AnalogTimeSeries const & series, TimeFrame const * clock, Params const & params);
};

/// High-frequency measurement floor calibration for non-experts (estimates per-axis `isotropic_sd`
/// via second-difference MAD `1.4826 * MAD(x_{t+1} - 2*x_t + x_{t-1}) / sqrt(6)` on contiguous segments).
struct EmpiricalNoiseFloorTag {
    struct Params { bool operator==(Params const &) const = default; };
    using Result = double; ///< Estimated per-coordinate additive white-noise SD
    static constexpr bool depends_on_clock = true;
    static Result compute(AnalogTimeSeries const & series, TimeFrame const * clock, Params const & params);
    static Result compute(PointData const & points, TimeFrame const * clock, Params const & params);
};

/// Convert published 2D (`sqrt(pi/2)`) or 3D (`sqrt(8/pi)`) mean Euclidean tracking error to 1D per-axis `isotropic_sd` (Concept 2).
[[nodiscard]] constexpr double euclideanMeanErrorToPerAxisSd(double mean_euclidean_err, std::size_t spatial_dims = 2) noexcept;
} // namespace Neuralyzer

// NEW [STANDALONE-PREREQ]: src/DataSynthesizer/Surrogates/SurrogateKernels.hpp
// Pure stateless array/FFT surrogate kernels; immediately testable with zero Diagnostics/Entity dependencies.
namespace Neuralyzer::DataSynthesizer {
[[nodiscard]] std::vector<float> generateIaaftSurrogate(
        std::span<float const> values,
        std::uint64_t seed,
        std::size_t max_iters = 50);
} // namespace Neuralyzer::DataSynthesizer

// NEW: src/Diagnostics/Propagation/SurrogateNullPropagator.hpp
namespace Neuralyzer::Diagnostics {

enum class SurrogateNullKind : std::uint8_t {
    IaaftPhaseRandomized = 0, ///< Preserves exact amplitude distribution & empirical power spectrum (Gotchas 2 & 7)
    IntervalBoutSwap = 1      ///< Permutes trajectories strictly across duration/state-matched bouts
};

struct SurrogateNullConfig {
    VersionedEntityId target{};
    std::vector<EntityId> severed_root_ids; ///< Upstream roots replaced by structure-matched surrogates
    SurrogateNullKind kind = SurrogateNullKind::IaaftPhaseRandomized;
    std::size_t num_draws = 64;
    std::uint64_t seed = 42;
};

[[nodiscard]] std::expected<MonteCarloResult, std::string> propagateSurrogateNull(
        IPayloadProvider const & base_payloads,
        SurrogateNullConfig const & config);
} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered
* *Whole-session dispersion & $\tau_{\mathrm{ACF}}$ caching:* **Selected** `DataManager`'s existing thread-safe `DerivedPropertyCache` (`SignalDispersionTag`, `AutocorrelationSummaryTag`, `EmpiricalNoiseFloorTag`). **Rejected** adding cached moment fields onto `AnalogTimeSeries` (`0 B` Tier-1 rule) or building a `Diagnostics`-specific staleness cache.
* *Surrogate kernel ownership:* **Selected** placing stateless IAAFT / bout-swap array math in `DataSynthesizer/Surrogates/` and calling it from `Diagnostics::propagateSurrogateNull`. **Rejected** duplicating FFT surrogate code across `DataSynthesizer` and `Diagnostics`.

---

### Level 3: End-to-End Bias Strategies (`SigmaPointTensor`, SIMEX, & Operator Smoothing Bias)

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`DiagnosticsContracts` (`Tier 2` — `src/Diagnostics/Contracts/PropagatedUncertainty.hpp`):**
    1. Adds `SigmaPointTensor` (`[2d + 1, N_rows, C_features]` + `mean_weights` / `cov_weights`) to `PropagatedUncertainty` for cheap deterministic 2nd-order nonlinear variance and Jensen bias.
    2. Adds an optional `explicit_bias` (`std::shared_ptr<TensorData const>` shaped `[N_rows, C_features]`) on `EnsembleTensor` so **operator counterfactual bias** (Gotcha 6 double-smoothing $K_h * \hat{f}_h - \hat{f}_h$, where naive `mean(bootstrap draws) - nominal` is $\approx 0$) and **multi-scale SIMEX extrapolation** ($\lambda \in \{0, 0.5, 1, 2\} \to -1$ near hard reflection cusps, Concept 6) flow straight through `UncertaintyConsumers::estimateBias()` into the standard 5th `"bias"` summary column.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/Propagation/`):** Owns `UnscentedSigmaPointPropagator`, `SimexPropagator`, and `OperatorSmoothingBias` (plus leave-one-trial-out CV bandwidth $h_{\mathrm{CV}}^*$ over `[N_trials, T_bins]` `TensorData`).
* **Non-Goals / Forbidden Knowledge:** `TransformsV2::SmoothTensorAxis` remains a pure stateless kernel transform; `CorePlotting` learns no new structs (it simply reads the `"sd"` and `"bias"` columns of any 5-column summary `TensorData` to draw inner CI + outer $\sqrt{\mathrm{sd}^2 + \mathrm{bias}^2}$ RMSE halos).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DiagnosticsContracts` | `Tier 2` | **MODIFY:** `Contracts/PropagatedUncertainty.hpp` (`SigmaPointTensor`, `EnsembleTensor::explicit_bias`) | `None` (`TensorData` remains forward-declared) | `DiagnosticsContracts` + `Diagnostics` |
| `Diagnostics` | `Tier 2` | **MODIFY:** `Consumers/UncertaintyConsumers.cpp`<br>**NEW:** `Propagation/UnscentedSigmaPointPropagator.hpp`, `Propagation/SimexPropagator.hpp`, `Propagation/OperatorSmoothingBias.hpp` | `None` | `Diagnostics` + `DataManagerPipelineRunner` leaf |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/Diagnostics/Contracts/PropagatedUncertainty.hpp
namespace Neuralyzer::Diagnostics {

struct EnsembleTensor {
    std::shared_ptr<TensorData const> draws;   ///< 3D [K_draws, N_rows, C_features]
    std::shared_ptr<TensorData const> nominal; ///< 2D [N_rows, C_features]
    /// Optional 2D [N_rows, C_features] bias override (used by SIMEX lambda -> -1 extrapolation
    /// and operator double-smoothing bias where `mean(draws) - nominal` would be ~0).
    /// When nullptr, `estimateBias()` defaults to empirical `mean(finite draws) - nominal`.
    std::shared_ptr<TensorData const> explicit_bias{};
    std::size_t n_degenerate_draws = 0;
};

/// Deterministic Unscented Transform propagation (`2*d + 1` weighted sigma points).
struct SigmaPointTensor {
    std::shared_ptr<TensorData const> sigma_points; ///< 3D [2*d + 1, N_rows, C_features]
    std::shared_ptr<TensorData const> nominal;      ///< 2D [N_rows, C_features]
    std::vector<double> mean_weights;               ///< Length 2*d + 1 (estimates E[f(X)] & 2nd-order bias)
    std::vector<double> cov_weights;                ///< Length 2*d + 1 (estimates Var[f(X)])
};

using PropagatedUncertainty = std::variant<EnsembleTensor, IntervalTensor, SigmaPointTensor>;
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Propagation/UnscentedSigmaPointPropagator.hpp
namespace Neuralyzer::Diagnostics {
struct UnscentedConfig {
    VersionedEntityId target{};
    std::vector<DeltaRootSpec> perturbations; ///< Pointwise low-d coordinates (`d <= 32`)
    double alpha = 1e-1;
    double beta = 2.0;  ///< Optimal for Gaussian priors
    double kappa = 0.0;
};

[[nodiscard]] std::expected<PropagatedUncertainty, std::string> propagateUnscentedSigmaPoints(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        UnscentedConfig const & config);
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Propagation/SimexPropagator.hpp
// Multi-scale Cook-Stefanski SIMEX (`lambda in {0.5, 1.0, 1.5, 2.0}` extrapolated to `lambda = -1`)
// populating `EnsembleTensor::explicit_bias` for hard reflection boundaries (0/180 deg arccos, ||v|| = 0).
namespace Neuralyzer::Diagnostics {
struct SimexConfig {
    MonteCarloConfig base_mc;
    std::vector<double> noise_multipliers{0.5, 1.0, 1.5, 2.0};
};

[[nodiscard]] std::expected<MonteCarloResult, std::string> propagateSimex(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        SimexConfig const & config);
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Propagation/OperatorSmoothingBias.hpp
// Evaluates trial-bootstrap EnsembleTensor over `[N_trials, T_bins]` -> `CollapseTrialTensor -> SmoothTensorAxis`
// while populating `EnsembleTensor::explicit_bias` via twicing / double-smoothing (`K_h * f_hat_h - f_hat_h`),
// plus leave-one-trial-out Poisson/MSE cross-validated bandwidth `h_cv_star`.
namespace Neuralyzer::Diagnostics {
[[nodiscard]] std::expected<PropagatedUncertainty, std::string> propagateTrialBootstrapWithSmoothingBias(
        IPayloadProvider const & base_payloads,
        VersionedEntityId smoothed_target,
        std::size_t num_draws,
        std::uint64_t seed);

[[nodiscard]] std::optional<double> estimateTrialCvOptimalBandwidth(
        TensorData const & per_trial_counts_2d,
        std::span<double const> candidate_bandwidths);
} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered
* *Representing operator smoothing bias & SIMEX bias:* **Selected** an optional `explicit_bias` (`2D [N, C]`) on `EnsembleTensor` consumed transparently by `UncertaintyConsumers::estimateBias()` and `materializeSummaryTensor2D()` (preserving the 5-column `["nominal", "lower", "upper", "sd", "bias"]` contract). **Rejected** creating a bespoke `SmoothingBiasSummary` container outside `PropagatedUncertainty` (which would fracture downstream Parquet export and plot ribbon mappers).

---

### Level 4: Typed Generative Source Noise Models & `MLCore` Provenance Bridge — Breaking the "`sqrt(x)` Illusion"

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/Perturbations/` & `ShadowDag/`):**
    1. **Unifies `RootNoiseModel` in one variant** (evolving `GaussianPerturbation.hpp` / `RootNoiseModels.hpp` rather than creating a duplicate `SourceUncertaintyModel` type) covering `IsotropicGaussianNoise`, `KeypointNoiseModel` (DLC `likelihood`-weighted), `PointProcessErrorModel` (spike-sorting ISI FP drop, amplitude-cutoff FN injection, `ClockTicks` jitter), `IntervalBoundaryErrorModel` (onset/offset `ClockTicks` jitter + bout FP/FN + `Predicted:prob_{class}` threshold-wobble draws), and `ClockSyncJitterModel`.
    2. Extends `CompiledShadowDag` DFS to traverse `OpInputKind::TimeFrameClock` edges so `ClockSyncJitterModel` replays zero-copy (`withTimeFrame(perturbed_tf)`) across multi-clock subgraphs. Clocks carrying `CreateDerivedTimeFrame` / `CreateMaxValueTimeFrame` / `CreateLinearTimeFrame` / `UpsampleTimeFrame` producer `OpNode`s remain pinned base-payload leaf clocks whenever none of their upstream inputs are in `matchedRootVids()`, and replay pure `DerivedTimeFrame` builders via `OverlayPayloadProvider::putClock` when an upstream TTL series or master clock is itself perturbed.
    3. Provides an optional `EntityId`-keyed `UncertaintyRegistry` holding default `RootNoiseModel` priors attached at import or `MLCore` prediction time when `PropagateUncertaintyParams::root_uncertainties` omits explicit per-run overrides.
  * **`MLCore` & `TransformsV2` (`Tier 2` — Fit vs. Frozen-Apply Architectural Split) `[STANDALONE-PREREQ]`:**
    1. **Model Training / Fit (`ICommand`, co-scheduled with [Widget Command Routing `Phase W4`](../Commands/widget_command_routing_roadmap.md)):** Supervised classification and clustering training + `PredictionWriter` route through registered `ICommand`s (never re-trained inside shadow draws), writing `Predicted:{class}` (`DigitalIntervalSeries`) and `Predicted:prob_{class}` (`AnalogTimeSeries`) via `DataManager::writeData(..., ContainerOrigin::Derived)` and committing an `"MLPrediction"` `OpNode` carrying the feature `TensorData` input edge, companion probability-trace `EntityId`, decision threshold, and held-out validation FP/FN metrics in `StepRecipe::params_json`—powering zero-config **pre-DAG root classifier uncertainty** (`IntervalBoundaryErrorModel`).
    2. **Frozen Forward Inference (`TransformsV2` Container Transform, optional mid-DAG bridge):** Mirroring how unsupervised `TensorPCA` / `TensorICA` / `TensorRobustPCA` / `TensorTSNE` already wrap `MLCore` inside `TransformsV2`, evaluating an *already-trained* frozen `MLCore` classifier forward pass (`.predict()`: `TensorData -> AnalogTimeSeries / DigitalIntervalSeries`) can be exposed as a stateless `TransformsV2` container transform (`ApplyFrozenClassifier`), allowing `CompiledShadowDag` to propagate upstream keypoint/sensor noise *through* a mid-pipeline classifier with **zero** new `OpNode` types in `CompiledShadowDag` and automatic `TransformFuzzCatalog` enrollment.
* **Non-Goals / Forbidden Knowledge:** `Point2D<float>` (`Tier 0`) stays `8 B` (`0 B` added for DLC `likelihood`, loaded optionally via `[STANDALONE-PREREQ]` `Point_Data_CSV` companion column loader); `MLCore` does **not** link `Diagnostics` (`MLCore` writes standard `EntityRegistry` `OpNode`s).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `MLCore` | `Tier 2` | **MODIFY:** `output/PredictionWriter.hpp` (`PredictionProvenanceInfo` optional arg emitting `"MLPrediction"` `OpNode`) | `None` (already links `Entity` & `DataManager`) | `PredictionWriter.cpp` + callers |
| `Diagnostics` | `Tier 2` | **NEW:** `Perturbations/RootNoiseModels.hpp`, `Perturbations/{PointProcess,IntervalBoundary,ClockJitter}Perturbation.hpp`, `Uncertainty/UncertaintyRegistry.hpp`<br>**MODIFY:** `ShadowDag/CompiledShadowDag.hpp` (`TimeFrameClock` root support) | `None` | `Diagnostics` + `DataManagerPipelineRunner` leaf |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// MODIFY: src/MLCore/output/PredictionWriter.hpp
// Records "MLPrediction" OpNode linking feature TensorData -> Predicted:{class} & Predicted:prob_{class}
// with held-out validation metrics serialized in StepRecipe::params_json (0 Diagnostics dependency).
namespace MLCore {
struct PredictionProvenanceInfo {
    VersionedEntityId feature_tensor_vid{};
    double nominal_probability_threshold = 0.5;
    std::optional<double> validation_false_positive_rate{};
    std::optional<double> validation_false_negative_rate{};
};

[[nodiscard]] PredictionWriterResult writePredictions(
        DataManager & dm,
        PredictionOutput const & output,
        std::vector<std::string> const & class_names,
        PredictionWriterConfig const & config = {},
        std::optional<PredictionProvenanceInfo> const & provenance = std::nullopt);
} // namespace MLCore

// NEW: src/Diagnostics/Perturbations/RootNoiseModels.hpp
// Single unified RootNoiseModel variant consumed by MonteCarloPropagator & UncertaintyRegistry.
namespace Neuralyzer::Diagnostics {

struct KeypointNoiseModel {
    double isotropic_sd_px = 1.0;        ///< 1D per-axis coordinate SD (use euclideanMeanErrorToPerAxisSd for RMSE papers)
    double shared_offset_sd_px = 0.0;    ///< Once-per-realization landmark/calibration offset SD
    double ar1_rho = 0.0;                ///< Temporal autocorrelation across frames in [0, 1)
    EntityId likelihood_trace_id{0};     ///< Optional companion confidence trace scaling per-frame SD
};

struct PointProcessErrorModel {
    double false_positive_prob = 0.0;    ///< Fraction of ISI-contaminated putative spikes dropped per draw
    double false_negative_rate_hz = 0.0; ///< Missed-spike / amplitude-cutoff Poisson injection rate
    /// Perturbed unbound shadow draws construct bulk `DigitalEventSeries(vector<TimeFrameIndex>)`
    /// (or mutate in physical `ClockTicks`) since naked `TimeFrameIndex` mutators are private.
    ClockTicks timing_jitter_sd_ticks{0};
};

struct IntervalBoundaryErrorModel {
    ClockTicks onset_jitter_sd_ticks{0};
    ClockTicks offset_jitter_sd_ticks{0};
    double false_positive_interval_prob = 0.0; ///< Held-out validation false-bout rate
    double false_negative_interval_prob = 0.0; ///< Held-out validation missed-bout rate
    /// Optional companion AnalogTimeSeries probability trace (auto-discovered from "MLPrediction" OpNode
    /// when EntityId{0}) driving confidence-weighted bout/boundary realizations around nominal threshold.
    EntityId probability_trace_id{0};
    double threshold_calibration_sd = 0.0;
};

struct ClockSyncJitterModel {
    /// Replayed via OverlayPayloadProvider::putClock; sub-frame ClockTicks linear interpolation
    /// on continuous AnalogTimeSeries is introduced here (Phases 6A-Level 3 use causal
    /// AnalogTimeSeries::getAtTime(ClockTicks, ClockLookupMode)).
    ClockTicks monotonic_ttl_jitter_sd_ticks{0};
};

using RootNoiseModel = std::variant<
        IsotropicGaussianNoise,
        KeypointNoiseModel,
        PointProcessErrorModel,
        IntervalBoundaryErrorModel,
        ClockSyncJitterModel>;
} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered
* *Noise model representation:* **Selected** evolving one unified `RootNoiseModel` variant in `Diagnostics/Perturbations/` used identically by explicit `PropagateUncertaintyParams` and default `UncertaintyRegistry` lookups. **Rejected** maintaining separate `RootNoiseModel` (Level 1) and `SourceUncertaintyModel` (Level 4) variants.
* *`MLCore` integration (`Fit` = `ICommand`, `Frozen Apply` = `TransformsV2`):* **Selected** routing stateful model training + `PredictionWriter` through `Phase W4` `ICommand`s emitting `"MLPrediction"` `OpNode`s (for root `IntervalBoundaryErrorModel` uncertainty) while representing optional mid-DAG frozen `.predict()` evaluation as a stateless `TransformsV2` container transform (reusing the `TensorPCA`/`TensorICA` pattern so `CompiledShadowDag` stays strictly `"TensorDesign"` + `TransformsV2`). **Rejected** teaching `CompiledShadowDag` a bespoke `"MLInference"` `OpNode` category or re-training models inside Monte Carlo shadow draws.

---

### Level 5: Hierarchical/Population Consumers, Lossless R Handoff, Progressive Ambient GUI, & Statistical Calibration Gate

* **Co-Implemented With:** [`Entity Phase 6B`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) (wiring Tier-1 `GroupRole::ContainerCohort` into `TensorDesign` v2 `RowSourceKind::EntityGroup` + `TrialEvokedRateContrast`, and `OpInputKind::ConditionFactor` into unary `TransformsV2::ResidualizeTensorByCondition`).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/algorithms/EmpiricalBayesShrinkage/`) `[STANDALONE-PREREQ]`:** Owns `< 5 ms` Armadillo fixed-grid scale-mixture EM (`ashr`-style normal mixture deconvolution) as a standard `TensorData [M_units, 2] -> TensorData [M_units, 4]` container transform over `RowType::EntityId` `ContainerCohort` tables (`["nominal", "sd"] -> ["shrunk_effect", "posterior_sd", "lfsr", "responder_prob"]`), keeping population posteriors inspectable in `TensorInspector`, exportable to `.parquet`/R, and groupable in `EntityGroupManager`.
  * **`DiagnosticsContracts` (`Tier 2` — `src/Diagnostics/Contracts/DiagnosticNote.hpp`):** Owns zero-Qt pre-analytical QC note value types pairing plain-language experimental messages (naming live `DataManager` keys) with an optional one-click `remedy_command_json` and an instructional `concept_doc_slug` linking directly to the relevant Level 1–5 tutorial / statistical concept.
  * **`Diagnostics` (`Tier 2` — `Analysis/PreAnalyticalAudit.hpp`, `Export/RStarterGenerator.hpp`):** Owns `< 1 ms` closed-form pre-flight audits (`< LLOQ` $\bar{\lambda}\Delta t < 1$, $T_{\mathrm{base}} / \tau_{\mathrm{ACF}} < 3$, single-trial vs. bin-mean $R^2$ gap, condition-mean dominance, `IntervalTensor` physical-bound spillover, and **non-blocking unmodeled-upstream-input warnings** whenever ancestor roots/classifiers lack attached uncertainty—never failing like Stan or silently hallucinating priors, instead clearly labeling *"Trial spread only — upstream uncertainty on `<keys>` not tracked"* with a 1-click option to estimate/set calibration) and deterministic `.R` `brms` / `brm_multiple()` / `mgcv` / `ashr` starter-script templating from `ProvenanceDag`.
  * **`CorePlotting` (`Tier 2` — `src/CorePlotting/Mappers/ConfidenceBandMapper.hpp`) `[STANDALONE-PREREQ]`:** Maps any 2D summary `TensorData` (`["nominal", "lower", "upper", "sd", ("bias")]`) to inner CI ribbon + outer $\sqrt{\mathrm{sd}^2 + \mathrm{bias}^2}$ RMSE bias-halo scene geometry (**zero** link dependency on `Diagnostics` or `DiagnosticsContracts`).
  * **`WhiskerToolbox` (`Tier 3` — `Plots/Common/{DiagnosticPillWidget,UncertaintyPreviewController}.hpp`):** Drives progressive 3-stage interactive previews over a single unnamed `bindDetachedPreview` `TensorData` slot (`Stage 0 < 1 ms`: nominal curve + closed-form `PreAnalyticalAudit` pills on slider move; `Stage 1 ~50–250 ms`: debounced `DeltaIntervalPropagator` ribbon when pointwise; `Stage 2` on slider release: `std::stop_token`-cancellable multi-threaded `MonteCarloPropagator`), with one-click `[Compare With vs. Without]` overlay toggle and instructional doc deep-link.
  * **`test_diagnostics_all` (`Test` — `tests/Diagnostics/test_statistical_calibration.test.cpp`):** Complements `ShadowOracle` structural `Laws U1–U4` with finite-noise statistical calibration gates driven by `DataSynthesizer` (null $\theta = 0$ $p$-value uniformity under IAAFT/trial-swap surrogates, frequentist CI coverage in smooth interiors, and `EmpiricalBayesShrinkage` responder-share $\pi_1$ recovery).
* **Non-Goals / Forbidden Knowledge:** Zero mixed-effects GLMM solvers or MCMC samplers in C++ (formal modeling stays in R); `CorePlotting` never links `Diagnostics`; ambient previews never spawn named `DataManager` keys until the user clicks "Pin / Export Uncertainty".

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `TransformsV2` | `Tier 2` | **NEW:** `algorithms/EmpiricalBayesShrinkage/EmpiricalBayesShrinkage.hpp` | `None` (already links Armadillo & `TensorData`) | `TransformsV2` only |
| `DiagnosticsContracts` | `Tier 2` | **NEW:** `Contracts/DiagnosticNote.hpp` | `None` (STL only) | `Diagnostics` + `DiagnosticPillWidget` |
| `Diagnostics` | `Tier 2` | **NEW:** `Analysis/PreAnalyticalAudit.hpp`, `Export/RStarterGenerator.hpp` | `None` | `Diagnostics` + `WhiskerToolbox` leaf |
| `CorePlotting` | `Tier 2` | **NEW:** `Mappers/ConfidenceBandMapper.hpp` (consumes `TensorData` only) | **`None` (`0` `Diagnostics` dependency)** | `CorePlotting` + plot widgets |
| `WhiskerToolbox` | `Tier 3` | **NEW:** `Plots/Common/DiagnosticPillWidget.hpp`, `Plots/Common/UncertaintyPreviewController.hpp` | `+ WhiskerToolbox::Diagnostics` (if not already linked) | Leaf plot widgets only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/TransformsV2/algorithms/EmpiricalBayesShrinkage/EmpiricalBayesShrinkage.hpp
// Deconvolves [M_units, 2] ("nominal", "sd") RowType::EntityId cohort summary TensorData into
// [M_units, 4] ("shrunk_effect", "posterior_sd", "lfsr", "responder_prob") in < 5 ms via Armadillo EM.
namespace Neuralyzer::Transforms::V2 {
struct EmpiricalBayesShrinkageParams {
    std::size_t estimate_col = 0;
    std::size_t se_col = 1;
    bool estimate_empirical_null_shift = true; ///< Calibrates simultaneous probe background (mu_0, tau_0)
    std::size_t num_scale_grid_components = 16;
};
} // namespace Neuralyzer::Transforms::V2

// NEW: src/Diagnostics/Contracts/DiagnosticNote.hpp
namespace Neuralyzer::Diagnostics {

enum class DiagnosticSeverity : std::uint8_t { Passed = 0, Info = 1, AmberWarning = 2 };

struct DiagnosticNote {
    DiagnosticSeverity severity = DiagnosticSeverity::Info;
    std::string headline;              ///< Plain-language clinical badge (e.g. "Bins Too Narrow for Firing Rate (< LLOQ)")
    std::string plain_explanation;     ///< 1-2 sentences naming the user's DataManager keys (zero statistical jargon)
    std::string concept_doc_slug;      ///< Instructional link (e.g. "shot_noise_small_bins" or "Concept 8")
    std::optional<std::string> remedy_label;        ///< e.g. "Split Kernel at t = 0"
    std::optional<std::string> remedy_command_json; ///< Serialized ICommand / pipeline override for 1-click preview
};
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Analysis/PreAnalyticalAudit.hpp
namespace Neuralyzer::Diagnostics {
/// Fast (< 1 ms) closed-form pre-analytical checks over a target container's ProvenanceDag,
/// CouplingStencil, DerivedPropertyCache tags, and any attached "PropagateUncertainty" summary tensors
/// discovered via `EntityRegistry::findConsumerOps(target_vid, "PropagateUncertainty")`.
[[nodiscard]] std::vector<DiagnosticNote> runPreAnalyticalAudit(
        DataManager const & dm,
        VersionedEntityId target_vid);
} // namespace Neuralyzer::Diagnostics

// NEW: src/CorePlotting/Mappers/ConfidenceBandMapper.hpp
// Pure TensorData -> ribbon geometry mapper (0 Diagnostics link dependency).
namespace CorePlotting {
struct ConfidenceBandVertices {
    std::vector<float> x_coords;
    std::vector<float> inner_lower;      ///< From "lower" column
    std::vector<float> inner_upper;      ///< From "upper" column
    std::vector<float> outer_rmse_lower; ///< Populated when "sd" + "bias" columns exist: nominal - z * sqrt(sd^2 + bias^2)
    std::vector<float> outer_rmse_upper;
};

[[nodiscard]] std::optional<ConfidenceBandVertices> mapSummaryTensorToConfidenceBands(
        TensorData const & summary_2d,
        double rmse_z_multiplier = 1.96);
} // namespace CorePlotting
```

#### 4. Alternatives Considered
* *Population mixture deconvolution container:* **Selected** implementing per-unit Empirical Bayes shrinkage as a standard `TransformsV2` container transform (`TensorData [M, 2] -> TensorData [M, 4]` preserving `RowType::EntityId`). **Rejected** inventing a custom `PopulationDeconvolutionResult` container invisible to `TensorInspector`, `SaveData`, and `EntityGroupManager`.
* *Plot ribbon & interactive preview coupling:* **Selected** keeping `CorePlotting::ConfidenceBandMapper` pure `TensorData`-in / vertices-out (`0` `Diagnostics` dependency) and driving live GUI slider previews through a single unnamed `bindDetachedPreview` `TensorData` slot with 3-stage progressive promotion (`PreAnalyticalAudit` $\to$ `DeltaInterval` $\to$ cancellable `MonteCarlo`). **Rejected** spawning named `DataManager` keys on every slider movement or blocking the Qt UI thread on 64-draw Monte Carlo runs.

# Propagated Uncertainty & Diagnostics — 5-Level Strategy/Variant Roadmap

> **Status:** Active implementation plan for [Uncertainty Quantification & Pre-Analytical Diagnostics](../../concepts/uncertainty_and_diagnostics.qmd) and [Uncertainty Quantification, Experimental Gotchas, & Diagnostics](experimental_gotchas_and_uncertainty.qmd), co-scheduled alongside [Entity & Lineage System v2 (`Phase 6`)](../Entity/entity_lineage_v2_roadmap.md) and [`ShadowOracle` v2 (`Phase S5`; `Phases S1–S4` complete)](../Entity/shadow_oracle_v2_roadmap.md).  
> **Completed Foundation (`Archived` in [entity_lineage_v2_completed.md](../Entity/entity_lineage_v2_completed.md)):**
> - [x] **Entity Track A (`Phases 0–3`), Track B `Phases 4–5` (`Steps 4.1–4.2, 5.1–5.4e`), & `ShadowOracle` v2 (`Phases S1–S4`: `27 / 27` core `CommandRegistry` completeness + `ICommandObserver` + 100% `ElementRegistry` metamorphic lineage coverage)** — `12 B` `EntitySlot` arena, `ContainerIdentity` + `bindDetachedPreview`, `IPayloadProvider` & `OverlayPayloadProvider`, `LazyEntityIdIndex`, `<= 4 KB` CoW views (`withTimeFrame`), compact `IndexMappings` + `CouplingStencil` + `@defgroup EntityMutationReceipts` (`SortedSpliceReceipt`, `RemovalReceipt`, `TransferReceipt`, `CopyReceipt`), zero-copy `owning*Span()` retirement/revisions, bipartite `ProvenanceDag` `OpNode` arena (`EntityRegistry::findProducerOp`, `OpInputKind`, `mapping_input_slot`, `merkle_hash`), batched `TypedParamExecutor::executeBatch`, `CloneData` + `CopyByEntityIds`, and Mermaid/DOT/JSON DAG exporters.
> - [x] **Tier-2 `Diagnostics/Sampling/` (`SobolSequence`, `ParameterPerturbation`, `TransformSensitivityRegistry`)** — Live in `src/Diagnostics/Sampling/` above Tier-0 `FieldAnnotations` & intrinsic `FieldTypes.hpp` (`SampleRateHz`, `PositiveDouble`, `ChannelIndex`, `RandomSeed`).
> - [x] **Tier-1 3D `TensorData` (`ArmadilloTensorStorage` `arma::fcube`) + 2D/3D IO (`.npy`, `.csv`, `.parquet`)** — Live in `src/DataObjects/Tensors/TensorData.hpp` and `src/IO/formats/{Numpy,CSV,Parquet}/` (full N-D C-order `.npy`, rank-guarded + opt-in long-form 3D `.csv`, Snappy 2D/3D `.parquet`).
> - [x] **Level-1 Core Propagation Stack (`DiagnosticsContracts`, `UncertaintyStore`, `UncertaintyConsumers`, `CompiledShadowDag`, `GaussianPerturbation`, `CoordinateShiftPerturbation`, `MonteCarloPropagator`, `DeltaIntervalPropagator`, & `PropagateUncertainty` CLI command)** — Live in `src/Diagnostics/` and wired into `DataManagerPipelineRunner` (verified end-to-end across a 2-hop `BuildTensorDesign -> TensorThreePointAngle` DAG on $N = 50{,}000$ frames with `0` `EntityRegistry` slot allocations, `RenameData` invariance, `10.48×` Delta-interval speedup, and clear nonlinear boundary contrast at $2^\circ$). See [3-Keypoint Angle Uncertainty Pilot](keypoint_angle_uncertainty_pilot_roadmap.md) for receipts.
> - [x] **Command Observer `Phases C1–C4` ([command_observer_roadmap.md](../Commands/command_observer_roadmap.md))** — Implemented; widget migration tracked in [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).  
> **Active Next Milestones (`🟢 Zero Conflict With Entity Phase 6 / ShadowOracle S4 / Widget Routing`):**
> 1. **Finish Level 1:** Complete Gate 6 (`cross_step_measurement_propagation.qmd` Before-vs-After figure), add `SobolParameterPropagator` (`ParameterPerturbation` + `CompiledShadowDag` → `pipeline_parameter_sensitivity.qmd`, Gotcha 9), and optional multi-threaded draw execution.
> 2. **Begin Level 2:** Within-observation autocorrelation ($\tau_{\mathrm{ACF}}$, $N_{\mathrm{eff}}$, uncropped signal dispersion) + upstream IAAFT surrogate strategy powering [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd).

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
3. **External Tier-2 Ownership (`0 B` on Tier-1 `DataObject`s):**
   * `UncertaintyStore` in Tier-2 `Diagnostics` maps `(VersionedEntityId target, std::string source_label)` → `PropagatedUncertainty` (e.g., `"input_measurement"`, `"pipeline_parameters"`, `"iaaft_null"`). It survives `RenameData`, works on detached previews, auto-invalidates on `edit_version` increments, and leaves Tier-1 `TensorData` / `AnalogTimeSeries` completely unaware of uncertainty.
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
| **1** *(Core Shipped; Docs & Sobol Remaining)* | **Shared `CompiledShadowDag` + two input-perturbation strategies:** `DeltaIntervalPropagator` (`IntervalTensor`, coordinate-wise central differences) + `MonteCarloPropagator` (`EnsembleTensor`), `UncertaintyStore`, `UncertaintyConsumers` (`extractBounds`, `extractStandardError`, `estimateBias`, `materializeSummaryTensor2D`), `PropagateUncertainty` CLI, + remaining `SobolParameterPropagator` (`SobolSequence`) | Step-1 measurement noise lost in Step 2; cheap linearized `IntervalTensor` vs. `EnsembleTensor` on nonlinear steps (3-keypoint angle near $0^\circ$/$180^\circ$) & joint $\pm 10\%$ Sobol cliffs (Gotcha 9) | `cross_step_measurement_propagation.qmd` *(Gate 6)*<br>`pipeline_parameter_sensitivity.qmd` |
| **2** | **Within-observation autocorrelation:** $\tau_{\mathrm{ACF}}$ / $N_{\mathrm{eff}}$ & uncropped signal dispersion estimator + `CouplingStencil` DOF scaling + IAAFT upstream surrogate strategy producing a null `EnsembleTensor` | Slow-indicator baseline SD collapse (Gotcha 7); terminal row shuffling destroying ACF & overlap (Gotcha 2) | [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd)<br>`upstream_surrogate_nulls.qmd` |
| **3** | **End-to-end bias strategies:** `UnscentedSigmaPointStrategy` (`SigmaPointTensor`), SIMEX multi-scale extrapolation, bootstrap/jackknife bias on `EnsembleTensor`, and double-smoothing / split-at-$t=0$ counterfactuals | Kernel over-smoothing & acausal $t = 0$ bleed (Gotcha 6); nonlinear propagation shift (`arccos` near $0^\circ$) where `IntervalTensor` fails | [`psth_oversmoothing_bleed.qmd`](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd)<br>`nonlinear_propagation_bias.qmd` |
| **4** | **Typed generative source models (`UncertaintyRegistry`):** root noise specifications feeding straight into Level 1–3 strategies (Poisson counts & spike-sorting FP/FN/jitter; interval onset/offset timing jitter; **composite ML-classifier intervals combining timing jitter + FP/FN**) | Small-bin shot noise (Gotcha 5 `< LLOQ`); noisy trigger/boundary splaying vs. smoothing; ML-classifier state-boundary leakage (Gotcha 1) | `shot_noise_small_bins.qmd`<br>`timing_jitter_and_classifier_noise.qmd`<br>`state_boundary_leakage.qmd` |
| **5** | **Hierarchical & population consumers + GUI:** trial/condition variance decomposition (`Entity Phase 6` `PerTrialRateCheckpoint`), `< 5 ms` Empirical Bayes deconvolution over `{nominal_i, sd_i}`, R `brms`/`ashr` export, & `CorePlotting` ribbon mapper | Double averaging & shape overfit (Gotcha 3); condition stereotypy (Gotcha 4); `p < 0.05` population counting (Gotcha 8) | `double_averaging_overfit.qmd`<br>`condition_stereotypy_confounding.qmd`<br>`population_mixture_deconvolution.qmd` |

---

## 3. Cumulative Implementation Plan (`Levels 1–5`)

### Level 1 (`Core Input-Propagation Shipped ✅`; Sobol Parameter Sweep & Case-Study Pages Remaining): `CompiledShadowDag`, `Perturbations/`, `Propagation/`, `UncertaintyConsumers`, & CLI

#### 1. Shipped Module Architecture & Secrets (Parnas)
* **Completed (`src/Diagnostics/`):**
  * **`DiagnosticsContracts` (`Tier 2` Static — `src/Diagnostics/Contracts/PropagatedUncertainty.{hpp,cpp}`):** Forward-declares `TensorData` (`PRIVATE WhiskerToolbox::TensorData`) so downstream headers pay zero `TensorData` include cost. Defines `PropagatedUncertainty = std::variant<EnsembleTensor, IntervalTensor>` (`SigmaPointTensor` deferred to Level 3).
  * **`Uncertainty/UncertaintyStore.{hpp,cpp}`:** External `(VersionedEntityId, source_label) -> PropagatedUncertainty` sidecar (`0 B` on Tier-1 objects, survives `RenameData`, auto-invalidates on `edit_version` mismatch).
  * **`Consumers/UncertaintyConsumers.{hpp,cpp}`:** Contiguous Armadillo/Dense `std::visit` consumers (`extractBounds` with type-7 linear quantiles and Gaussian z-rescaling, `extractStandardError` with Welford `ddof = 1` / half-width SD, `estimateBias` returning `std::nullopt` for `IntervalTensor`, and `materializeSummaryTensor2D` emitting 4- or 5-column 2D `TensorData` preserving all 4 `RowType`s for direct `.csv`/`.parquet`/`.npy` export).
  * **`ShadowDag/CompiledShadowDag.{hpp,cpp}`:** PIMPL, strategy-agnostic, noise-agnostic subgraph compiler (`EntityRegistry::findProducerOp` iterative DFS) + single-pass `evaluateOnce(OverlayPayloadProvider &)` replaying slot-indexed `"TensorDesign"` and unary `TransformsV2` `OpNode`s with `0` `EntityRegistry` slot allocations.
  * **`Perturbations/`:** Focused per-container perturbation modules (`GaussianPerturbation.{hpp,cpp}` + `RootNoiseModel` variant; `CoordinateShiftPerturbation.{hpp,cpp}`).
  * **`Propagation/`:** Strategy modules driving `CompiledShadowDag` — `MonteCarloPropagator.{hpp,cpp}` (`EnsembleTensor`) and `DeltaIntervalPropagator.{hpp,cpp}` (`IntervalTensor`, first-order coordinate-wise central differences avoiding multi-input rigid-translation cancellation).
  * **`Commands/PropagateUncertainty.{hpp,cpp}` + `register_diagnostics_commands.{hpp,cpp}`:** Wired into `DataManagerPipelineRunner/main.cpp` (`strategy: "ensemble" | "interval"`, producing 2D summary + optional 3D draws/bounds tensors saved via standard `saves[]`).
* **Remaining Level-1 Sub-Steps (`Steps 1.5–1.7`):**
  * [x] **Steps 1.1–1.4 (Core Level-1 Input Propagation — *Completed via 3-Keypoint Pilot Phases 1–3*):** `DiagnosticsContracts`, `UncertaintyStore`, `UncertaintyConsumers`, `CompiledShadowDag`, `GaussianPerturbation`, `CoordinateShiftPerturbation`, `MonteCarloPropagator`, `DeltaIntervalPropagator`, `PropagateUncertainty` CLI command, and 2D/3D `.npy`/`.csv`/`.parquet` IO.
  * [ ] **Step 1.5 (`🟢 Next` — Level-1 Pilot Case Study + Multi-Threading):** Complete Gate 6 (`docs/learning-resources/uncertainty/cross_step_measurement_propagation.qmd`, Before-vs-After figure contrasting Nominal vs. `IntervalTensor` vs. `EnsembleTensor` rendered via `uv` + `matplotlib` with Quarto `freeze: auto`), and optionally add thread-pool / `std::stop_token` parallelism to `MonteCarloPropagator` (each draw already writes to a disjoint slice).
  * [ ] **Step 1.6 (Level-1 Propagation Guardrails, Shared Step-1 Offset Noise, & Provenance Continuity):**
    * **`CouplingStencil` Guard on `DeltaIntervalPropagator`:** Uniform whole-series coordinate shifting (`x_t -> x_t + h` for all `t`) is mathematically exact only on `PointwiseCoupling` subgraphs (otherwise temporal finite differences and zero-DC filters cancel to `0.0`). Expose composed path `CouplingStencil`s on `CompiledShadowDag` and reject `"interval"` (directing callers to `"ensemble"` or `WindowStencil::noise_variance_gain`) whenever temporal or `GlobalMomentCoupling` edges are traversed.
    * **Shared Step-1 Offset vs. Per-Sample IID Noise:** Extend `RootNoiseModel` / `RootUncertaintyInput` with `shared_offset_sd` (1 draw per realization broadcast across frames alongside per-frame `isotropic_sd`), directly powering Concepts 3 & 4 in [statistical_concepts_for_neuroscience.qmd](statistical_concepts_for_neuroscience.qmd).
    * **Provenance & Sidecar Continuity + Fuzz Enrollment:** Emit a `ProvenanceDag` `OpNode` for tensors materialized by `PropagateUncertainty`, populate `UncertaintyStore` when hosted, and enroll `BuildTensorDesign` + `PropagateUncertainty` in `ShadowOracle` `CommandFuzzCatalog`.
  * [ ] **Step 1.7 (`SobolParameterPropagator` & Fixed-Estimand Projection — Gotcha 9):** Add a per-draw parameter-override seam + `row_pipeline_json` / `pipeline_value_bindings` support and fixed-grid / fixed-estimand `[1, P]` projection (for variable-cardinality threshold draws $N^{(k)} \neq N$) in `CompiledShadowDag`; add `Propagation/SobolParameterPropagator.{hpp,cpp}` wiring `Sampling/SobolSequence` + `Sampling/ParameterPerturbation` + `TransformSensitivityRegistry` while retaining the `[K, D_knobs]` parameter design matrix for metamodel / Morris Tornado attribution; and author `docs/learning-resources/uncertainty/pipeline_parameter_sensitivity.qmd`.

---

### Level 2: Within-Observation Autocorrelation ("Uncertainty Coming From Inside the House")

* **Core Capability Added:**
  * Lightweight autocorrelation / effective-sample analyzer (`tau_acf`, `n_effective`, uncropped `signal_dispersion` strictly distinct from mean SEM) + `CouplingStencil::noise_variance_gain` propagation across `OpNode` edges.
  * **Upstream Surrogate Strategy** (IAAFT phase randomization for `AnalogTimeSeries`, bout-preserving permutation for interval-gated traces) running through Level 1's `CompiledShadowDag` to produce a null **`EnsembleTensor`** stored under source label `"iaaft_null"` / `"bout_null"`.
* **Dominant-Mode Case Studies (Co-Integrated With `Entity Phase 6` Tier-2 `EventRateEstimation` & Peri-Event `TensorDesign`):**
  * [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd) *(Gotcha 7: slow GCaMP $\tau \approx 1\text{ s}$ autocorrelation + uncropped signal dispersion vs. mean SEM—contrasting a naive Python script against Neuralyzer's standard `TensorDesign` + `Diagnostics` pipeline without adding `"LegacyWrongMode"` to C++)*.
  * `upstream_surrogate_nulls.qmd` *(Gotcha 2: comparing terminal row shuffle against an upstream IAAFT `EnsembleTensor`)*.

---

### Level 3: End-to-End Bias Strategies (`SigmaPointTensor`, SIMEX, Double-Smoothing, & Counterfactuals)

* **Core Capability Added:**
  * **`UnscentedSigmaPointStrategy` → `SigmaPointTensor`** ($2d + 1$ deterministic weighted DAG passes recovering both covariance and 2nd-order nonlinear bias cheaply).
  * **SIMEX multi-scale extrapolation** (running `CompiledShadowDag` at noise scales $\lambda \in \{0, 0.5, 1, 2\}$ and extrapolating to $\lambda = -1$ for MLE measurement-error bias estimation).
  * **Operator smoothing bias & boundary counterfactuals:** Double-smoothing ($K_h * \hat{f}_h - \hat{f}_h$) over Tier-2 `EventRateEstimation` (`Entity Phase 6` `Step 6.2`), leave-one-trial-out CV bandwidth $h_{\mathrm{CV}}^*$, and symmetric vs. split-at-$t=0$ counterfactual comparison.
* **Dominant-Mode Case Studies:**
  * [`psth_oversmoothing_bleed.qmd`](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd) *(Gotcha 6: kernel bias halo + split-at-$t=0$ counterfactual)*.
  * `nonlinear_propagation_bias.qmd` *(Contrasting `IntervalTensor` [missing bias] vs. `SigmaPointTensor` vs. `EnsembleTensor` on 3D `arccos` near $0^\circ$)*.

---

### Level 4: Typed Generative Source Noise Models (Before Step 1)

* **Core Capability Added:**
  * `src/Diagnostics/Uncertainty/UncertaintyRegistry.hpp`: External `EntityId`-keyed sidecar mapping root `ContainerEntity` / `TimeFrameEntity` IDs to modality-specific generative noise models that feed straight into Level 1–3 strategies:
    1. **`PointProcessErrorModel` (`DigitalEventSeries`):** Discrete Poisson counting noise $\lambda / \Delta t$ (Gotcha 5 `< LLOQ` + excess-variance de-attenuation) + spike-sorting false positives, false negatives, and spike-timing jitter.
    2. **`IntervalBoundaryErrorModel` (`DigitalIntervalSeries`):** Onset/offset boundary timing jitter (splaying out PSTHs—directly contrasting with Level 3 smoothing!) **plus** false-positive / false-negative interval probabilities modeling realistic **ML-classifier interval outputs** (HMM / deep learning).
    3. **`KeypointNoiseModel` & `ClockSyncJitterModel`:** Isotropic/AR(1) keypoint noise weighted by optional DLC `likelihood` (opt-in in `Point_Data_CSV.hpp`, `0 B` on `Point2D<float>`) + zero-copy `<= 4 KB` `withTimeFrame(perturbed_tf)` clock jitter.
* **Dominant-Mode Case Studies:**
  * `shot_noise_small_bins.qmd` *(Gotcha 5 + `(spike_count, exposure_sec)` R Poisson GLM handoff)*.
  * `timing_jitter_and_classifier_noise.qmd` *(Trigger/onset timing jitter vs. smoothing, and composite ML-classifier FP/FN + jitter)*.
  * `state_boundary_leakage.qmd` *(Gotcha 1: propagating composite ML-classifier interval noise through a contact-gated regression via `EnsembleTensor` collapses the spurious slope automatically)*.

```cpp
// NEW (Level 4): src/Diagnostics/Uncertainty/UncertaintyRegistry.hpp
namespace Neuralyzer::Diagnostics {
struct KeypointNoiseModel {
    double isotropic_sd_px = 1.0;
    double shared_offset_sd_px = 0.0; ///< Constant-across-session landmark/calibration offset (Concepts 3-4)
    double ar1_rho = 0.0;
    std::shared_ptr<std::vector<float> const> per_element_likelihood{};
};
struct PointProcessErrorModel {
    double false_positive_prob = 0.0;
    double false_negative_rate_hz = 0.0;
    ClockTicks timing_jitter_sd_ticks{0};
};
struct AnalogNoiseModel {
    double noise_sd = 0.0;
    double shared_offset_sd = 0.0; ///< Shared session/baseline calibration offset
    double ar1_rho = 0.0;
};
struct IntervalBoundaryErrorModel {
    ClockTicks onset_jitter_sd_ticks{0};
    ClockTicks offset_jitter_sd_ticks{0};
    double false_positive_interval_prob = 0.0; ///< Composite ML-classifier false bouts
    double false_negative_interval_prob = 0.0; ///< Composite ML-classifier missed bouts
};
struct ClockSyncJitterModel { ClockTicks monotonic_ttl_jitter_sd_ticks{0}; };

using SourceUncertaintyModel = std::variant<
        KeypointNoiseModel, PointProcessErrorModel, AnalogNoiseModel,
        IntervalBoundaryErrorModel, ClockSyncJitterModel>;

class UncertaintyRegistry {
public:
    void setModel(EntityId container_or_clock_id, SourceUncertaintyModel model);
    [[nodiscard]] std::optional<SourceUncertaintyModel> findModel(EntityId container_or_clock_id) const;
    void removeModel(EntityId container_or_clock_id);
};
} // namespace Neuralyzer::Diagnostics
```

---

### Level 5: Hierarchical & Population Consumers + Ambient GUI Integration

* **Co-Implemented With:** [`Entity Phase 6`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract--per-trial-checkpoint-leases) (`AxisScale`, `RowType::ContainerCohort`, `SufficiencyBundlePreset`, Tier-2 Qt-free `EventRateEstimation` extraction with `PerTrialRateCheckpoint` & `std::throw_with_nested` removal, and `OpInputKind` / `mapping_input_slot` emission).
* **Core Capabilities Added:**
  * **Hierarchical trial & condition decomposition:** Compare single-trial variance vs. collapsed-mean variance via leased `PerTrialRateCheckpoint` (Gotcha 3), and condition-mean vs. within-condition residual variance via `OpInputKind::ConditionFactor` + `TensorDesign` `SubtractConditionMean` preset + trial-swap `EnsembleTensor` (Gotcha 4).
  * **Population Empirical Bayes consumer (`src/Diagnostics/Population/EmpiricalBayesMixture.hpp`):** `< 5 ms` Armadillo EM operating directly on `{nominal, extractStandardError(u)}` across a `ContainerCohort` (Gotcha 8: noise-corrected responder prevalence, empirical null baseline $(\hat{\mu}_0, \hat{\tau}_0)$, and 2D conjunctive enrichment).
  * **Lossless R Handoff (`Export/RStarterGenerator.hpp` & `PlotDataExport`):** Links only `DiagnosticsContracts`; exports `(spike_count, exposure_sec)`, `<col>_meas_sd` from `extractStandardError`, full `EnsembleTensor::draws` for `brms::brm_multiple()`, and `ashr` `.R` starters.
  * **Ambient GUI (`CorePlotting` & `WhiskerToolbox`):**
    * `CorePlotting/Mappers/ConfidenceBandMapper.hpp` links **only `DiagnosticsContracts`**, mapping `ExtractedBounds` + optional `estimateBias` halo + null `EnsembleTensor` reference band into OpenGL & `PlottingSVG` batches.
    * `WhiskerToolbox/Plots/Common/DiagnosticPillWidget.hpp` renders non-exclusive `DiagnosticNote` summaries with zero statistical math in Qt widget `.cpp` files.
* **Dominant-Mode Case Studies:**
  * `double_averaging_overfit.qmd` *(Gotcha 3)*, `condition_stereotypy_confounding.qmd` *(Gotcha 4)*, and `population_mixture_deconvolution.qmd` *(Gotcha 8)*.

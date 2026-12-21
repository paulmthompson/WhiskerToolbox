# Propagated Uncertainty & Pre-Analytical Diagnostics — TDD Roadmap (Post-Entity-v2 Parallel Edition)

> **Status:** Active architecture & test-driven implementation plan for [Experimental Gotchas & Design-Matrix Diagnostics](experimental_gotchas_and_uncertainty.qmd), co-scheduled in **four parallelizable waves (`Waves 1–4`)** alongside [Entity & Lineage System v2 Roadmap (`Track B Phases 4–6`)](../Entity/entity_lineage_v2_roadmap.md) and [`ShadowOracle` v2 Roadmap (`Phases S3–S5`)](../Entity/shadow_oracle_v2_roadmap.md).  
> **Foundation Already Live (`Entity Track A Phases 0–3` ✅ Done):** 12-byte `EntityRegistry` arena, `ContainerIdentity` + single-slot 60 FPS `bindDetachedPreview`, `ContainerOrigin`, `IPayloadProvider` & thread-local `OverlayPayloadProvider` (`putPayload` / `putClock` + container-authoritative `resolveEntityClockTicks`), `LazyEntityIdIndex` (Tier 0/1/2), $O(\log N)$ `prefix_max_end` overlapping intervals, `<= 4 KB` zero-copy CoW views (`createView` / `createFullView` / `withTimeFrame`), `TensorData` `RowType::EntityId`, and `EntityGroupManager` (`ConditionFactor` + `ContainerCohort`).  
> **Immediate Parallel Entry Point (`🟢 Wave 1 Ready Today`):** **`Phase D1` (`Steps D1.1–D1.5`)** and standalone perturbation/surrogate unit kernels (**`Step D3.3a`**) have **zero dependency on `OpNode` (`Entity Phase 5`)** and can begin immediately in parallel with [`ShadowOracle` `Phase S3` (`Steps S3a–S3d`)](../Entity/shadow_oracle_v2_roadmap.md#3-active-implementation-plan-phases-s3s5) and [`Entity` `Track B Phase 4`](../Entity/entity_lineage_v2_roadmap.md#phase-4-compact-soa-lineage-shortcuts--temporal-couplingstencil-primitives--wave-1--ready-immediately-in-parallel).

---

## 1. Purpose, Guardrails, & Cross-Roadmap Wave Schedule

This roadmap equips Neuralyzer with:

1. **Propagated experimental measurement uncertainty and smoothing-bias tracking** across multi-step pipelines (`TransformsV2`, `GatherResult`, `TensorDesign`).
2. **Default pre-analytical quality-control (QC) flags and structure-matched reference bands** ("Clinical Lab Report" UX) catching all nine cataloged experimental gotchas without requiring users to configure statistical tests.
3. **Early-landing uncertainty- and sufficiency-preserving exports (`PlotDataExport`, `TensorData`) plus lineage-templated `.R` starter scripts** for formal modeling in R (`brms`, `mgcv`, `glmmTMB`, `ashr`)—landing headless in **Waves 1–3** without waiting on Wave 4 UI work.

### Explicit Non-Goals

* **Do not rebuild R/Stan inside C++:** Neuralyzer does not implement MCMC samplers, mixed-effects GLMM solvers, or an in-app zoo of formal hypothesis tests. Any C++ statistical calculation exists strictly to (a) render honest visual error/bias/reference bands during exploration, (b) trigger ambient pre-analytical specimen-quality warnings, or (c) populate sufficient statistics and propagated standard errors (`<col>_meas_sd`) for export.
* **Zero overhead when disabled:** Core element types (`Point2D<float>`, `AnalogTimeSeries` sample buffers, `EventWithId`) keep their existing SoA memory layouts (`0` extra bytes per element). Provenance recipes live in `EntityRegistry`'s bipartite `OpNode` DAG arena keyed by `VersionedEntityId { EntityId id; uint32_t version; }`, while source and propagated uncertainty models live in sidecar registries keyed by `EntityId container_id` / `VersionedEntityId`—working identically for named `DataManager` objects, detached widget `TensorData` previews (`key == ""`), unloaded pipeline intermediates (`IPayloadProvider::getPayload() == std::nullopt`), and Mode 2 in-place revisions.

### The TDD Protocol: "Observable Red Characterization $\to$ Calibrated Green"

Every capability follows a strict two-step contract:

1. **Red Characterization ("Prove We Fail Visibly"):** Expose a **Qt-free C++ interrogation/export struct**, feed it a deterministic synthetic **"Trap Scenario"** with known ground truth (e.g., $\beta_{\mathrm{true}} = 0$ or true peak $= +1.5\,\sigma$), and assert that the *naive/unguarded* calculation reproduces the exact pathology quantitatively.
2. **Green Acceptance ("Prove Calibration & Specificity"):** Enable the propagation or QC mechanism and verify **both sensitivity and specificity**:
   * On the **Trap configuration**, empirical confidence-interval coverage meets target bounds (e.g., 95% CI achieves `90%–98%` Monte Carlo coverage) and/or the exact `QCCode` fires with accurate attribution.
   * On a matched **Clean Control configuration** of the *same* scenario (artifact source removed or true coupling $\beta_{\mathrm{true}} > 0$ injected), no false-positive warning fires (`QCCode::Clean`) and real signal is preserved or rescued.

---

### Cross-Roadmap Co-Execution Matrix (`Waves 1–4`)

Because Track A is complete, work across all three roadmaps splits into **independent parallel streams** that synchronize at well-defined interfaces:

```mermaid
flowchart TD
    subgraph W1["Wave 1 — Ready Immediately in Parallel (Zero OpNode Dependency)"]
        S3["ShadowOracle Phase S3\nCommandFuzzCatalog Sidecar +\nFieldTypes & TransformSensitivityRegistry"]
        E4["Entity Track B Phase 4\nBitmaskSurvivor1To1 (4.1) +\nCouplingStencil (4.2)"]
        D1["Diagnostics Phase D1 + Entity 6.1a/6.2a\n4 Trap Scenarios, Headless TensorData Summaries,\nGotchas 5, 6A, 7 (denom), 8 (trial SE),\n& Early CSV + .R Export (Part 1)"]
        D33a["Diagnostics Step D3.3a (Leaf Prep)\nEntityId UncertaintyRegistry &\nStandalone Perturbation/Surrogate Kernels"]
    end

    subgraph W2["Wave 2 — Executable OpNode DAG & Zero-MC Upstream Context Audits"]
        E5["Entity Track B Phase 5 + 6.1b/6.2b\nOpNode Arena (OpInputRole, FileOrigin),\nBatched TypedParamExecutor & Bulk Ragged Builder"]
        S4["ShadowOracle Phase S4\nAuto-Fuzzed TransformsV2 &\nMetamorphic Lineage Laws M1/M2"]
        D2["Diagnostics Phase D2 (< 2 ms, 0 MC)\nUpstream OpNode Context Audits:\nGotchas 7 (full-session), 3, 4A, 1A"]
    end

    subgraph W3["Wave 3 — Parallel ShadowDagEvaluator & Full Export"]
        D31["Diagnostics Step D3.1\nShadowDagEvaluator over IPayloadProvider\n+ Variable-Cardinality Estimands"]
        S5["ShadowOracle Phase S5\nFuzzTest Shrinking & 200k O(M) Gate"]
        D32["Step D3.2 (1st Client): Gotcha 9\nParameterSchema Sobol Fuzzing"]
        D33["Step D3.3: Propagated Error\n+ Gotcha 8 (propagated s_i)"]
        D34["Step D3.4: Gotcha 1B Erosion +\nGotchas 2, 4B, 6B Surrogates"]
        D35["Step D3.5: Headless Export Part 2\n(<col>_meas_sd, Multiverse, brm_multiple)"]
    end

    subgraph W4["Wave 4 — Ambient Clinical Lab Report UI"]
        D4["Diagnostics Phase D4\nRibbons, Bias Halos, Precision-Alpha,\n& Quiet QC Pills"]
    end

    S3 --> E5
    E4 --> E5
    E5 --> S4
    E5 --> D2
    D1 --> D2
    E5 --> D31
    D1 --> D31
    E5 --> S5
    D31 --> D32
    S3 --> D32
    D31 --> D33
    D33a --> D33
    D31 --> D34
    E4 --> D34
    D32 --> D35
    D33 --> D35
    D34 --> D35
    D2 --> D4
    D35 --> D4
```

| Wave | Parallel Streams That Can Run Simultaneously | Synchronization Prerequisite | Capabilities Unlocked |
| :---: | :--- | :--- | :--- |
| **Wave 1**<br>*(Start Now)* | • **Stream 1A:** [`ShadowOracle` `Steps S3a–S3d`](../Entity/shadow_oracle_v2_roadmap.md#3-active-implementation-plan-phases-s3s5)<br>• **Stream 1B:** [`Entity` `Steps 4.1–4.2`](../Entity/entity_lineage_v2_roadmap.md#phase-4-compact-soa-lineage-shortcuts--temporal-couplingstencil-primitives--wave-1--ready-immediately-in-parallel)<br>• **Stream 1C:** **Diagnostics `Steps D1.1–D1.5`** (*absorbs [`Entity` `Steps 6.1a & 6.2a`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract-per-trial-prefix-caching--ensemble-rules-split-across--wave-1-parallel-start--wave-23-glue)*)<br>• **Stream 1D (Optional Leaf):** **Diagnostics `Step D3.3a`** (standalone perturbation/surrogate kernels) | Completed Track A (`Phases 0–3`) — **0 blockers today** | Red characterization suite for all 9 gotchas; **Green:** **Gotcha 5**, **Gotcha 6A**, **Gotcha 7** (safe denominators), **Gotcha 8** (trial-SE deconvolution), **Early CSV + `.R` export (Part 1)** |
| **Wave 2** | • **Stream 2A:** [`Entity` `Steps 5.1–5.3` + `6.1b/6.2b`](../Entity/entity_lineage_v2_roadmap.md#phase-5-multi-input--multi-output-provenance-dag-arena-batched-transformsv2-wiring--exporters--wave-2--synchronizes-after-step-s31--phase-4)<br>• **Stream 2B** *(after `5.2`)*: [`ShadowOracle` `Steps S4.1–S4.2`](../Entity/shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2) **in parallel with** **Diagnostics `Steps D2.1–D2.4`** | Stream 2A needs `S3a` + `4.1–4.2`; Stream 2B (`D2.*` & `S4.*`) starts as soon as `5.1–5.2` & `D1.1–D1.2` land | Executable `OpNode` DAG (`OpInputRole`, `RenameData`-safe `FileOrigin`, v1 `Lineage*` deleted); **Green:** **Gotcha 7** (full-session), **Gotcha 3**, **Gotcha 4A**, **Gotcha 1A** |
| **Wave 3** | • **Stream 3A:** **Diagnostics `Step D3.1` (`ShadowDagEvaluator`)** **in parallel with** [`ShadowOracle` `Steps S5.1–S5.2`](../Entity/shadow_oracle_v2_roadmap.md#phase-s5-coverage-guided-google-fuzztest-integration-trace-shrinking--n--200000-big-o-gate-wave-3)<br>• **Stream 3B** *(fan-out once `D3.1` lands)*: **`Step D3.2` (Gotcha 9)**, **`Step D3.3` (Propagated Error)**, **`Step D3.4` (Gotchas 1B, 2, 4B, 6B)** $\to$ **`Step D3.5` (Export Part 2)** | `Step D3.1` needs `Steps 5.1–5.2` + `D1.1–D1.2`; `D3.2`–`D3.4` can run in parallel once `D3.1` is ready | **Green:** **Gotcha 9** (1st `ShadowDagEvaluator` client), **Propagated Error** (+ **Gotcha 8** propagated $s_i$), **Gotchas 1B, 2, 4B, 6B**, **Full Multiverse / `me()` CSV + `.R` export** |
| **Wave 4** | • **Diagnostics `Steps D4.1`, `D4.2`, `D4.3`** (OpenGL/SVG ribbons + scatter alpha/whiskers + widget QC pills can run in parallel per widget) | Any Wave 1–3 `EvaluatedCurve` / `QCFlag` producer (`D4.1` can even prototype on Wave 1 `D1.2` bias/SEM outputs!) | Full ambient "Clinical Lab Report" GUI |

---

## 2. Unifying Themes & Shared Scenario Families

Propagated Measurement Error and Gotchas 1–9 collapse into **four shared architectural themes** tested by **four deterministic scenario families** under `tests/DataManager/fixtures/scenarios/` (extending [Integration Test Scenarios](../testing/test_scenarios.qmd)):

| Theme | Covered Capabilities | Shared Root Problem | Shared C++ Mechanism (Leveraging Entity v2) |
| :--- | :--- | :--- | :--- |
| **A. Uncollapsed Context Retention** | **Gotchas 1, 3, 4, 7** | Reductions or row filters discard the *complement, trial variance, condition baseline, or full-session distribution* needed to interpret the numerator. | `OpNode` edges tagged with `OpInputRole` (`RowGateSource`, `PrimarySignal`, `SecondarySignal`, `AlignmentTriggers`, `ConditionFactorGroup`) linking to `std::shared_ptr`-leased per-trial `TensorData` checkpoints, `EntityGroupManager` `ConditionFactorId` (`edit_version`), $\hat{C}=0$ complement frames, and uncropped `AnalogTimeSeries` `ContainerEntity`s. |
| **B. Operator Bias, Quantization & Ceilings** | **Gotchas 5, 6** + Nonlinear Boundary Bias | Narrow binning ($\Delta t$) injects shot-noise attenuation (`< LLOQ`), while wide smoothing ($K_h$) injects deterministic curvature bias $O(h^2 f'')$ and $t=0$ bleed that variance bands miss. | `CouplingStencil` (`WindowStencil` lookahead/moments in [`Entity Step 4.2`](../Entity/entity_lineage_v2_roadmap.md#step-42--implement-couplingstencil-pointwise-windowstencil-intervalwindow-globalmoment--window-dilation)) + Qt-free operator audit computing $\bar{\lambda}\Delta t$, Poisson ceiling $r_{\max}(\Delta t)$, excess rate variance, double-smoothing bias $\hat{B}_h = K_h * \hat{f}_h - \hat{f}_h$, and split-at-zero comparison. |
| **C. Executable Lineage & Shadow-DAG Ensembles** | **Gotcha 9** + **Propagated Error** + **Gotchas 1, 2, 4, 6** | Error bars, knob sensitivity, boundary erosion, and valid null bands require perturbing *upstream* and replaying the DAG without mutating workspace state. | `EntityRegistry` `OpNode`s (`small_vec<StepRecipe>` + positional `OpInputEdge`s) + `IPayloadProvider`-backed `ShadowDagEvaluator` driven by: (1) `Diagnostics::ParameterPerturbation` + `TransformSensitivityRegistry` Sobol fuzzing, (2) `PerturbationModel`, (3) `EntityId`-tracked interval erosion, (4) structure-preserving surrogates. |
| **D. Heteroskedastic Ensembles & Early R Bridge** | **Gotchas 5, 8** + **Export & `.R` Recipes** | Population histograms and exported CSVs drop per-unit $s_i$, raw counts, and exposure durations, distorting responder proportions and starving R (`brms`/`ashr`) of measurement error. | `EntityGroupManager` `ContainerCohort` $\to$ `RowType::EntityId` population `TensorData` + `< 1 ms` 1D/2D Empirical Bayes EM solver + progressive `PlotDataExport` / `TensorExport` (`Step D1.5` Wave 1 sufficiency/bias $\to$ `Step D3.5` Wave 3 `me()`/multiverse) & `.R` starter generator. |

### Four Shared Synthetic Scenario Families (`tests/DataManager/fixtures/scenarios/`)

1. **`ExtendedWhiskerContactScenario`** *(extends [WhiskerContactScenario](../testing/scenarios/whisker_contact.qmd); `Master` 30 kHz + `Time` 500 Hz)*
   * Knobs for: (a) 3D keypoints $(\mathbf{p}_1, \mathbf{p}_2, \mathbf{p}_3)$ with frame-varying covariance $\Sigma_t$ + spike FP/FN SNR rates; (b) `Contact` onset/offset boundary jitter $\pm \Delta t$ paired with heteroskedastic curvature ($\sigma_1 \gg \sigma_0$) and zero within-contact coupling; (c) strong AR(1) + bout gating; (d) multi-step filter $\to$ threshold $\to$ window pipeline with an SNR interaction cliff.
   * **Exercises:** Propagated Measurement Error, **Gotcha 1**, **Gotcha 2**, **Gotcha 9**.
2. **`CategorizedKinematicsScenario`** *(trial `DigitalIntervalSeries` + `EntityGroupManager` `ConditionFactorId` levels `Lick_Left` / `Lick_Right` + continuous kinematics)*
   * Stereotyped condition trajectories $\bar{X}_c(\tau)$ + single-trial residuals $\delta X_k(\tau)$, paired with (a) purely categorical PSTHs ($\operatorname{Cov}(\delta X, \delta Y) = 0$), (b) noisy single-trial spikes over a $6 \times 6$ spatial planar ramp, and (c) a sharp evoked step at $\tau = +15\text{ ms}$ with zero pre-onset activity.
   * **Exercises:** **Gotcha 3**, **Gotcha 4**, **Gotcha 6**.
3. **`SlowPhotometryScenario`** *(20-min continuous `AnalogTimeSeries` + quiet-hold ITI event triggers)*
   * Bi-exponential / AR(2) indicator kinetics ($\tau_{\mathrm{decay}} = 1.0\text{ s}$) + 3 Hz low-pass filter, spontaneous Poisson transients throughout the session (whole-session $\mathrm{SD} \approx 1.5\%$), and $N = 100$ event triggers preceded by $1.5\text{ s}$ transient-censored quiet-hold windows with a modest $+1.8\%$ evoked response.
   * **Exercises:** **Gotcha 7**.
4. **`PopulationProbeScenario`** *(400 simultaneous `DigitalEventSeries` units registered in an `EntityGroupManager` `ContainerCohort` on `Master`)*
   * Log-normal baseline firing rates ($0.5\text{–}60\text{ Hz}$), true latent mixture ($\pi_0 = 0.65$ non-responders, $0.35$ responders to $X$ and independently to $Z$), configurable global probe drift $\mu_0$, evaluated under $20\text{ ms}$ binning.
   * **Exercises:** **Gotcha 5**, **Gotcha 8**, and R `ashr` / `brms` export templates.

---

## 3. Wave-Aligned Phased Implementation Plan

### Phase D1 (Wave 1 — `🟢 Ready Immediately in Parallel`): Interrogation Contracts, 4 Trap Scenarios, Headless `TensorData` Summaries, Closed-Form Single-Table Audits, & Early Export (Part 1)

> **Parallel Readiness Gate:** **Unblocked today.** Depends *only* on completed Entity Track A (`ContainerIdentity`, `bindDetachedPreview`, `ClockTicks`, `RowType::EntityId`, `ConditionFactor` / `ContainerCohort`, CoW views). Runs **in parallel** with [`ShadowOracle` `Phase S3` (`Steps S3a–S3d`)](../Entity/shadow_oracle_v2_roadmap.md#3-active-implementation-plan-phases-s3s5) and [`Entity` `Track B Phase 4`](../Entity/entity_lineage_v2_roadmap.md#phase-4-compact-soa-lineage-shortcuts--temporal-couplingstencil-primitives--wave-1--ready-immediately-in-parallel), and **co-implements [`Entity` `Steps 6.1a & 6.2a`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract-per-trial-prefix-caching--ensemble-rules-split-across--wave-1-parallel-start--wave-23-glue)**.

#### Step D1.1 — Standard Qt-Free Interrogation/QC Structs + 4 Trap Scenario Fixtures & Red Characterization Suite
* **Action:**
  1. Create a lightweight Qt-free header module (`src/DiagnosticAudit/`) defining universal interrogation types consumed by Catch2 tests, `PlotDataExport`, and UI badges:
     * `EvaluatedPoint` / `EvaluatedCurve`: `values[]`, `se_trial[]`, `se_measurement[]`, `smoothing_bias[]`, `ci_lower[]`, `ci_upper[]`, `pipeline_fuzz_lower[]`, `pipeline_fuzz_upper[]`, `null_ref_lower[]`, `null_ref_upper[]`, `n_trials`, `n_degenerate_draws`.
     * `OutputUncertaintyVariant`: companion sidecar keyed by `ContainerEntity` `EntityId` (Parametric SEs `<col>_meas_sd`, Quantile/Bias Bounds, or $K$-Draw Realization Ensembles).
     * `QCFlag`: `{ QCCode code; Severity severity; std::string plain_message; std::map<std::string, double> metrics; std::string remedy_id; }`.
     * `TensorPreFlightReport`: per-column and per-table audit metrics (row source key, boundary sensitivity index, complement variance ratio, expected count per bin $\bar{\mu}$, zero fraction $f_0$, Poisson ceiling $r_{\max}$, condition-PSTH $R^2$ share, effective DOFs $N_{\mathrm{eff}}$).
  2. Implement `ExtendedWhiskerContactScenario`, `CategorizedKinematicsScenario` (using `ConditionFactorId`), `SlowPhotometryScenario`, and `PopulationProbeScenario` (using `ContainerCohort`) under `tests/DataManager/fixtures/scenarios/`, plus `test_gotcha_characterizations.test.cpp`.
* **Exit check (Red Characterization Gate):** Structs serialize cleanly to JSON (reflect-cpp) and CSV comment headers, and deterministic Catch2 tests quantitatively verify all 9 naive failure modes on the interrogation structs (`[!shouldfail]` or baseline characterization assertions).

#### Step D1.2 — Headless `TensorData` Rate/Summary Builders, Safe `ZScore` Denominators, & Double-Smoothing Bias / `t = 0` Bleed Audit (`Gotcha 6A` & `Gotcha 7` Denominators)
* **Co-Implemented With:** [`Entity & Lineage` `Steps 6.1a & 6.2a`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract-per-trial-prefix-caching--ensemble-rules) (`AxisDescriptor` numeric coordinates + headless `ClockTicks`-aligned summary builders).
* **Action:**
  1. Extract `EventRateEstimation` (`RateEstimate`, `RateEstimateWithTrials`, `RateNormalization`, and implemented `RateUncertainty` SEM/percentile/trial-bootstrap bands) + bivariate spatial/tuning accumulators out of `src/WhiskerToolbox/Plots/Common/` into a Qt-free library producing detached `std::shared_ptr<TensorData>` summaries (reusing **1** detached preview `ContainerEntity` via `bindDetachedPreview`, aligning triggers and signals strictly in `ClockTicks` / `ClockTicksInterval`, and retaining a `std::shared_ptr` consumer lease on the **uncollapsed per-trial `TensorData`** `[n_trials, T_bins]` / `[n_trials, x_bin, y_bin]` counts + exposure checkpoint).
  2. **Gotcha 7 Safe Denominators:** Add `BaselineZScoreMode` (`WholeSessionRobustSD` [default when full trace provided], `PooledSingleTrialSD` $\sqrt{\frac{1}{K}\sum \hat{\sigma}_k^2}$ [default on trial matrices], `LegacyTrialAveragedWindowSD` [deprecated/warn]), eliminating the post-average $\sqrt{N_{\mathrm{trials}}}$ denominator collapse in `RateNormalization`.
  3. **Gotcha 6A Bias & `t = 0` Bleed:** Compute double-smoothing bias $\hat{B}_h(t) = (K_h * \hat{f}_h)(t) - \hat{f}_h(t)$ (`Total RMSE` $= \sqrt{\mathrm{SE}(t)^2 + \hat{B}_h(t)^2}$), compare symmetric $K_h$ on $[-2h, 0)$ against a split-at-zero kernel (`QCCode::AcausalAlignmentBleed`), and compute leave-one-trial-out CV bandwidth $h_{\mathrm{CV}}^*$ directly on the leased per-trial checkpoint.
* **TDD Green Criteria:** Existing `PSTHWidget` / `HeatmapWidget` tests pass against the Qt-free module (`< 1 ms` terminal slider updates, `0` new `EntityRegistry` slots per drag); on `CategorizedKinematicsScenario` ($\sigma = 40\text{ ms}$ step at $+15\text{ ms}$), Total RMSE bands restore $\ge 90\%$ true peak coverage (up from $< 10\%$) and fire `QCCode::AcausalAlignmentBleed` (clean on pre-onset ramp control); `PooledSingleTrialSD` / `WholeSessionRobustSD` eliminates $\sqrt{N}$ inflation on `SlowPhotometryScenario`.

#### Step D1.3 — Multi-Column Sufficiency Presets, Shot-Noise `< LLOQ` Pre-Flight Check, & Excess-Variance De-Attenuation (`Gotcha 5`)
* **Co-Implemented With:** [`Entity & Lineage` `Step 6.1a`](../Entity/entity_lineage_v2_roadmap.md#step-61--axisdescriptor-numeric-coordinates-containercohort--multi-column-sufficiency-presets-in-tensordesign--wave-2-opnode-metadata) (`["rate_hz", "spike_count", "exposure_sec", "trial_visits"]` presets in `TensorDesignSpec`).
* **Implement:** Emit paired `(spike_count, exposure_sec)` sufficiency bundles in `TensorDesign` / headless summary builders; in `TensorPreFlightReport`, compute $\bar{\mu} = \bar{\lambda}\Delta t$, zero fraction $f_0$, single-bin $\mathrm{CV} = 1/\sqrt{\bar{\mu}}$, Poisson correlation ceiling $\hat{r}_{\max}(\Delta t)$, and point-process excess rate variance $\widehat{\operatorname{Var}}(\lambda_t) = \max(0, [\operatorname{Var}(N_t) - \mathbb{E}[N_t]]/\Delta t^2)$.
* **TDD Green Criteria:** On `PopulationProbeScenario` at $\Delta t = 20\text{ ms}$, units with $\bar{\lambda} \le 10\text{ Hz}$ trigger `QCCode::BelowShotNoiseLLOQ` with accurate $\hat{r}_{\max}$; de-attenuated modulation correlation recovers matched true tuning within $\pm 0.08$ across $3\text{ Hz}$ and $50\text{ Hz}$ strata.

#### Step D1.4 — `ContainerCohort` Population Builder & `< 1 ms` Heteroskedastic Empirical Bayes Summary (`Gotcha 8`)
* **Co-Implemented With:** [`Entity & Lineage` `Step 6.1a`](../Entity/entity_lineage_v2_roadmap.md#step-61--axisdescriptor-numeric-coordinates-containercohort--multi-column-sufficiency-presets-in-tensordesign--wave-2-opnode-metadata) (`ContainerCohort` `GroupId` $\to$ `RowType::EntityId` population `TensorData`).
* **Implement:**
  1. Materialize `M units × K metrics` `RowType::EntityId` population summary `TensorData` tables (+ per-unit `s_i` sidecar, populated from trial-level SEs in Wave 1 and automatically upgraded to full Shadow-DAG propagated `s_i` in Wave 3 `Step D3.3`) directly from `EntityGroupManager` `ContainerCohort` groups.
  2. Qt-free 1D and 2D fixed-grid scale-mixture EM solver (`src/DiagnosticAudit/`) accepting $\{(\hat{\theta}_i, s_i)\}_{i=1}^M$: estimates non-responder baseline $(\hat{\mu}_0, \hat{\tau}_0)$, noise-deconvolved responder prevalence $1 - \hat{\pi}_0$ `[CI]`, 2D conjunctive prevalence $\hat{\pi}_{XZ}$ vs. $\hat{\pi}_X \hat{\pi}_Z$, shrunk posteriors / local false sign rates, and optional putative responder group creation in `EntityGroupManager`.
* **TDD Green Criteria:** On `PopulationProbeScenario` ($M = 400$, true $1 - \pi_0 = 0.35$, mixed $1\text{–}60\text{ Hz}$ rates, independent $X, Z$), solver completes in $< 5\text{ ms}$, recovers $1 - \hat{\pi}_0 \in [0.28, 0.42]$ identically across rate strata, eliminates fake $X+Z$ conjunctive enrichment ($|\hat{\pi}_{XZ} - \hat{\pi}_X\hat{\pi}_Z| < 0.05$), and flags `QCCode::ProbeBackgroundShift` when drift $\mu_0 = +0.18$ is injected.

#### Step D1.5 — Early Headless CSV Export & `.R` Starter Script Generator (Part 1: Sufficiency, Trial SEs, Bias, & `ashr` Tables)
* **Why Land Early in Wave 1:** Gives users and headless tests end-to-end R handoff immediately without waiting on Wave 4 UI work.
* **Implement:**
  * **`PlotDataExport` (`HistogramCSVExport`, `HeatmapCSVExport`, `ScatterCSVExport`):** Emit `se_trial`, `ci_lower`, `ci_upper`, `smoothing_bias`, `n_trials`, and `# qc_flag:` metadata header comments from `EvaluatedCurve` / `OutputUncertaintyVariant`.
  * **Inference-Ready `TensorData` CSV & `<export>_starter.R` (Part 1):** Emit paired `(spike_count, exposure_sec, trial_visits)` columns and `RowType::EntityId`-resolved `unit_id` / `trial_id` / `condition` columns, paired with deterministically templated `.R` starter scripts (`brms` / `glmmTMB` `offset(log(exposure_sec))` count models and `ashr::ash(df$est, df$se)` population mixture scripts).
* **TDD Green Criteria:** Round-trip CSV parser tests verify schemas and `# qc_flag:` headers; generated `.R` scripts contain exact column names and pass `Rscript -e "parse(file='...')"` syntax validation when `Rscript` is present.

---

### Phase D2 (Wave 2 — `⏳ Unlocks Once Entity Steps 5.1–5.2 Land`): Upstream `OpNode` Context-Retention Audits (`< 2 ms`, Zero Monte Carlo)

> **Parallel Readiness Gate:** Begins as soon as [`Entity` `Steps 5.1–5.2`](../Entity/entity_lineage_v2_roadmap.md#phase-5-multi-input--multi-output-provenance-dag-arena-batched-transformsv2-wiring--exporters) (`OpNode` arena + `OpInputRole` auto-recording) and Wave 1 (`Steps D1.1–D1.2`) complete. Runs **in parallel** with [`Entity` `Step 5.3`](../Entity/entity_lineage_v2_roadmap.md#step-53--provenance-opnode-edges-in-commands-clonedata-copy-move-settimeframe-coalesce-undo--tomermaid--tojson-exporters) and [`ShadowOracle` `Phase S4`](../Entity/shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2), and wires [`Entity` `Steps 6.1b & 6.2b`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract-per-trial-prefix-caching--ensemble-rules) (`OpInputRole` emission on summary/design `TensorData` `OpNode`s).

#### Step D2.1 — Full-Session Photometry Exceedance Percentile & $T_{\mathrm{base}} / \tau_{\mathrm{ACF}}$ Audit (`Gotcha 7` Full Context)
* **Implement:** Trace `OpInputRole::PrimarySignal` from any peri-event estimate back to the uncropped full-session `AnalogTimeSeries` `ContainerEntity` via `IPayloadProvider`, computing the empirical whole-session exceedance percentile of peak amplitude and $T_{\mathrm{base}} / \tau_{\mathrm{ACF}}$ (`QCCode::BaselineVarianceCollapse`).
* **TDD Green Criteria:** On `SlowPhotometryScenario`, default Z-score reports peak $\in [1.2, 2.0]\,\sigma$; forcing `LegacyTrialAveragedWindowSD` triggers `QCCode::BaselineVarianceCollapse` reporting $>20\times$ denominator shrinkage and ~94th session percentile; white-noise long-baseline control triggers `QCCode::Clean`.

#### Step D2.2 — Reduction-Lineage Variance Audit & Raw-Trial Nested Baseline Ladder (`Gotcha 3`)
* **Implement:** Trace `EntityRegistry` `OpNode` reduction edges back to the `std::shared_ptr`-leased uncollapsed per-trial `TensorData` checkpoint to compute `single_trial_r2`, odd/even trial split-half `explainable_variance_ceiling` ($\mathrm{FEV}$), spatial/temporal residual $N_{\mathrm{eff}}$ (using `CouplingStencil::noise_variance_gain`), and held-out raw-trial linear-plane fit $R_{\mathrm{linear}}^2$ vs. overparameterized surface fits.
* **TDD Green Criteria:** On `CategorizedKinematicsScenario` ($6 \times 6$ binned noisy planar ramp), audit reports `bin_mean_r2 > 0.90` alongside `single_trial_r2 < 0.08`, flags `QCCode::EcologicalVarianceInflation` and `QCCode::SimplerBaselinePreferred`, and passes a true localized low-noise 2D bump control cleanly.

#### Step D2.3 — Condition-Time PSTH Variance Partitioning & `SubtractConditionMean` Preset (`Gotcha 4A`)
* **Implement:** Add a `SubtractConditionMean` column preset in `TensorDesign` / `GatherResult` bound to `EntityGroupManager` `ConditionFactorId` (`OpInputRole::ConditionFactorGroup`, automatically invalidated when `ConditionFactorDescriptor::edit_version` advances), and compute condition-time PSTH covariance share $\operatorname{Cov}(\bar{X}_c(\tau), \bar{Y}_c(\tau)) / \operatorname{Cov}(X, Y)$ in `TensorPreFlightReport`.
* **TDD Green Criteria:** On `CategorizedKinematicsScenario` (`Lick_Left` vs. `Lick_Right`, zero residual coupling), `QCCode::ConditionMeanDominance` fires ($> 90\%$ PSTH share, residual $|r| < 0.05$); true residual coupling is accurately isolated when enabled.

#### Step D2.4 — Static Full-`TimeFrame` State-Contrast, Density-Overlap, & `dist_to_interval_edge` Audit (`Gotcha 1 Part A`)
* **Implement:** Using `OpInputRole::RowGateSource` (`Contact` $\hat{C}=1$) and `OpInputRole::SecondarySignal` (`Curvature` across the full `TimeFrame`, including $\hat{C}=0$ complement frames via `IPayloadProvider`), compute $\hat{C}=1$ vs. $\hat{C}=0$ variance ratio / density overlap, signed `dist_to_interval_edge_ms` per row, and interior-core ($d_{\mathrm{edge}} > \delta$) vs. boundary slope contrast.
* **TDD Green Criteria:** Flags high $\hat{C}=0$ noise-floor overlap and boundary-localized slope on `ExtendedWhiskerContactScenario` ($\beta_{\mathrm{true}} = 0$) in `< 2 ms` even before Wave 3 erosion replay runs.

---

### Phase D3 (Wave 3 — `⏳ Unlocks Once Entity Steps 5.1–5.2 Land`): Parallel `ShadowDagEvaluator`, `Gotcha 9` Pipeline Fuzzing, Propagated Error, & Upstream Surrogates

> **Parallel Readiness Gate:**
> - **Leaf Prep (`Step D3.3a`):** `EntityId`-keyed `UncertaintyRegistry` and standalone perturbation/surrogate samplers depend **only on Track A** and can be built and moment-tested **early in Wave 1 or Wave 2**.
> - **Core Runner (`Step D3.1`):** Starts once `Entity Steps 5.1–5.2` + `Step D1.2` land (running in parallel with [`ShadowOracle` `Phase S5`](../Entity/shadow_oracle_v2_roadmap.md#phase-s5-coverage-guided-google-fuzztest-integration-trace-shrinking--n--200000-big-o-gate-wave-3) and `Phase D2`).
> - **Client Fan-Out (`Steps D3.2, D3.3b, D3.4`):** Once `Step D3.1` is ready, **Gotcha 9 (`Step D3.2`) lands first** (zero sensor-noise config needed, reusing `Step S3.2`'s Sobol sampler), and `Steps D3.2`, `D3.3b`, and `D3.4` can proceed in parallel!

#### Step D3.1 — Side-Effect-Free `ShadowDagEvaluator` Over `IPayloadProvider` & Variable-Cardinality Estimand Rules
* **Implement:**
  * `ShadowDagEvaluator(IPayloadProvider const & base_payloads, EntityRegistry const & registry)`:
    1. Compiles minimal $M$-node ancestor `OpNode` subgraph for `VersionedEntityId target` (supporting fused `small_vec<StepRecipe>` nodes, Mode 2 revisions, lazy `TensorColumnBuilders`, detached widget previews, and resumption from `std::shared_ptr`-leased per-trial checkpoints keyed by `merkle_hash`).
    2. Evaluates unperturbed ancestor branches *once*, injects inputs by `VersionedEntityId` via `OpInputEdge` `{param_field_idx, vector_elem_idx}` (`RenameData`-immune), and indexes worker `IPayloadProvider` overlays via dense `std::vector<DataTypeVariant>` slots (`0..M-1`) with reusable thread-local scratch buffers (`0` per-draw hash maps, `0` `DataManager` clones, `0` `EntityRegistry` locks/slots).
    3. Uses batched `TypedParamExecutor::executeBatch` (`4–8 KB` L1 micro-batches), bulk SoA `PipelineOutputBuilder` ragged finalization, `prefix_max_end` interval queries, and `<= 4 KB` zero-copy `withTimeFrame(perturbed_tf)` CoW clock rebinding.
    4. **Two Explicit Ensemble Aggregation Regimes:**
       * *Regime 1 — Fixed-Grid / Anchor-Row Targets ($N^{(k)} \equiv N$):* Direct cell-by-cell quantiles `[q025, q975]`, `se_measurement`, and SIMEX drift ($\bar{Y}_{\mathrm{perturbed}} - Y_{\mathrm{point}}$).
       * *Regime 2 — Cardinality-Changing `row_source` Targets ($N^{(k)}$ Varies Across Draws — Gotchas 1 & 9):* Join surviving rows back to unperturbed anchor `EntityId`s in $O(1)$ via Tier-1 `LazyEntityIdIndex` (reporting per-row survival fraction + conditional quantiles), and evaluate fixed-dimension **Target Estimand Functionals** $T(\text{TensorData}^{(k)}) \in \mathbb{R}^p$ (slope, correlation, condition contrast) *inside* each draw while counting `n_degenerate_draws`.
    5. Supports progressive streaming (`K = 16` $\to$ `K = 128/256`) and `std::stop_token` cancellation when upstream `edit_version` advances.
* **TDD Green Criteria:** $K = 128$ shadow realizations trigger `0` observer callbacks, `0` `EntityRegistry` locks, and `0` new `EntityId`s, succeed identically after `EntityRegistry::renameContainer`, are bitwise-deterministic per master seed across thread counts, and match live output at zero perturbation.

#### Step D3.2 — First `ShadowDagEvaluator` Client: `ParameterSchema`-Driven Joint Pipeline Fuzzing (`Gotcha 9`)
* **Foundation Already Live (`src/Diagnostics/Sampling/`):** `SobolSequence` (`[0, 1)^D` Joe & Kuo generator), `ParameterPerturbation` (`discoverPerturbableKnobs`, `applyUnitHypercubePerturbation`, `generateSobolPerturbations` honoring intrinsic `FieldTypes.hpp` roles `SampleRateHz`/`ChannelIndex`/`RandomSeed`/`PositiveDouble`, `FixedParameterTag`, and `excluded_json_paths`), and `TransformSensitivityRegistry` (coupled cross-field physics overrides such as `BandpassFilter` `low_cut < high_cut < Nyquist`) are already live and unit-tested in `WhiskerToolbox::Diagnostics` (`tests/Diagnostics/ParameterPerturbation.test.cpp`).
* **Implement:** Walk upstream `OpNode` `StepRecipe`s, sample $K = 32\text{–}64$ joint $\pm x\%$ Sobol/Morris parameter vectors via `TransformSensitivityRegistry` (falling back to `ParameterPerturbation` for standard independent-knob steps), replay on `ShadowDagEvaluator` (using Regime 2 estimand functionals whenever threshold/window fuzzing changes $N^{(k)}$), and compute specification range + first-order/interaction Tornado attribution + `n_degenerate_draws`.
* **TDD Green Criteria:** On `ExtendedWhiskerContactScenario` (`Bandpass.high_cut` $\times$ `AnalogEventThreshold.threshold` cliff), $\pm 10\%$ Sobol fuzzing detects the sign flip (`QCCode::PipelineParameterCliff`) and attributes $> 60\%$ of variance to the interacting pair; smooth stable control passes cleanly ($\sigma_{\mathrm{pipeline}} < \sigma_{\mathrm{data}}$).

#### Step D3.3 — `EntityId`-Keyed `UncertaintyRegistry`, Typed `PerturbationModel` Samplers, & End-to-End Propagated Error (`+ Gotcha 8` Propagated $s_i$)
* **Sub-Step `D3.3a` (`🟢 Can Start Early in Wave 1/2`):**
  * Non-intrusive `UncertaintyRegistry` keyed by `EntityId` (`ContainerEntity` / `TimeFrameEntity`), surviving `renameContainer` in $O(1)$ and serializing via logical key/recipe anchors, plus opt-in DLC CSV `likelihood` companion retention (`Point_Data_CSV.hpp`) and `TensorToPoint2D` peak variance.
  * Seeded C++ perturbation samplers (reusing `DataSynthesizer` RNG kernels): 2D/3D keypoint Gaussian/AR(1)/likelihood-scaled noise, `DigitalEventSeries` FP thinning + jitter + FN injection, `AnalogTimeSeries` white/AR(1)/Kalman posterior noise, `DigitalIntervalSeries` onset/offset jitter, and `TimeFrame` monotonic `ClockTicks` TTL jitter (`withTimeFrame`).
* **Sub-Step `D3.3b` (`Wave 3` Integration With `ShadowDagEvaluator`):**
  * Feed `PerturbationModel` draws through `ShadowDagEvaluator` into `OutputUncertaintyVariant` (`[q025, q975]`, `se_measurement`, SIMEX boundary bias) and pipe propagated per-unit $s_i$ directly into Wave 1's `Step D1.4` Empirical Bayes population solver.
* **TDD Green Criteria:** Individual sampler moments match analytical expectations; on `ExtendedWhiskerContactScenario` (noisy 3D keypoints $\to \arccos$ body angle $\to$ FP/FN spike correlation), empirical 95% CIs achieve `90%–98%` nominal coverage across 200 outer simulations and detect asymmetric boundary bias near $\theta \approx 0^\circ$.

#### Step D3.4 — `row_source` Boundary Erosion Sweep (`Gotcha 1B`) & Upstream Structure-Preserving Surrogates (`Gotchas 2, 4B, 6B`)
* **Implement:**
  1. **Gotcha 1 Part B (Boundary Erosion Sweep):** Evaluate target estimand across inward `row_source` erosions $k \in \{0, 1, 2, 3, 5\}$ frames on `ShadowDagEvaluator`, joining surviving intervals by `IntervalEntity` `EntityId` (`QCCode::EdgeFrameSensitivity`).
  2. **Gotchas 2, 4B, & 6B (Upstream Surrogates & Simultaneous Excursion Bands):** Replay IAAFT / phase-randomized `AnalogTimeSeries`, local-jitter / bout-conditioned renewal `DigitalEventSeries`, and `ConditionFactorId` within-condition trial swaps through `ShadowDagEvaluator`; audit univariate $\operatorname{ACF}(\tilde{Y})$ vs. $\operatorname{ACF}(Y)$ (`QCCode::InvalidSurrogateStructureDestruction` on terminal row shuffles, leveraging `CouplingStencil`); compute window-wide supremum $\max_t |\tilde{f}_h^{(m)}(t) - \bar{f}| / \mathrm{SE}(t)$ simultaneous bump-hunting bands.
* **TDD Green Criteria:**
  * `ExtendedWhiskerContactScenario` ($\beta_{\mathrm{true}} = 0$): erosion $k \ge \Delta t$ drops $|\hat{\beta}_1(k)|$ by $> 80\%$ and fires `EdgeFrameSensitivity` (stable & clean when interior $\beta_{\mathrm{true}} > 0$).
  * Upstream IAAFT/bout surrogates hold Type-I error $\le 0.08$ at $\alpha = 0.05$ (vs. $> 0.60$ for terminal shuffle) with $> 80\%$ power when $\theta_{\mathrm{true}} > 0$; simultaneous excursion band holds smoothed PSTH family-wise bump false-positive rate $\le 0.08$.

#### Step D3.5 — Headless CSV Export & `.R` Starter Script Generator (Part 2: Measurement Error, Multiverse, & `brm_multiple` Tables)
* **Implement:** Extend Wave 1's `Step D1.5` exporters with `se_measurement`, `<feature>_meas_sd`, `dist_to_interval_edge_ms`, `pipeline_fuzz_low`, `pipeline_fuzz_high`, `ref_null_lower`, `ref_null_upper`, `MultiverseCSVExport` ($K$-run parameter sensitivity table for `ggplot2` specification curves), optional stacked $K$-draw realization tables (`draw_id`), and `brms` `me(x, x_meas_sd)` / `brm_multiple()` + `QCFlag`-specific sensitivity-filter `.R` snippets.
* **TDD Green Criteria:** Tidy CSV schemas, `# qc_flag:` headers, and generated `brms` `me()` / multiverse `.R` scripts pass round-trip and `Rscript` parse checks.

---

### Phase D4 (Wave 4 — Decoupled From Early Headless Export): Ambient "Clinical Lab Report" UI Integration

> **Parallel Readiness Gate:** Each widget step (`D4.1`, `D4.2`, `D4.3`) is independent and can even begin prototyping against Wave 1/2 `EvaluatedCurve` & `QCFlag` outputs while Wave 3 completes.

1. **Step D4.1 — Ribbon, Bias-Halo, & Reference-Band Rendering (`CorePlotting` / `PlottingOpenGL` / `PlottingSVG`):** Shared `ConfidenceBandMapper` rendering inner variance ribbons, outer smoothing-bias halos, pipeline-fuzz outlines, and gray chance reference bands across `PSTHWidget` and `LinePlotWidget` (with SVG export parity).
2. **Step D4.2 — Precision-Alpha & 2D Error Whiskers (`ScatterPlotWidget`):** Map `1 / se_total` (or `Step D1.4` Empirical Bayes posterior confidence) to glyph alpha via `CorePlotting::FeatureColor` and add toggleable 2D error whiskers (`se_measurement` / `se_trial`).
3. **Step D4.3 — Quiet Specimen-QC Pill & One-Click Remedy Previews:** Non-intrusive status badge in `PSTHWidget`, `ScatterPlotWidget`, `TensorInspector`, and `MLCore_Widget` showing plain-English notes naming the user's `DataManager` keys + one-click preview toggles (`[Preview 2-frame trim]`, `[Subtract condition averages]`, `[Split kernel at t=0]`, `[Show Parameter Tornado]`, `[Export CSV + .R Starter]`).

---

## 4. Master TDD Verification Matrix

| Capability / Gotcha | Wave Unlocked | Scenario Fixture | Interrogation Target | Red Characterization (`Step D1.1`) | Green Acceptance Criterion |
| :--- | :---: | :--- | :--- | :--- | :--- |
| **5. Small-Bin Shot-Noise `< LLOQ`** | **Wave 1** (`D1.3`) | `PopulationProbe` ($3\text{ Hz}$ vs $50\text{ Hz}$ in $20\text{ ms}$ bins) | `TensorPreFlightReport` ($\bar{\mu}$, $f_0$, $r_{\max}$, excess $\widehat{\operatorname{Var}}(\lambda)$) | Raw 20 ms correlation buries $3\text{ Hz}$ unit ($<0.35\times$ $50\text{ Hz}$ unit at equal modulation) | Fires `BelowShotNoiseLLOQ` ($\bar{\mu} = 0.20, f_0 = 82\%$); excess-variance de-attenuation equalizes $3\text{ Hz}$ and $50\text{ Hz}$ estimates |
| **6. Over-Smoothing Bias & Bump Hunting** | **Wave 1** (`D1.2` bias/bleed)<br>**Wave 3** (`D3.4` excursion) | `CategorizedKinematics` (step at $+15\text{ ms}$, $\sigma = 40\text{ ms}$ Gaussian) | `EvaluatedCurve` (`smoothing_bias`, Total RMSE, split-at-zero, max-excursion) | Fixed-$h$ variance CI misses peak height ($<10\%$ coverage) & flags fake $t < 0$ onset | Double-smoothing Total RMSE restores $\ge 90\%$ peak coverage; fires `AcausalAlignmentBleed`; Wave 3 max-excursion holds FWER $\le 0.08$ |
| **8. `p < 0.05` Population Counting** | **Wave 1** (`D1.4` trial $s_i$)<br>**Wave 3** (`D3.3` prop. $s_i$) | `PopulationProbe` ($M=400$ `ContainerCohort`, $1-\pi_0 = 0.35$, indep. $X,Z$) | `PopulationMixtureSummary` ($\hat{\pi}_0$, $\hat{\mu}_0$, $\hat{\pi}_{XZ}$) | Threshold count underestimates sparse-unit prevalence by $>50\%$ & fakes $X+Z$ enrichment | $<5\text{ ms}$ Empirical Bayes EM recovers $1-\hat{\pi}_0 \in [0.28, 0.42]$ across rate strata, removes fake $X+Z$ enrichment, & flags probe drift $\mu_0$ |
| **7. "40-Sigma" Photometry Baseline** | **Wave 1** (`D1.2` denom.)<br>**Wave 2** (`D2.1` session) | `SlowPhotometry` ($\tau=1\text{ s}$ GCaMP, quiet-hold ITI, $N=100$) | `BaselineNormalizationAudit` (`session_percentile`, $T_{\mathrm{base}}/\tau_{\mathrm{ACF}}$) | Post-average pre-cue baseline SD reports $Z > 25$ on a $1.5\,\sigma$ (94th pct) transient | Default whole-session/pooled SD reports $Z \in [1.2, 2.0]$; legacy mode fires `BaselineVarianceCollapse` with exact session percentile |
| **3. Double Averaging & Shape Overfit** | **Wave 2** (`D2.2`) | `CategorizedKinematics` ($6\times 6$ binned noisy planar ramp) | `ReductionLineageAudit` (`bin_mean_r2`, `single_trial_r2`, `fev`, `linear_cv_ll`) | 7-param 2D Gaussian on bin means reports $R^2 > 0.90$ when single-trial $R^2 < 0.08$ | Dual report exposes `single_trial_r2` & `fev`; fires `EcologicalVarianceInflation` & prefers 3-param plane on raw-trial CV |
| **4. Unsubtracted Condition PSTH** | **Wave 2** (`D2.3` share)<br>**Wave 3** (`D3.4` swap) | `CategorizedKinematics` (`ConditionFactorId` `Lick_Left`/`Right`, $\operatorname{Cov}_{\mathrm{res}}=0$) | `TensorPreFlightReport::condition_psth_share` + trial-swap ensemble | Pooled 20 ms regression yields high trial-CV $R^2$ with zero moment-to-moment coupling | Fires `ConditionMeanDominance` ($>90\%$ PSTH share); `SubtractConditionMean` & Wave 3 trial-swap show residual $r \approx 0$ |
| **9. Pipeline Parameter Cliffs** | **Wave 3** (`D3.2` — *1st DAG client*) | `ExtendedWhiskerContact` (planted bandpass $\times$ threshold cliff) | `PipelineSensitivityReport` (Sobol range, sign-flip rate, Tornado weights) | Single-point parameter run hides sign flip $4\%$ away; one-at-a-time tweak misses interaction | Shared `SchemaParamSynthesizer` $\pm 10\%$ Sobol fuzzing ($K=32\text{–}64$) fires `PipelineParameterCliff` & attributes $>60\%$ variance to interacting pair |
| **Propagated Measurement Error** | **Wave 3** (`D3.3`) | `ExtendedWhiskerContact` (3D keypoints + SNR spikes) | `EvaluatedPoint` (`se_measurement`, `[q025, q975]`, `simex_bias`) | Unpropagated CI ignores keypoint/SNR noise (`coverage < 40%` under high sensor noise) | Empirical 95% CI coverage $\in [90\%, 98\%]$; detects asymmetric $\arccos$ boundary bias near $0^\circ$ |
| **1. State-Boundary Leakage** | **Wave 2** (`D2.4` static)<br>**Wave 3** (`D3.4` erosion) | `ExtendedWhiskerContact` (jittered `Contact` + heteroskedastic bend, $\beta=0$) | `TensorPreFlightReport` + `EntityId`-joined erosion curve $\hat{\beta}(k)$ | Naive logit inside $\hat{C}=1$ yields $\|z\| > 5$ despite $\beta_{\mathrm{true}} = 0$ (and passes CV) | Wave 2 flags $\hat{C}=0$ floor overlap; Wave 3 erosion $k \ge \Delta t$ drops $\|\hat{\beta}(k)\|$ by $>80\%$ & fires `EdgeFrameSensitivity` (clean on interior control) |
| **2. Strawman Terminal Shuffle** | **Wave 3** (`D3.4`) | `ExtendedWhiskerContact` (AR(1) + smoothing + overlap windows, $\theta=0$) | `ShadowDagEvaluator` null ensemble + `surrogate_acf_ratio` | Terminal row shuffle rejects true null in $>60\%$ of simulations ($\alpha = 0.05$) | Upstream IAAFT / bout-renewal DAG replay holds Type-I error $\le 0.08$ and fires `InvalidSurrogateStructureDestruction` on row shuffle |

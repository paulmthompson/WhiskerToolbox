# Propagated Uncertainty & Pre-Analytical Diagnostics — Vertical-Slice Roadmap

> **Status:** Active implementation plan for [Uncertainty Quantification & Pre-Analytical Diagnostics](../../concepts/uncertainty_and_diagnostics.qmd) and [Experimental Gotchas & Uncertainty Architecture](experimental_gotchas_and_uncertainty.qmd), co-scheduled alongside [Entity & Lineage System v2 (`Phase 6`)](../Entity/entity_lineage_v2_roadmap.md) and [`ShadowOracle` v2 (`Phases S4–S5`)](../Entity/shadow_oracle_v2_roadmap.md).  
> **Completed Foundation (`Archived` in [entity_lineage_v2_completed.md](../Entity/entity_lineage_v2_completed.md)):**
> - [x] **Entity Track A (`Phases 0–3`), Track B `Phases 4–5` (`Steps 4.1–4.2, 5.1–5.4e`), & `ShadowOracle` v2 (`Phases S1–S3`: `27 / 27` `CommandRegistry` completeness + `ICommandObserver`)** — `12 B` `EntitySlot` arena, `ContainerIdentity` + `bindDetachedPreview`, `IPayloadProvider` & `OverlayPayloadProvider`, `LazyEntityIdIndex`, `<= 4 KB` CoW views (`withTimeFrame`), compact `IndexMappings` + `CouplingStencil` + `@defgroup EntityMutationReceipts` (`SortedSpliceReceipt`, `RemovalReceipt`, `TransferReceipt`, `CopyReceipt`), zero-copy `owning*Span()` retirement/revisions, bipartite `ProvenanceDag` `OpNode` arena (`OpInputKind`, `mapping_input_slot`, `merkle_hash`), batched `TypedParamExecutor::executeBatch`, `CloneData` + `CopyByEntityIds`, and Mermaid/DOT/JSON DAG exporters.
> - [x] **Tier-2 `Diagnostics/Sampling/` (`SobolSequence`, `ParameterPerturbation`, `TransformSensitivityRegistry`)** — Live in `src/Diagnostics/Sampling/` above Tier-0 `FieldAnnotations` & intrinsic `FieldTypes.hpp` (`SampleRateHz`, `PositiveDouble`, `ChannelIndex`, `RandomSeed`).
> - [x] **Command Observer `Phases C1–C4` ([command_observer_roadmap.md](../Commands/command_observer_roadmap.md))** — Implemented; widget migration tracked in [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).  
> **Active Next Milestone (`🟢 Slice 1 — Zero Conflict With Entity 5.4 / ShadowOracle S4 / Widget Routing`):** **Vertical Slice 1 (Honest Visualization: "40-Sigma" Photometry & PSTH Over-Smoothing / $t = 0$ Bleed)** — delivers real headless `DataManagerPipelineRunner` commands, tidy CSV export with `# qc_flag:` headers, Catch2 regression tests, and frozen **Before vs. After** Python (`uv`) figures embedded in [photometry_baseline_collapse.qmd](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd) and [psth_oversmoothing_bleed.qmd](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd).

---

## 1. Tangible Goal, Architecture Guardrails, & Reproducible Case-Study Loop

### Definition of Done: One Populated Case-Study Page per Milestone

Instead of deferring all visible output to a final UI phase, **every milestone is a vertical slice whose concrete deliverable is a published documentation page** under `docs/learning-resources/uncertainty/`:

1. **Transparent Ground-Truth Generator (`uv` + Python):** A ~30-line script generates realistic synthetic CSV/NPY inputs with known ground truth (not restricted to `DataSynthesizer`).
2. **Headless Neuralyzer Execution (`DataManagerPipelineRunner`):** One reusable JSON pipeline template runs twice via `--var` (**Naive / Uncertainty Off** vs. **Calibrated / Uncertainty & QC On**), invoking `Diagnostics`-owned commands registered via `Diagnostics::register_diagnostics_commands()` and exporting tidy CSVs with `# qc_flag:` and audit-metric comment headers.
3. **Before-vs-After Figure in Quarto (`execute: freeze: auto`):** Python (`uv` + `matplotlib`) plots Neuralyzer's real exported CSVs side-by-side (and R scripts demonstrate formal downstream modeling in `brms` / `mgcv` / `ashr` where relevant). Frozen outputs in `_freeze/` keep [.github/workflows/docs.yml](../../../.github/workflows/docs.yml) fast with **zero C++ / Python / R build inside docs CI**, while C++ CI smoke-tests the exact pipeline JSON templates.
4. **Catch2 Regression Guardrails (`tests/Diagnostics/`):** Deterministic Catch2 tests assert both the quantitative Naive pathology ("Red") and calibrated Green detection/coverage + Clean Control specificity behind each figure.

### Architectural Guardrails

* **No R/Stan Inside C++:** C++ statistics exist strictly to render honest exploratory error/bias/reference bands, trigger ambient specimen-QC flags, and export sufficient statistics + propagated standard errors (`<col>_meas_sd`) to Python (`uv` plotting) and R (`brms`, `mgcv`, `glmmTMB`, `ashr`).
* **Zero Hot-SoA Overhead & Strict Tier-2 Placement:** Core element buffers (`Point2D<float>`, `AnalogTimeSeries`, `EventWithId`) add **`0 B` per element**. All headless QC, uncertainty sidecars (`VersionedEntityId`-keyed), population EM, and `ShadowDagEvaluator` logic reside in **Tier-2 `Diagnostics` (`src/Diagnostics/`)** (`0` Qt dependencies, `0` Tier-0/1 edits, no exceptions in Tier 0–2).
* **Lightweight Contracts Target (`DiagnosticsContracts`):** Pure value contracts (`DiagnosticTypes.hpp`: `QCCode`, `QCFlag`, `EvaluatedCurve`, `TensorPreFlightReport`) live in a minimal header/interface surface depending only on `Entity/EntityTypes.hpp` and STL so `PlotDataExport` and `CorePlotting` never inherit `TransformsV2`, `DataSynthesizer`, or Armadillo.

```mermaid
flowchart TD
    Done["Completed Foundation (On Main)\nEntity Track A + Phase 4 + Steps 5.1-5.3 (OpNode DAG)\nShadowOracle S1-S3 (23/23) + Diagnostics/Sampling (Sobol)"]

    subgraph S1["Slice 1 (Active Next — Zero Cross-PR Conflict)"]
        V1["Photometry ('40-Sigma') & PSTH Over-Smoothing\nDiagnosticTypes, PeriEventAnalogAudit, RateCurveAudit,\nEvaluatedCurveCSVExport, register_diagnostics_commands(),\n2 Quarto Case-Study Pages w/ uv Python Figures"]
    end

    subgraph S2["Slice 2 (Wave 1 Parallel — Closed-Form Audits & Population EM)"]
        V2A["Shot-Noise < LLOQ (Gotcha 5) +\nEmpirical Bayes 1D/2D EM (Gotcha 8)\n(w/ Entity 6.1a AxisScale, ContainerCohort, SufficiencyBundle)"]
        V2B["EventRateEstimation Tier-2 Extraction (Entity 6.2a)\nClockTicks PerTrialRateCheckpoint + RateUncertainty cleanup"]
    end

    subgraph S3["Slice 3 (Wave 2 — < 2 ms Upstream OpNode Audits)"]
        V3["Upstream Context Audits (Zero MC):\nGotcha 3 (Double Avg), Gotcha 4A (Condition PSTH),\nGotcha 1A (Boundary Overlap) (w/ Entity 6.1b/6.2b)"]
    end

    subgraph S4["Slice 4 (Wave 3 — Parallel ShadowDagEvaluator & Surrogates)"]
        V4A["Step 4a (Leaf Prep): UncertaintyRegistry +\nPerturbation & Surrogate Samplers (IAAFT, Erosion, Jitter)"]
        V4B["Step 4b: ShadowDagEvaluator over IPayloadProvider\n+ Variable-Cardinality Estimands"]
        V4C["Case Studies: Foundational Geometry Propagation,\nGotcha 9 (Sobol Cliffs), Gotcha 1B (Erosion),\nGotchas 2/4B/6B (Upstream Surrogates) + R brm_multiple Export"]
    end

    subgraph S5["Slice 5 (Wave 4 — Ambient Clinical Lab Report GUI)"]
        V5["CorePlotting ConfidenceBandMapper (via DiagnosticsContracts),\nOpenGL/SVG Ribbons, & SpecimenQCPillWidget"]
    end

    Done --> V1
    V1 --> V2A
    V1 --> V2B
    V1 --> V4A
    Done --> V4B
    V2A --> V3
    V2B --> V3
    V2B --> V4B
    V4A --> V4C
    V4B --> V4C
    V3 --> V5
    V4C --> V5
```

---

## 2. Master Case-Study Page Matrix (10 Target Documentation Pages)

| Theme | Case-Study Page (`docs/learning-resources/uncertainty/`) | Gotcha / Capability | Vertical Slice | Headless CLI Command / Engine | Before vs. After Figure |
| :--- | :--- | :--- | :---: | :--- | :--- |
| **2. Honest Visuals** | [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd) | **Gotcha 7:** "40-Sigma" Photometry Baseline Collapse | **Slice 1** *(Active)* | `EvaluatePeriEventAnalog` | `+38 Z` post-avg pre-cue SD vs. `+1.6 SD` whole-session robust SD + 94th session pct badge |
| **2. Honest Visuals** | [`psth_oversmoothing_bleed.qmd`](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd) | **Gotcha 6A:** Over-Smoothing Bias & Acausal $t=0$ Bleed | **Slice 1** *(Active)* | `EvaluatePeriEventRate` | Crushed peak + fake $t<0$ ramp ($\sigma=40\text{ ms}$) vs. split-at-$t=0$ + Total RMSE bias halo + $h_{\mathrm{CV}}^*$ |
| **1. Propagation** | `shot_noise_small_bins.qmd` | **Gotcha 5:** 10 Hz Neuron in 20 ms Bins (`< LLOQ`) | **Slice 2** | `AuditShotNoise` + `SufficiencyBundlePreset` | Raw 20 ms $r$ burying 3 Hz units vs. excess-variance de-attenuation + `(spike_count, exposure_sec)` R GLM |
| **4. Population** | `population_mixture_deconvolution.qmd` | **Gotcha 8:** `p < 0.05` Counting vs. Empirical Bayes EM | **Slice 2** | `EvaluatePopulationMixture` | Threshold bar/Venn ("18.5% responders", fake $X+Z$) vs. funnel plot (`θ̂_i` vs. `s_i`) + `34% [27–41%]` EM |
| **3. Design Matrix** | `double_averaging_overfit.qmd` | **Gotcha 3:** Double Averaging & 2D Gaussian Overfit | **Slice 3** | `AuditTrialReduction` (`PerTrialRateCheckpoint`) | $6\times 6$ bin-mean $R^2=0.97$ vs. single-trial $R^2=0.04$ + nested linear-plane CV ladder |
| **3. Design Matrix** | `condition_stereotypy_confounding.qmd` | **Gotcha 4:** Unsubtracted Condition PSTH (`Lick L/R`) | **Slice 3 + 4** | `AuditConditionCovariance` + `SubtractConditionMean` | Pooled 20 ms scatter ($r=0.78$) vs. condition-residualized scatter ($r\approx 0.02$) + trial-swap null |
| **1. Propagation** | `geometry_measurement_propagation.qmd` | **Foundational UQ:** Sensor / 3D Keypoint & Spike Error | **Slice 4** | `EvaluatePropagatedUncertainty` (`ShadowDagEvaluator`) | Unpropagated curve/scatter (`<40%` coverage) vs. 95% propagated ribbon + $\arccos$ boundary bias + R `brms::me()` |
| **1. Propagation** | `pipeline_parameter_cliffs.qmd` | **Gotcha 9:** Joint $\pm 10\%$ Sobol Pipeline Sensitivity | **Slice 4** | `EvaluatePipelineSensitivity` (`TransformSensitivityRegistry`) | Single-knob curve + trial SEM vs. nested `±10%` sensitivity band + knob-interaction Tornado chart |
| **3. Design Matrix** | `state_boundary_leakage.qmd` | **Gotcha 1:** Noisy Interval Gating & Boundary Erosion | **Slice 3 + 4** | `AuditIntervalBoundaryLeakage` (`ShadowDagEvaluator`) | Naive within-`Contact` slope ($\|z\|>5$, passes CV) vs. edge-colored scatter + $k$-frame erosion drop-off |
| **3. Design Matrix** | `upstream_surrogate_nulls.qmd` | **Gotcha 2 & 6B:** Terminal Shuffle vs. Upstream Surrogates | **Slice 4** | `EvaluateUpstreamSurrogates` (`ShadowDagEvaluator`) | Thin terminal-shuffle band (`[-0.04, 0.04]`) vs. wide IAAFT/bout-renewal chance band + max-excursion band |

---

## 3. Phased Implementation Plan

### Vertical Slice 1 (`🟢 Active Next — Zero Cross-PR Conflict`): "40-Sigma" Photometry & PSTH Over-Smoothing / $t = 0$ Bleed

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`DiagnosticsContracts` (`Tier 2` Interface — `src/Diagnostics/Contracts/`):** Pure lightweight value contracts (`QCCode`, `QCSeverity`, `QCFlag`, `EvaluatedCurve`, `ColumnShotNoiseMetrics`, `TensorPreFlightReport`) depending only on `Entity/EntityTypes.hpp` and STL. Hides zero algorithmic logic; keeps `PlotDataExport` and `CorePlotting` completely decoupled from `Diagnostics`'s heavier compute dependencies.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/`):** Owns `Audits/PeriEventAnalogAudit.{hpp,cpp}` (Gotcha 7: `WholeSessionRobustSD`, `PooledSingleTrialSD`, `LegacyTrialAveragedWindowSD`, empirical full-session exceedance percentile, autocorrelation decay $\tau_{\mathrm{ACF}}$), `Audits/RateCurveAudit.{hpp,cpp}` (Gotcha 6A: `ClockTicks`-aligned trial binning, symmetric vs. split-at-zero Gaussian smoothing, double-smoothing bias $\hat{B}_h = K_h * \hat{f}_h - \hat{f}_h$, Total RMSE bounds, LOOCV bandwidth $h_{\mathrm{CV}}^*$, `AcausalAlignmentBleed` detection), `Export/EvaluatedCurveCSVExport.{hpp,cpp}`, and `register_diagnostics_commands.{hpp,cpp}` (`EvaluatePeriEventAnalog` and `EvaluatePeriEventRate` `ICommand` wrappers).
  * **`DataManagerPipelineRunner` (`Tier 2` CLI — `src/DataManagerPipelineRunner/`):** Links `WhiskerToolbox::Diagnostics` privately and invokes `Neuralyzer::Diagnostics::register_diagnostics_commands()` alongside existing `DataSynthesizer`, `DeepLearning`, and `TransformsV2` command registrars.
* **Non-Goals / Forbidden Knowledge:**
  * **`src/Commands/`, `src/Entity/`, `src/DataObjects/`, `src/DataManager/`, and `src/WhiskerToolbox/` are 100% untouched** in Slice 1 (`0` merge conflicts with Entity `5.4`, `ShadowOracle S4`, or Widget Command Routing).
  * Zero Qt dependencies; zero exceptions in `Diagnostics` (return `std::optional` / `std::expected` / `CommandResult::error`).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DiagnosticsContracts` | `Tier 2` (Interface) | **NEW:** `Diagnostics/Contracts/DiagnosticTypes.hpp` (`Entity/EntityTypes.hpp` + STL only; zero `<rfl/json.hpp>`) | `INTERFACE WhiskerToolbox::Entity` | Leaf header-only target |
| `Diagnostics` | `Tier 2` | **NEW:** `Audits/PeriEventAnalogAudit.hpp`, `Audits/RateCurveAudit.hpp`, `Export/EvaluatedCurveCSVExport.hpp`, `register_diagnostics_commands.hpp` | `PUBLIC DiagnosticsContracts`, `PUBLIC DataManager`, `PRIVATE Commands`, `PRIVATE spdlog::spdlog` | `Diagnostics` + `DataManagerPipelineRunner` + `test_diagnostics` |
| `DataManagerPipelineRunner` | `Tier 2` (CLI) | `None` (`main.cpp` calls `register_diagnostics_commands()`) | `PRIVATE WhiskerToolbox::Diagnostics` | Single CLI executable |
| `test_diagnostics` | `Test` | **NEW:** `tests/Diagnostics/PeriEventAnalogAudit.test.cpp`, `tests/Diagnostics/RateCurveAudit.test.cpp` | `PRIVATE DataManager`, `PRIVATE Commands` | Single leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Diagnostics/Contracts/DiagnosticTypes.hpp
// Lightweight Qt-free contracts (Entity/EntityTypes.hpp + STL only; no <rfl/json.hpp> or TensorData).
namespace Neuralyzer::Diagnostics {

enum class QCCode : std::uint8_t {
    Clean = 0,
    StateBoundaryLeakage = 1,
    EdgeFrameSensitivity = 2,
    InvalidSurrogateStructureDestruction = 3,
    EcologicalVarianceInflation = 4,
    SimplerBaselinePreferred = 5,
    ConditionMeanDominance = 6,
    BelowShotNoiseLLOQ = 7,
    AcausalAlignmentBleed = 8,
    BaselineVarianceCollapse = 9,
    ProbeBackgroundShift = 10,
    PipelineParameterCliff = 11
};

enum class QCSeverity : std::uint8_t { Info = 0, Caution = 1, Warning = 2 };

struct QCFlag {
    QCCode code = QCCode::Clean;
    QCSeverity severity = QCSeverity::Info;
    std::string plain_message;
    std::vector<std::pair<std::string, double>> metrics;
    std::string remedy_id;
};

struct EvaluatedCurve {
    std::vector<double> axis_coords;           ///< Physical bin centers (e.g. ms relative to trigger)
    std::vector<double> values;                ///< Point estimate
    std::vector<double> se_trial;              ///< Between-trial standard error
    std::vector<double> se_measurement;        ///< Propagated upstream measurement SE (Slice 4)
    std::vector<double> smoothing_bias;        ///< Double-smoothing estimate (K_h * f_h - f_h)
    std::vector<double> ci_lower;              ///< Total RMSE / quantile lower band
    std::vector<double> ci_upper;              ///< Total RMSE / quantile upper band
    std::vector<double> pipeline_fuzz_lower;   ///< Gotcha 9 Sobol envelope (Slice 4)
    std::vector<double> pipeline_fuzz_upper;
    std::vector<double> null_ref_lower;        ///< Structure-preserving surrogate band (Slice 4)
    std::vector<double> null_ref_upper;
    std::size_t n_trials = 0;
    std::size_t n_degenerate_draws = 0;
    std::vector<QCFlag> qc_flags;
};

struct ColumnShotNoiseMetrics {
    std::string column_name;
    double mean_count_per_bin = 0.0;
    double zero_fraction = 0.0;
    double poisson_correlation_ceiling = 1.0;
    double excess_rate_variance = 0.0;
};

struct TensorPreFlightReport {
    EntityId tensor_container_id{0};
    std::size_t num_rows = 0;
    double effective_dofs = 0.0;
    double condition_psth_covariance_share = 0.0;
    double complement_variance_ratio = 1.0;
    std::vector<ColumnShotNoiseMetrics> shot_noise_columns;
    std::vector<QCFlag> qc_flags;
};

} // namespace Neuralyzer::Diagnostics
```

```cpp
// NEW: src/Diagnostics/Audits/PeriEventAnalogAudit.hpp
namespace Neuralyzer::Diagnostics {

enum class BaselineZScoreMode : std::uint8_t {
    WholeSessionRobustSD = 0,       ///< Default: 1.4826 * MAD over uncropped session AnalogTimeSeries
    PooledSingleTrialSD = 1,        ///< RMS pooled single-trial baseline SD: sqrt(mean_k(sigma_k^2))
    LegacyTrialAveragedWindowSD = 2 ///< Deprecated: SD of already-averaged pre-cue curve (emits BaselineVarianceCollapse)
};

struct PeriEventAnalogOptions {
    int64_t pre_window_ticks = 100;         ///< Physical ClockTicks before each trigger
    int64_t post_window_ticks = 300;        ///< Physical ClockTicks after each trigger
    int64_t baseline_start_ticks = -100;    ///< Pre-trigger baseline start (relative ClockTicks)
    int64_t baseline_end_ticks = 0;         ///< Pre-trigger baseline end (relative ClockTicks)
    double sample_rate_hz = 100.0;          ///< Physical axis conversion (ticks -> ms)
    BaselineZScoreMode mode = BaselineZScoreMode::WholeSessionRobustSD;
};

struct BaselineNormalizationAudit {
    double whole_session_robust_sd = 0.0;
    double denominator_sd_used = 0.0;
    double sd_collapse_ratio = 1.0;              ///< whole_session_robust_sd / denominator_sd_used
    double peak_physical_delta = 0.0;
    double peak_reported_z = 0.0;
    double peak_session_exceedance_percentile = 0.0; ///< Empirical [0, 100] percentile on full session trace
    double tau_acf_ms = 0.0;
    double baseline_duration_over_tau_acf = 0.0;     ///< T_base / tau_ACF
};

struct PeriEventAnalogResult {
    EvaluatedCurve curve;
    BaselineNormalizationAudit audit;
};

[[nodiscard]] std::optional<PeriEventAnalogResult> evaluatePeriEventAnalog(
        AnalogTimeSeries const & analog,
        DigitalEventSeries const & triggers,
        PeriEventAnalogOptions const & opts = {});

} // namespace Neuralyzer::Diagnostics
```

```cpp
// NEW: src/Diagnostics/Audits/RateCurveAudit.hpp
namespace Neuralyzer::Diagnostics {

enum class RateKernelMode : std::uint8_t {
    SplitAtZeroGaussian = 0, ///< Default: boundary-normalized Gaussian split cleanly at t = 0 (zero acausal bleed)
    SymmetricGaussian = 1    ///< Legacy symmetric convolution across t = 0 (triggers AcausalAlignmentBleed check)
};

struct PeriEventRateOptions {
    int64_t pre_window_ticks = 200;    ///< Physical ClockTicks before trigger
    int64_t post_window_ticks = 200;   ///< Physical ClockTicks after trigger
    int64_t bin_width_ticks = 2;       ///< Bin width in ClockTicks
    double ticks_per_second = 1000.0;  ///< Clock conversion to Hz and ms
    RateKernelMode kernel_mode = RateKernelMode::SplitAtZeroGaussian;
    double sigma_ms = 12.0;            ///< Gaussian bandwidth sigma in ms (0 = unsmoothed histogram)
};

struct RateCurveAuditMetrics {
    double h_cv_optimal_ms = 0.0;          ///< Leave-one-trial-out CV optimal Gaussian sigma (ms)
    double max_abs_smoothing_bias_hz = 0.0;
    double pre_zero_bleed_hz = 0.0;        ///< Max symmetric vs. split-at-zero difference in [-2*sigma, 0)
    double pre_zero_bleed_z = 0.0;         ///< Bleed magnitude normalized by pre-zero trial SE
};

struct PeriEventRateResult {
    EvaluatedCurve curve;
    RateCurveAuditMetrics audit;
};

[[nodiscard]] std::optional<PeriEventRateResult> evaluatePeriEventRate(
        DigitalEventSeries const & spikes,
        DigitalEventSeries const & triggers,
        PeriEventRateOptions const & opts = {});

} // namespace Neuralyzer::Diagnostics
```

```cpp
// NEW: src/Diagnostics/Export/EvaluatedCurveCSVExport.hpp
namespace Neuralyzer::Diagnostics {

struct CurveCSVMetadata {
    std::string export_type;                                       ///< e.g. "peri_event_analog" or "peri_event_rate"
    std::vector<std::pair<std::string, std::string>> header_kv;    ///< Written as `# key: value` comments
};

[[nodiscard]] std::string formatEvaluatedCurveCSV(
        EvaluatedCurve const & curve,
        CurveCSVMetadata const & metadata = {},
        std::string_view delimiter = ",");

} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/register_diagnostics_commands.hpp
namespace Neuralyzer::Diagnostics {
/// Register headless Diagnostics commands (`EvaluatePeriEventAnalog`, `EvaluatePeriEventRate`, ...)
/// with CommandRegistry. Called by DataManagerPipelineRunner/main.cpp (safe to call multiple times).
void register_diagnostics_commands();
} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered & Sub-Steps (`Steps 1.1–1.4`)
* **Alternatives Considered:**
  * *Selected:* Register `EvaluatePeriEventAnalog` / `EvaluatePeriEventRate` from `Diagnostics` via `register_diagnostics_commands()` (matching `DataSynthesizer` and `DeepLearning`), expose `DiagnosticsContracts` as a lightweight interface target, and generate figures via `uv` + Python scripts feeding CSVs into `DataManagerPipelineRunner` with Quarto `freeze: auto`.
  * *Rejected:* (a) Adding diagnostic commands inside `src/Commands/` (causes upward dependency from `Commands` to `Diagnostics` and conflicts with parallel `ShadowOracle`/Entity work); (b) linking `PlotDataExport`/`CorePlotting` to full `Diagnostics` (drags Armadillo/`TransformsV2` into lightweight plotting targets); (c) compiling C++ inside `.github/workflows/docs.yml` (slows docs CI by 20–40 min).
* **Step 1.1:** Implement `DiagnosticsContracts` (`DiagnosticTypes.hpp`), `PeriEventAnalogAudit`, and `RateCurveAudit` + Catch2 Red/Green tests (`PeriEventAnalogAudit.test.cpp`, `RateCurveAudit.test.cpp`).
* **Step 1.2:** Implement `EvaluatedCurveCSVExport`, `register_diagnostics_commands()`, and wire into `DataManagerPipelineRunner/main.cpp` + end-to-end JSON command test.
* **Step 1.3:** Run the `uv` Python data generators + `DataManagerPipelineRunner` (Naive vs. Calibrated) + plotting scripts for [photometry_baseline_collapse.qmd](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd) and [psth_oversmoothing_bleed.qmd](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd), flip `eval: true` with `freeze: auto`, and verify the live figures.
* **Step 1.4:** Add a lightweight CI smoke check verifying the two tutorial JSON templates pass `DataManagerPipelineRunner --validate` and execute cleanly.

---

### Vertical Slice 2 (`Wave 1 Parallel`): Shot-Noise `< LLOQ` (Gotcha 5), Population EM (Gotcha 8), & Tier-2 `EventRateEstimation` (`Entity Phase 6.1a/6.2a`)

* **Co-Implemented With:** [`Entity Steps 6.1a & 6.2a`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract--per-trial-checkpoint-leases--wave-1-parallel-start--wave-23-glue) (`AxisScale`, `RowType::ContainerCohort`, `SufficiencyBundlePreset`, and promoting `EventRateEstimation` from Tier 3 → Tier 2).
* **Deliverable Pages:** `shot_noise_small_bins.qmd` & `population_mixture_deconvolution.qmd` (including R `ashr` / Poisson-offset `glmmTMB` starter script export).

#### Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Diagnostics` | `Tier 2` | `Contracts/OutputUncertaintyStore.hpp`, `Audits/ShotNoiseAudit.hpp`, `Population/EmpiricalBayesMixture.hpp`, `Export/RStarterGenerator.hpp` | `PRIVATE CoreMath` (Armadillo), `PUBLIC WhiskerToolbox::TensorData` | `Diagnostics` + `test_diagnostics` |
| `EventRateEstimation` | `Tier 3 -> Tier 2` (`src/EventRateEstimation/`) | `TensorRateSummary.hpp` (`PerTrialRateCheckpoint`, `ClockTicksAlignmentWindow`); remove `std::throw_with_nested`, keep `PlotAlignmentData` helper in a Tier-3 shim, reconcile `RateUncertainty.hpp` stubs | `- PlotAlignmentWidget`, `+ WhiskerToolbox::TensorData` | `PSTHWidget`, `HeatmapWidget`, `Diagnostics` |
| `PlotDataExport` | `Tier 2` (Interface) | `HistogramCSVExport.hpp`, `HeatmapCSVExport.hpp`, `TensorSufficiencyCSVExport.hpp` | `+ DiagnosticsContracts` (lightweight only!) | CSV export callers only |

#### Key Header Sketches (Google)

```cpp
// NEW: src/Diagnostics/Contracts/OutputUncertaintyStore.hpp
namespace Neuralyzer::Diagnostics {
struct ParametricColumnSE {
    std::vector<std::string> column_names;
    std::vector<std::vector<float>> column_meas_sd; ///< [col][row] -> exported as <col>_meas_sd
};
struct RealizationEnsembleTable {
    std::size_t num_draws = 0;
    std::size_t n_degenerate_draws = 0;
    std::vector<std::shared_ptr<TensorData const>> draws;
};
using OutputUncertaintyVariant = std::variant<EvaluatedCurve, ParametricColumnSE, RealizationEnsembleTable>;

class OutputUncertaintyStore {
public:
    void put(VersionedEntityId target, OutputUncertaintyVariant payload);
    [[nodiscard]] std::optional<OutputUncertaintyVariant> find(VersionedEntityId target) const;
    void eraseContainer(EntityId container_id);
};
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Population/EmpiricalBayesMixture.hpp
namespace Neuralyzer::Diagnostics {
struct PopulationMixtureSummary {
    double non_responder_baseline_mean = 0.0; ///< mu_0_hat (flags ProbeBackgroundShift when shifted)
    double non_responder_null_sd = 0.0;       ///< tau_0_hat
    double responder_prevalence = 0.0;        ///< 1 - pi_0_hat
    double prevalence_ci_low = 0.0;
    double prevalence_ci_high = 0.0;
    std::vector<double> shrunk_posterior_means;
    std::vector<double> local_false_sign_rates;
    std::vector<QCFlag> qc_flags;
};

/// < 5 ms fixed-grid scale-mixture EM deconvolution over {(theta_hat_i, s_i)} for M ~ 400+ units.
[[nodiscard]] PopulationMixtureSummary fitHeteroskedasticScaleMixture1D(
        std::span<double const> estimates,
        std::span<double const> standard_errors);

[[nodiscard]] double estimateConjunctiveEnrichmentDifference2D(
        std::span<double const> est_x, std::span<double const> se_x,
        std::span<double const> est_z, std::span<double const> se_z);
} // namespace Neuralyzer::Diagnostics
```

---

### Vertical Slice 3 (`Wave 2`): Upstream `OpNode` Context-Retention Audits (`< 2 ms`, Zero Monte Carlo)

* **Prerequisites:** `Entity Steps 6.1b & 6.2b` (`TensorDesign` / `EventRateEstimation` emitting `OpInputKind` + `mapping_input_slot` edges) + Slice 2 `PerTrialRateCheckpoint`.
* **Deliverable Pages:** `double_averaging_overfit.qmd` (Gotcha 3), `condition_stereotypy_confounding.qmd` (Gotcha 4A + `TensorDesign` `SubtractConditionMean` preset), and static pre-flight portion of `state_boundary_leakage.qmd` (Gotcha 1A).
* **Owning Module:** `Diagnostics` (`Tier 2` — `src/Diagnostics/Audits/ContextRetentionAudits.hpp`) operating strictly over `IPayloadProvider const &` + `EntityRegistry const &` (zero `DataManager &` coupling) + `TensorDesign` (`SubtractConditionMean` built-in preset).

```cpp
// NEW: src/Diagnostics/Audits/ContextRetentionAudits.hpp
namespace Neuralyzer::Diagnostics {

struct ReductionLineageAudit {
    double aggregated_bin_r2 = 0.0;
    double single_trial_r2 = 0.0;
    double split_half_explainable_ceiling_fev = 0.0;
    double effective_dofs = 0.0;
    double held_out_linear_plane_loglik = 0.0;
    double held_out_complex_fit_loglik = 0.0;
    std::vector<QCFlag> qc_flags;
};

[[nodiscard]] ReductionLineageAudit auditTrialReductionInflation(
        TensorData const & collapsed_summary,
        RateEstimation::PerTrialRateCheckpoint const & uncollapsed_trials,
        Entity::Lineage::CouplingStencil const & spatial_or_temporal_stencil);

void enrichPreFlightWithUpstreamContext(
        VersionedEntityId tensor_target,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityGroupManager const * groups,
        TensorPreFlightReport & in_out_report);

} // namespace Neuralyzer::Diagnostics
```

---

### Vertical Slice 4 (`Wave 3`): Parallel `ShadowDagEvaluator`, Propagated Measurement Error, Sobol Parameter Cliffs, & Upstream Surrogates

* **Split:** **Step 4a (Leaf Prep — ready anytime)** implements `UncertaintyRegistry` + seeded `PerturbationSamplers` & `SurrogateSamplers` (IAAFT, local spike jitter, bout-renewal, $k$-frame interval erosion, zero-copy `withTimeFrame` clock jitter) + optional DLC `likelihood` retention in `DataManagerIO` (`Point_Data_CSV.hpp`). **Step 4b** implements multi-threaded `ShadowDagEvaluator` compiling minimal $M$-node `OpNode` subgraphs into dense `0..M-1` thread-local `OverlayPayloadProvider` slots (`0` `DataManager` clones, `0` `EntityRegistry` locks/slots).
* **Deliverable Pages:** `geometry_measurement_propagation.qmd` (Foundational UQ + R `brms::me()` / `brm_multiple()`), `pipeline_parameter_cliffs.qmd` (Gotcha 9 via live `TransformSensitivityRegistry` + `SobolSequence`), `state_boundary_leakage.qmd` (Gotcha 1B erosion curve), and `upstream_surrogate_nulls.qmd` (Gotchas 2, 4B, 6B).

```cpp
// NEW: src/Diagnostics/Uncertainty/UncertaintyRegistry.hpp
namespace Neuralyzer::Diagnostics {
struct KeypointNoiseModel {
    double isotropic_sd_px = 1.0;
    double ar1_rho = 0.0;
    std::shared_ptr<std::vector<float> const> per_element_likelihood{};
};
struct PointProcessErrorModel {
    double false_positive_prob = 0.0;
    double false_negative_rate_hz = 0.0;
    ClockTicks timing_jitter_sd_ticks{0};
};
struct AnalogNoiseModel { double noise_sd = 0.0; double ar1_rho = 0.0; };
struct IntervalBoundaryJitterModel {
    ClockTicks onset_jitter_sd_ticks{0};
    ClockTicks offset_jitter_sd_ticks{0};
};
struct ClockSyncJitterModel { ClockTicks monotonic_ttl_jitter_sd_ticks{0}; };

using SourceUncertaintyModel = std::variant<
        KeypointNoiseModel, PointProcessErrorModel, AnalogNoiseModel,
        IntervalBoundaryJitterModel, ClockSyncJitterModel>;

class UncertaintyRegistry {
public:
    void setModel(EntityId container_or_clock_id, SourceUncertaintyModel model);
    [[nodiscard]] std::optional<SourceUncertaintyModel> findModel(EntityId container_or_clock_id) const;
    void removeModel(EntityId container_or_clock_id);
};
} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/ShadowDag/ShadowDagEvaluator.hpp
namespace Neuralyzer::Diagnostics {
using TargetEstimandFn = std::function<std::optional<std::vector<double>>(TensorData const & draw_tensor)>;

struct ShadowEvalOptions {
    std::size_t num_draws = 64;
    std::uint64_t master_seed = 0x5EED1234ULL;
    std::size_t max_worker_threads = 0;
    std::stop_token stop_token{};
};

struct ShadowEnsembleResult {
    std::size_t completed_draws = 0;
    std::size_t n_degenerate_draws = 0;
    std::vector<double> cell_mean, cell_sd, cell_q025, cell_q975;
    std::vector<double> estimand_q025, estimand_median, estimand_q975;
    std::vector<double> anchor_row_survival_prob;
};

class ShadowDagEvaluator {
public:
    ShadowDagEvaluator(IPayloadProvider const & base_payloads, EntityRegistry const & registry);

    [[nodiscard]] ShadowEnsembleResult evaluatePropagatedUncertainty(
            VersionedEntityId target,
            UncertaintyRegistry const & uncertainty_reg,
            ShadowEvalOptions const & opts,
            TargetEstimandFn optional_estimand = {}) const;

    [[nodiscard]] ShadowEnsembleResult evaluatePipelineParameterSensitivity(
            VersionedEntityId target,
            TransformSensitivityRegistry const & sensitivity_reg,
            SobolPerturbationOptions const & sobol_opts,
            ShadowEvalOptions const & eval_opts,
            TargetEstimandFn optional_estimand = {}) const;
};
} // namespace Neuralyzer::Diagnostics
```

---

### Vertical Slice 5 (`Wave 4`): Ambient "Clinical Lab Report" GUI Integration

* **Owning Modules & Tiers:**
  * **`CorePlotting` (`Tier 2` — `src/CorePlotting/Mappers/ConfidenceBandMapper.hpp`):** Links only `DiagnosticsContracts` (never full `Diagnostics`) to map `EvaluatedCurve` ribbons (`inner_variance_ribbon`, `outer_bias_halo`, `null_reference_band`) into `RenderablePolygonBatch` / `RenderablePolyLineBatch` geometry with OpenGL + `PlottingSVG` parity.
  * **`WhiskerToolbox` (`Tier 3` — `src/WhiskerToolbox/Plots/Common/SpecimenQCPillWidget.hpp`):** Renders quiet status badges + one-click remedy previews (`split_kernel_t0`, `use_whole_session_sd`, `trim_edge_frames_2`, `subtract_condition_mean`, `show_parameter_tornado`, `export_r_starter`) in `PSTHWidget`, `LinePlotWidget`, `ScatterPlotWidget`, `DataViews`, and `MLCore_Widget`. Zero statistical math in Qt widget `.cpp` files.

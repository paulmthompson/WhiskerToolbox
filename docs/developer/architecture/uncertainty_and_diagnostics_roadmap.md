# Propagated Uncertainty & Pre-Analytical Diagnostics — Active TDD Roadmap (`Waves 1–4`)

> **Status:** Active implementation plan for [Experimental Gotchas & Design-Matrix Diagnostics](experimental_gotchas_and_uncertainty.qmd), co-scheduled in **four parallelizable waves (`Waves 1–4`)** alongside [Entity & Lineage System v2 Roadmap (`Track B Phases 4–6`)](../Entity/entity_lineage_v2_roadmap.md) and [`ShadowOracle` v2 Roadmap (`Phases S4–S5`)](../Entity/shadow_oracle_v2_roadmap.md).  
> **Completed Foundation (`Archived` in [entity_lineage_v2_completed.md](../Entity/entity_lineage_v2_completed.md)):**
> - [x] **Entity Track A (`Phases 0–3`), Track B `Phase 4` + `Steps 5.1–5.3`, & `ShadowOracle` v2 (`Phases S1–S3`: `23 / 23` = 100% `CommandRegistry` completeness + `ICommandObserver`)** — `12 B` `EntitySlot` arena, `ContainerIdentity` + 1-slot `bindDetachedPreview`, `IPayloadProvider` & `OverlayPayloadProvider`, `LazyEntityIdIndex`, `<= 4 KB` CoW views (`withTimeFrame`), compact `IndexMappings` + `ClockTicksWindow` `CouplingStencil`, bipartite `ProvenanceDag` `OpNode` arena, batched `TypedParamExecutor::executeBatch`, `CloneData` + `CopyByEntityIds`, and Mermaid/DOT/JSON DAG exporters.
> - [x] **Tier-2 `Diagnostics/Sampling/` (`SobolSequence`, `ParameterPerturbation`, `TransformSensitivityRegistry`)** — Live in `src/Diagnostics/Sampling/` above Tier-0 `FieldAnnotations` & intrinsic `FieldTypes.hpp` (`SampleRateHz`, `PositiveDouble`, `ChannelIndex`, `RandomSeed`).
> - [x] **Command Observer `Phases C1–C4` ([command_observer_roadmap.md](../Commands/command_observer_roadmap.md))** — Implemented on partner branch *(pending merge)*; follow-on widget migration tracked in [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).  
> **Active Parallel Entry Points (`🟢 Waves 1 & 2 Unlocked Today`):** **`Phase D1` (`Steps D1.1–D1.5`, w/ [Entity `Phase 6` `Steps 6.1a/6.2a`](../Entity/entity_lineage_v2_roadmap.md))**, **`Phase D2` (`Steps D2.1–D2.4`: `< 2 ms` upstream `OpNode` context audits)**, and **`Step D3.1` / `Step D3.3a` (`ShadowDagEvaluator` & perturbation/surrogate kernels)** are all unblocked and execute in parallel with [Entity `Steps 5.4a–5.4e`](../Entity/entity_lineage_v2_roadmap.md) (container-owned mutation receipts), [`ShadowOracle` `Phase S4`](../Entity/shadow_oracle_v2_roadmap.md), and [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).

---

## 1. Purpose, Guardrails, & Cross-Roadmap Wave Schedule

1. **Propagated experimental measurement uncertainty & smoothing-bias tracking** across multi-step pipelines (`TransformsV2`, `EventRateEstimation`, `TensorDesign`).
2. **Ambient pre-analytical quality-control (`QCFlag`) & structure-matched reference bands** ("Clinical Lab Report" UX) catching all nine cataloged experimental gotchas without requiring users to configure hypothesis tests.
3. **Early-landing headless exports (`PlotDataExport`, `TensorData` CSV, & `.R` starter scripts)** for formal modeling in R (`brms`, `mgcv`, `glmmTMB`, `ashr`) in **Waves 1–3**, decoupled from Wave 4 UI work.

### Architectural Guardrails & TDD Protocol

* **No R/Stan Inside C++:** C++ statistics exist strictly to render honest visual error/bias/reference bands, trigger ambient specimen-QC flags, and export sufficient statistics + propagated standard errors (`<col>_meas_sd`).
* **Zero Hot-SoA Overhead & Strict Tier-2 Placement:** Core element buffers (`Point2D<float>`, `AnalogTimeSeries`, `EventWithId`) add **`0 B` per element**. All headless QC, uncertainty sidecars (`EntityId`-keyed), population EM, and `ShadowDagEvaluator` logic reside in the **Tier-2 `Diagnostics` (`WhiskerToolbox::Diagnostics`, `src/Diagnostics/`)** static library (`0` Qt dependencies, `0` Tier-0/1 edits).
* **Two-Step TDD ("Red Characterization $\to$ Calibrated Green"):** Every step exposes a Qt-free C++ interrogation struct, demonstrates the quantitative naive pathology on one of four deterministic **Trap Scenarios** (`tests/DataManager/fixtures/scenarios/`: `ExtendedWhiskerContactScenario`, `CategorizedKinematicsScenario`, `SlowPhotometryScenario`, `PopulationProbeScenario`), and proves **both** calibrated detection/coverage on the Trap config and `QCCode::Clean` specificity on a matched Clean Control config.

```mermaid
flowchart TD
    subgraph W1["Wave 1 — Ready Immediately in Parallel (Zero OpNode Dependency)"]
        S3["ShadowOracle Step S3d\n21/21 CommandFuzzCatalog +\nICommandInterceptor"]
        E4["Entity Phase 4\nIndexMappings (4.1) +\nCouplingStencil (4.2)"]
        D1["Diagnostics Phase D1 + Entity 6.1a/6.2a\nContracts & 4 Trap Scenarios (D1.1),\nTier-2 Rate Summaries & Gotchas 5, 6A, 7, 8 (D1.2-D1.4),\n& Early CSV + .R Export Part 1 (D1.5)"]
        D33a["Diagnostics Step D3.3a (Leaf Prep)\nEntityId UncertaintyRegistry &\nStandalone Perturbation/Surrogate Kernels"]
    end

    subgraph W2["Wave 2 — Executable OpNode DAG & Zero-MC Context Audits"]
        E5["Entity Phase 5 + 6.1b/6.2b\nProvenanceDag OpNode Arena,\nTypedParamExecutor::executeBatch"]
        S4["ShadowOracle Phase S4\nTransformFuzzCatalog &\nMetamorphic Laws M1/M2"]
        D2["Diagnostics Phase D2 (< 2 ms, 0 MC)\nUpstream OpNode Context Audits:\nGotchas 7 (session), 3, 4A, 1A"]
    end

    subgraph W3["Wave 3 — Parallel ShadowDagEvaluator & Full Export"]
        D31["Diagnostics Step D3.1\nShadowDagEvaluator over IPayloadProvider\n+ Variable-Cardinality Estimands"]
        S5["ShadowOracle Phase S5\nFuzzTest Shrinking & 200k O(M) Gate"]
        D32["Step D3.2: Gotcha 9\nTransformSensitivityRegistry Sobol Sweeps"]
        D33["Step D3.3b: Propagated Error\n+ Gotcha 8 (propagated s_i)"]
        D34["Step D3.4: Gotcha 1B Erosion +\nGotchas 2, 4B, 6B Surrogates"]
        D35["Step D3.5: Headless Export Part 2\n(<col>_meas_sd, Multiverse, brm_multiple)"]
    end

    subgraph W4["Wave 4 — Ambient Clinical Lab Report UI"]
        D4["Diagnostics Phase D4\nCorePlotting ConfidenceBandMapper,\nOpenGL/SVG Ribbons & Quiet QC Pills"]
    end

    E4 --> E5
    E5 --> S4
    E5 --> D2
    D1 --> D2
    E5 --> D31
    D1 --> D31
    E5 --> S5
    D31 --> D32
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

---

## 2. Wave-Aligned Phased Implementation Plan

### Phase D1 (Wave 1 — `🟢 Ready Immediately in Parallel`): Interrogation Contracts, 4 Trap Scenarios, Headless `TensorData` Summaries, Closed-Form Single-Table Audits, & Early Export (Part 1)

* **Co-Implemented With:** [`Entity & Lineage` `Steps 6.1a & 6.2a`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract--per-trial-checkpoint-leases--wave-1-parallel-start--wave-23-glue) (`AxisScale`, `RowType::ContainerCohort`, `SufficiencyBundlePreset`, and Tier-2 `EventRateEstimation` extraction).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/`):** Owns universal Qt-free interrogation contracts (`Contracts/`), closed-form single-table/curve operator audits (`Audits/`: double-smoothing bias, `t = 0` acausal bleed, shot-noise `< LLOQ` & excess rate variance), `< 5 ms` 1D/2D Empirical Bayes population deconvolution (`Population/`), `EntityId`-keyed `OutputUncertaintyStore`, and `.R` starter template generation (`Export/`). Hides EM grid/quadrature and kernel-convolution internals.
  * **`EventRateEstimation` (`Tier 2` — promoted from Tier-3 `src/WhiskerToolbox/Plots/Common/EventRateEstimation/` to `src/EventRateEstimation/`):** Owns safe `BaselineZScoreMode` denominators (`WholeSessionRobustSD` / `PooledSingleTrialSD`) and `PerTrialRateCheckpoint` gathering in `ClockTicks`.
  * **`PlotDataExport` (`Tier 2` — `src/PlotDataExport/`):** Extends header-only CSV writers to serialize optional `EvaluatedCurve` bands and `# qc_flag:` metadata comment headers.
* **Non-Goals / Forbidden Knowledge:** Zero edits to Tier-0 libraries; `TensorData` (`Tier 1`) does not embed uncertainty or QC fields (only optional `AxisScale` from `Entity Step 6.1a`); `0` Qt dependencies anywhere in `Diagnostics`, `EventRateEstimation`, or `PlotDataExport`.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Diagnostics` | `Tier 2` | `Contracts/DiagnosticTypes.hpp`, `Contracts/OutputUncertaintyStore.hpp`, `Audits/RateCurveAudit.hpp`, `Audits/ShotNoiseAudit.hpp`, `Population/EmpiricalBayesMixture.hpp`, `Export/RStarterGenerator.hpp` | `+ DataManager`, `+ WhiskerToolbox::TensorData`, `+ WhiskerToolbox::Entity`, `+ EventRateEstimation` (PRIVATE: `CoreMath` / Armadillo) | `Diagnostics` + `test_diagnostics` only |
| `EventRateEstimation` | `Tier 3 -> Tier 2` (`src/EventRateEstimation/`) | `RateNormalization.hpp` (`BaselineZScoreMode`), `TensorRateSummary.hpp` | `- PlotAlignmentWidget`, `+ WhiskerToolbox::TensorData` | `PSTHWidget`, `HeatmapWidget`, `Diagnostics` |
| `PlotDataExport` | `Tier 2` (Interface) | `HistogramCSVExport.hpp`, `HeatmapCSVExport.hpp`, `TensorSufficiencyCSVExport.hpp` | `+ WhiskerToolbox::Diagnostics` (or lightweight `Contracts` struct span) | CSV export callers only |
| `test_diagnostics` | `Test` | `tests/DataManager/fixtures/scenarios/{ExtendedWhiskerContact,CategorizedKinematics,SlowPhotometry,PopulationProbe}Scenario.hpp`, `tests/Diagnostics/test_gotcha_characterizations.test.cpp` | `+ DataSynthesizer`, `+ TensorDesign`, `+ PlotDataExport` | Leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Diagnostics/Contracts/DiagnosticTypes.hpp
// Lightweight Qt-free interrogation contracts (no <rfl/json.hpp> in public header).
namespace Neuralyzer::Diagnostics {

enum class QCCode : std::uint8_t {
    Clean = 0,
    StateBoundaryLeakage = 1,             ///< Gotcha 1A: high C_hat=0 noise overlap / edge-localized slope
    EdgeFrameSensitivity = 2,             ///< Gotcha 1B: >80% slope collapse under k-frame interval erosion
    InvalidSurrogateStructureDestruction = 3, ///< Gotcha 2: terminal shuffle destroys source ACF
    EcologicalVarianceInflation = 4,      ///< Gotcha 3: bin_mean_r2 >> single_trial_r2 / FEV ceiling
    SimplerBaselinePreferred = 5,         ///< Gotcha 3: raw-trial CV prefers linear plane over complex surface
    ConditionMeanDominance = 6,           ///< Gotcha 4: >90% covariance driven by unsubtracted condition PSTH
    BelowShotNoiseLLOQ = 7,               ///< Gotcha 5: expected count mu = lambda * dt below LLOQ ceiling
    AcausalAlignmentBleed = 8,            ///< Gotcha 6: symmetric kernel bleeds post-t=0 evoked step into t<0
    BaselineVarianceCollapse = 9,         ///< Gotcha 7: post-average short pre-cue SD shrinks >5x vs session SD
    ProbeBackgroundShift = 10,            ///< Gotcha 8: non-responder baseline mu_0 shifted significantly != 0
    PipelineParameterCliff = 11           ///< Gotcha 9: Sobol local hyperparameter sweep crosses sign/degeneracy cliff
};

enum class QCSeverity : std::uint8_t { Info = 0, Caution = 1, Warning = 2 };

struct QCFlag {
    QCCode code = QCCode::Clean;
    QCSeverity severity = QCSeverity::Info;
    std::string plain_message;                 ///< Human-readable clinical specimen note
    std::vector<std::pair<std::string, double>> metrics; ///< Deterministic ordered key-value diagnostics
    std::string remedy_id;                     ///< Action ID for one-click UI/CLI preview (e.g. "split_kernel_t0")
};

struct EvaluatedCurve {
    std::vector<double> axis_coords;           ///< Physical bin centers (e.g. ms relative to trigger)
    std::vector<double> values;                ///< Point estimate
    std::vector<double> se_trial;              ///< Between-trial standard error
    std::vector<double> se_measurement;        ///< Propagated upstream measurement SE (Wave 3)
    std::vector<double> smoothing_bias;        ///< Double-smoothing estimate (K_h * f_h - f_h)
    std::vector<double> ci_lower;              ///< Total RMSE / quantile lower band
    std::vector<double> ci_upper;              ///< Total RMSE / quantile upper band
    std::vector<double> pipeline_fuzz_lower;   ///< Gotcha 9 Sobol specification envelope (Wave 3)
    std::vector<double> pipeline_fuzz_upper;
    std::vector<double> null_ref_lower;        ///< Structure-preserving surrogate reference band (Wave 3)
    std::vector<double> null_ref_upper;
    std::size_t n_trials = 0;
    std::size_t n_degenerate_draws = 0;
    std::vector<QCFlag> qc_flags;
};

struct ColumnShotNoiseMetrics {
    std::string column_name;
    double mean_count_per_bin = 0.0;           ///< mu_bar = lambda_bar * dt
    double zero_fraction = 0.0;                ///< f_0
    double poisson_correlation_ceiling = 1.0;  ///< r_max(dt)
    double excess_rate_variance = 0.0;         ///< max(0, (Var(N) - E[N]) / dt^2)
};

struct TensorPreFlightReport {
    EntityId tensor_container_id{0};
    std::size_t num_rows = 0;
    double effective_dofs = 0.0;               ///< N_eff adjusted for CouplingStencil autocorrelation
    double condition_psth_covariance_share = 0.0; ///< Gotcha 4A (populated in Phase D2)
    double complement_variance_ratio = 1.0;    ///< Gotcha 1A (populated in Phase D2)
    std::vector<ColumnShotNoiseMetrics> shot_noise_columns;
    std::vector<QCFlag> qc_flags;
};

} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/Contracts/OutputUncertaintyStore.hpp
// Sidecar keyed by ContainerEntity EntityId (survives RenameData & works on unnamed detached previews).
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

using OutputUncertaintyVariant = std::variant<
        EvaluatedCurve,
        ParametricColumnSE,
        RealizationEnsembleTable>;

class OutputUncertaintyStore {
public:
    void put(VersionedEntityId target, OutputUncertaintyVariant payload);
    [[nodiscard]] std::optional<OutputUncertaintyVariant> find(VersionedEntityId target) const;
    void eraseContainer(EntityId container_id);
};

} // namespace Neuralyzer::Diagnostics

// MODIFY: src/EventRateEstimation/RateNormalization.hpp
namespace Neuralyzer::Plots {
enum class BaselineZScoreMode : std::uint8_t {
    WholeSessionRobustSD = 0,       ///< Default when uncropped full-session trace is available (Gotcha 7)
    PooledSingleTrialSD = 1,        ///< sqrt(mean_k(sigma_k^2)) across uncollapsed trial rows (default on trial matrices)
    LegacyTrialAveragedWindowSD = 2 ///< Deprecated: SD of already-averaged pre-cue curve (emits BaselineVarianceCollapse)
};
} // namespace Neuralyzer::Plots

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

/// < 5 ms fixed-grid scale-mixture EM deconvolution over {(theta_hat_i, s_i)} for M ~ 400+ units (Gotcha 8).
[[nodiscard]] PopulationMixtureSummary fitHeteroskedasticScaleMixture1D(
        std::span<double const> estimates,
        std::span<double const> standard_errors);

[[nodiscard]] double estimateConjunctiveEnrichmentDifference2D(
        std::span<double const> est_x, std::span<double const> se_x,
        std::span<double const> est_z, std::span<double const> se_z);

} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered & Sub-Steps (`Steps D1.1–D1.5`)
* **Alternatives Considered:**
  * *Selected:* Consolidate all audit/population/export structs inside the existing Tier-2 `Diagnostics` library (`src/Diagnostics/`) with `VersionedEntityId`-keyed `OutputUncertaintyStore` sidecar, and promote `EventRateEstimation` from Tier 3 to Tier 2 (`- PlotAlignmentWidget`).
  * *Rejected:* (a) Creating a second parallel `src/DiagnosticAudit/` static library (splits Tier-2 diagnostics across two targets); (b) storing `<col>_meas_sd` inside `TensorData`'s primary matrix (corrupts downstream `MLCore` PCA/clustering inputs); (c) string-keyed uncertainty maps (break on `RenameData`, detached widget previews, and Mode 2 revisions).
* **Step D1.1:** Implement `DiagnosticTypes.hpp`, `OutputUncertaintyStore.hpp`, the 4 Trap Scenario builders under `tests/DataManager/fixtures/scenarios/`, and the Red characterization suite (`test_gotcha_characterizations.test.cpp`).
* **Step D1.2 (w/ `Entity 6.2a`):** Promote `EventRateEstimation` to Tier 2, add `BaselineZScoreMode` (`Gotcha 7` denominators), and implement `Audits/RateCurveAudit.hpp` (double-smoothing bias $\hat{B}_h = K_h * \hat{f}_h - \hat{f}_h$, Total RMSE bands, split-at-zero `AcausalAlignmentBleed`, and LOOCV $h_{\mathrm{CV}}^*$ on `PerTrialRateCheckpoint` for `Gotcha 6A`).
* **Step D1.3 (w/ `Entity 6.1a`):** Implement `SufficiencyBundlePreset` (`spike_count`, `exposure_sec`, `trial_visits`) + `Audits/ShotNoiseAudit.hpp` (`BelowShotNoiseLLOQ`, $\hat{r}_{\max}(\Delta t)$, excess-variance de-attenuation for `Gotcha 5`).
* **Step D1.4 (w/ `Entity 6.1a`):** Implement `ContainerCohort` $\to$ `RowType::EntityId` population table builder + `EmpiricalBayesMixture.hpp` (`< 5 ms` 1D/2D EM solver for `Gotcha 8`).
* **Step D1.5:** Extend `PlotDataExport` + add `Export/RStarterGenerator.hpp` emitting tidy CSVs (`# qc_flag:` headers, `se_trial`, `smoothing_bias`, `(spike_count, exposure_sec)`) and syntax-checked `brms` / `glmmTMB` / `ashr` `.R` scripts.

---

### Phase D2 (Wave 2 — `⏳ Unlocks Once Entity Steps 5.1–5.2 Land`): Upstream `OpNode` Context-Retention Audits (`< 2 ms`, Zero Monte Carlo)

* **Parallel Readiness Gate:** Unlocks once [`Entity Steps 5.1–5.2`](../Entity/entity_lineage_v2_roadmap.md#phase-5-bipartite-opnode-provenance-arena-batched-transformsv2-wiring--v1-lineage-retirement--wave-2--after-phase-4) (`OpNode` + `OpInputKind` / `mapping_input_slot`) and `Steps D1.1–D1.2` land; runs **in parallel** with `Entity Step 5.3` and [`ShadowOracle` `Phase S4`](../Entity/shadow_oracle_v2_roadmap.md#phase-s4-registry-driven-transformsv2-auto-fuzzer--metamorphic-counterfactual-lineage-oracle-wave-2).

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/Audits/ContextRetentionAudits.hpp`):** Traverses `EntityRegistry` `OpNode` edges (`OpInputKind::DataContainer` paired with `OpOutputEdge::mapping_input_slot` and container `DM_DataType`, plus `OpInputKind::ConditionFactor`) against `IPayloadProvider` and `PerTrialRateCheckpoint` leases in `< 2 ms` (`0` Monte Carlo draws) to detect **Gotchas 1A, 3, 4A, and 7 (full-session)**.
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):** Adds `SubtractConditionMean` column preset bound to `EntityGroupManager` `ConditionFactorId`.
* **Non-Goals / Forbidden Knowledge:** Audits never require a `DataManager &` (operate strictly over `IPayloadProvider const &` + `EntityRegistry const &`, working identically on live workspaces and `OverlayPayloadProvider` replays); `Tier 0/1` untouched.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Diagnostics` | `Tier 2` | `Audits/ContextRetentionAudits.hpp` | `+ WhiskerToolbox::TensorDesign` (PRIVATE if needed for column recipes) | `Diagnostics` + `test_diagnostics` |
| `TensorDesign` | `Tier 2` | `Presets/BuiltInPresets.hpp` (`SubtractConditionMean` preset) | `None` | `TensorDesign` `.cpp` only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Diagnostics/Audits/ContextRetentionAudits.hpp
namespace Neuralyzer::Diagnostics {

struct BaselineNormalizationAudit {
    double whole_session_robust_sd = 0.0;
    double window_sd = 0.0;
    double peak_session_exceedance_percentile = 0.0; ///< Empirical [0, 100] percentile on uncropped trace
    double baseline_duration_over_tau_acf = 0.0;     ///< T_base / tau_ACF
    std::vector<QCFlag> qc_flags;                    ///< Fires BaselineVarianceCollapse when ratio > 5x
};

struct ReductionLineageAudit {
    double aggregated_bin_r2 = 0.0;
    double single_trial_r2 = 0.0;
    double split_half_explainable_ceiling_fev = 0.0;
    double effective_dofs = 0.0;                     ///< Scaled via CouplingStencil::noise_variance_gain
    double held_out_linear_plane_loglik = 0.0;
    double held_out_complex_fit_loglik = 0.0;
    std::vector<QCFlag> qc_flags;                    ///< EcologicalVarianceInflation / SimplerBaselinePreferred
};

/// Gotcha 7: Trace upstream OpInputKind::DataContainer (DM_DataType::Analog) -> uncropped AnalogTimeSeries via IPayloadProvider.
[[nodiscard]] std::optional<BaselineNormalizationAudit> auditFullSessionBaseline(
        VersionedEntityId summary_target,
        double observed_peak_delta,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry);

/// Gotcha 3: Compare collapsed surface fit against leased PerTrialRateCheckpoint raw trials.
[[nodiscard]] ReductionLineageAudit auditTrialReductionInflation(
        TensorData const & collapsed_summary,
        RateEstimation::PerTrialRateCheckpoint const & uncollapsed_trials,
        Entity::Lineage::CouplingStencil const & spatial_or_temporal_stencil);

/// Gotchas 1A & 4A: Populate complement_variance_ratio, signed dist_to_interval_edge_ms,
/// boundary-vs-interior slope contrast, and condition_psth_covariance_share on TensorPreFlightReport.
void enrichPreFlightWithUpstreamContext(
        VersionedEntityId tensor_target,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityGroupManager const * groups,
        TensorPreFlightReport & in_out_report);

} // namespace Neuralyzer::Diagnostics
```

#### 4. Sub-Steps (`Steps D2.1–D2.4`)
* **Step D2.1 (`Gotcha 7` Full Context):** `auditFullSessionBaseline` tracing upstream `OpInputKind::DataContainer` (`DM_DataType::Analog`) (`SlowPhotometryScenario`: legacy Z > 25 flagged at ~94th session percentile; default reports $Z \in [1.2, 2.0]$).
* **Step D2.2 (`Gotcha 3`):** `auditTrialReductionInflation` over `PerTrialRateCheckpoint` (`CategorizedKinematicsScenario` $6 \times 6$ ramp: `bin_mean_r2 > 0.90` vs `single_trial_r2 < 0.08` flags `EcologicalVarianceInflation` & `SimplerBaselinePreferred`).
* **Step D2.3 (`Gotcha 4A`):** `SubtractConditionMean` preset + `OpInputKind::ConditionFactor` PSTH covariance share (`> 90%` share fires `ConditionMeanDominance`).
* **Step D2.4 (`Gotcha 1A`):** `mapping_input_slot` row-defining interval container ($\hat{C}=1$, `DM_DataType::DigitalInterval`) vs. auxiliary `OpInputKind::DataContainer` column signals ($\hat{C}=0$ complement) variance-floor overlap + `dist_to_interval_edge_ms` interior-vs-edge slope audit in `< 2 ms`.

---

### Phase D3 (Wave 3 — `⏳ Unlocks Once Entity Steps 5.1–5.2 Land`): Parallel `ShadowDagEvaluator`, `Gotcha 9` Pipeline Fuzzing, Propagated Error, & Upstream Surrogates

* **Parallel Readiness:** **`Step D3.3a` (Leaf Prep)** depends only on Track A and can start in Wave 1/2; **`Step D3.1` (`ShadowDagEvaluator`)** starts after `Entity Steps 5.1–5.2` + `Step D1.2`, fanning out in parallel across **`Steps D3.2, D3.3b, D3.4`** $\to$ **`Step D3.5`**.

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/Uncertainty/` & `src/Diagnostics/ShadowDag/`):** Owns `EntityId`-keyed `UncertaintyRegistry` (source sensor/spike/interval/clock noise models), seeded perturbation & structure-preserving surrogate samplers (IAAFT, bout-renewal, within-condition trial swap, $k$-frame interval erosion), and multi-threaded `ShadowDagEvaluator` compiling minimal $M$-node `OpNode` subgraphs into dense `0..M-1` thread-local `OverlayPayloadProvider` slots (`0` `DataManager` clones, `0` `EntityRegistry` locks/slots, `0` observer callbacks).
  * **`DataManagerIO` (`Tier 2` — `src/IO/formats/CSV/points/`):** Optional companion retention of DLC keypoint `likelihood` vectors during CSV load (`0 B` added to `Point2D<float>`).
* **Non-Goals / Forbidden Knowledge:** Transform kernels in `TransformsV2` remain deterministic single-draw functions; `EntityRegistry` never allocates slots for shadow realizations (`ContainerIdentity` stays unbound during worker evaluation).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `Diagnostics` | `Tier 2` | `Uncertainty/UncertaintyRegistry.hpp`, `Uncertainty/PerturbationSamplers.hpp`, `Uncertainty/SurrogateSamplers.hpp`, `ShadowDag/ShadowDagEvaluator.hpp`, `Audits/PipelineSensitivityAudit.hpp`, `Export/MultiverseCSVExport.hpp` | `+ TransformsV2`, `+ DataSynthesizer` (PRIVATE RNG helpers) | `Diagnostics` + `test_diagnostics` |
| `DataManagerIO` | `Tier 2` | `formats/CSV/points/Point_Data_CSV.hpp` (opt-in companion likelihood output buffer) | `None` | `Point_Data_CSV.cpp` + DLC loader test only |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Diagnostics/Uncertainty/UncertaintyRegistry.hpp
// External sidecar mapping ContainerEntity / TimeFrameEntity EntityId -> SourceUncertaintyModel.
namespace Neuralyzer::Diagnostics {

struct KeypointNoiseModel {
    double isotropic_sd_px = 1.0;
    double ar1_rho = 0.0;
    std::shared_ptr<std::vector<float> const> per_element_likelihood{}; ///< Optional DLC likelihood weights
};

struct PointProcessErrorModel {
    double false_positive_prob = 0.0;
    double false_negative_rate_hz = 0.0;
    ClockTicks timing_jitter_sd_ticks{0};
};

struct AnalogNoiseModel {
    double noise_sd = 0.0;
    double ar1_rho = 0.0;
};

struct IntervalBoundaryJitterModel {
    ClockTicks onset_jitter_sd_ticks{0};
    ClockTicks offset_jitter_sd_ticks{0};
};

struct ClockSyncJitterModel {
    ClockTicks monotonic_ttl_jitter_sd_ticks{0}; ///< Applied via <= 4 KB zero-copy withTimeFrame(perturbed_tf)
};

using SourceUncertaintyModel = std::variant<
        KeypointNoiseModel,
        PointProcessErrorModel,
        AnalogNoiseModel,
        IntervalBoundaryJitterModel,
        ClockSyncJitterModel>;

class UncertaintyRegistry {
public:
    void setModel(EntityId container_or_clock_id, SourceUncertaintyModel model);
    [[nodiscard]] std::optional<SourceUncertaintyModel> findModel(EntityId container_or_clock_id) const;
    void removeModel(EntityId container_or_clock_id);
};

} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/ShadowDag/ShadowDagEvaluator.hpp
namespace Neuralyzer::Diagnostics {

/// Fixed-dimension functional T(TensorData^(k)) in R^p evaluated inside each draw when row count N^(k) varies.
using TargetEstimandFn = std::function<std::optional<std::vector<double>>(TensorData const & draw_tensor)>;

struct ShadowEvalOptions {
    std::size_t num_draws = 64;
    std::uint64_t master_seed = 0x5EED1234ULL;
    std::size_t max_worker_threads = 0; ///< 0 = hardware concurrency
    std::stop_token stop_token{};
};

struct ShadowEnsembleResult {
    std::size_t completed_draws = 0;
    std::size_t n_degenerate_draws = 0;
    /// Populated in Regime 1 (Fixed-Grid / Anchor-Row targets: N^(k) == N):
    std::vector<double> cell_mean;
    std::vector<double> cell_sd;
    std::vector<double> cell_q025;
    std::vector<double> cell_q975;
    /// Populated in Regime 2 (Variable-Cardinality row_source targets via TargetEstimandFn):
    std::vector<double> estimand_q025;
    std::vector<double> estimand_median;
    std::vector<double> estimand_q975;
    std::vector<double> anchor_row_survival_prob; ///< Joined in O(1) via Tier-1 LazyEntityIdIndex
};

class ShadowDagEvaluator {
public:
    ShadowDagEvaluator(
            IPayloadProvider const & base_payloads,
            EntityRegistry const & registry);

    /// Replay compiled ancestor OpNode subgraph with custom per-draw input/parameter mutator
    /// using dense vector-indexed worker OverlayPayloadProviders (0 DataManager clones, 0 EntityRegistry locks).
    [[nodiscard]] ShadowEnsembleResult evaluatePropagatedUncertainty(
            VersionedEntityId target,
            UncertaintyRegistry const & uncertainty_reg,
            ShadowEvalOptions const & opts,
            TargetEstimandFn optional_estimand = {}) const;

    /// Gotcha 9 (Step D3.2): Joint Sobol hyperparameter sensitivity sweep via TransformSensitivityRegistry.
    [[nodiscard]] ShadowEnsembleResult evaluatePipelineParameterSensitivity(
            VersionedEntityId target,
            TransformSensitivityRegistry const & sensitivity_reg,
            SobolPerturbationOptions const & sobol_opts,
            ShadowEvalOptions const & eval_opts,
            TargetEstimandFn optional_estimand = {}) const;
};

} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered & Sub-Steps (`Steps D3.1–D3.5`)
* **Alternatives Considered:**
  * *Selected:* Dense `0..M-1` vector-indexed thread-local `OverlayPayloadProvider` inside `ShadowDagEvaluator` + unbound `DataTypeVariant` intermediates + `<= 4 KB` `withTimeFrame(perturbed_tf)` CoW clock rebinding.
  * *Rejected:* Cloning `DataManager` per worker thread (triggers `ObserverData` hazards, `EntityRegistry` slot leaks, and hash-map overhead across $K = 128$ draws).
* **Step D3.1 (`ShadowDagEvaluator`):** Compile minimal ancestor `OpNode` subgraphs (resuming from `merkle_hash`-matched `PerTrialRateCheckpoint`s when unperturbed upstream), verify `0` `EntityRegistry` locks/slots, `RenameData` invariance, and bitwise multi-thread determinism.
* **Step D3.2 (`Gotcha 9`):** First `ShadowDagEvaluator` client using already-live `SobolSequence` + `ParameterPerturbation` + `TransformSensitivityRegistry` (`ExtendedWhiskerContactScenario` bandpass $\times$ threshold cliff $\implies$ `PipelineParameterCliff` + Tornado attribution).
* **Step D3.3 (`D3.3a` Samplers + `D3.3b` Propagated Error & `Gotcha 8` $s_i$):** Implement `UncertaintyRegistry` + seeded samplers (`90%–98%` empirical 95% CI coverage on 3D keypoint $\arccos$ + SNR spikes; pipe propagated $s_i$ into `Step D1.4` EM solver).
* **Step D3.4 (`Gotcha 1B` Erosion & `Gotchas 2, 4B, 6B` Surrogates):** Inward `row_source` $k \in \{0, 1, 2, 3, 5\}$ erosion joined by `IntervalEntity` `EntityId` (`EdgeFrameSensitivity`), plus upstream IAAFT / bout-renewal / condition trial-swap surrogates & simultaneous $\max_t$ excursion bands.
* **Step D3.5 (Headless Export Part 2):** Add `<col>_meas_sd`, `dist_to_interval_edge_ms`, `MultiverseCSVExport`, stacked $K$-draw tables, and `brms` `me()` / `brm_multiple()` `.R` templates.

---

### Phase D4 (Wave 4 — Decoupled From Headless Export): Ambient "Clinical Lab Report" UI Integration

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`CorePlotting` (`Tier 2` — `src/CorePlotting/Mappers/`):** Owns graphics-API-agnostic `ConfidenceBandMapper` converting `EvaluatedCurve` bands and precision-alpha (`1 / se_total`) into renderable polygon/glyph geometry.
  * **`PlottingOpenGL` / `PlottingSVG` & `WhiskerToolbox` (`Tier 3`):** Render layered variance ribbons, smoothing-bias halos, gray chance bands, 2D scatter error whiskers, and quiet `SpecimenQCPillWidget` badges with one-click preview toggles.
* **Non-Goals:** Zero statistical/audit math inside Tier-3 Qt widget `.cpp` files (widgets strictly render `EvaluatedCurve` and `QCFlag` structs produced by Tier-2 `Diagnostics`).

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `CorePlotting` | `Tier 2` | `Mappers/ConfidenceBandMapper.hpp` | `+ WhiskerToolbox::Diagnostics` (or pure span args) | Plotting targets only |
| `WhiskerToolbox` (`Plots` / `DataViews`) | `Tier 3` | `Plots/Common/SpecimenQCPillWidget.hpp` | `+ WhiskerToolbox::Diagnostics` | Leaf GUI widgets (`PSTH`, `Scatter`, `DataViews`, `MLCore_Widget`) |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/CorePlotting/Mappers/ConfidenceBandMapper.hpp
namespace CorePlotting {
struct LayeredBandGeometry {
    RenderablePolyLineBatch point_curve;
    RenderablePolygonBatch inner_variance_ribbon;
    RenderablePolygonBatch outer_bias_halo;
    RenderablePolygonBatch null_reference_band;
};

[[nodiscard]] LayeredBandGeometry mapEvaluatedCurveToScene(
        Neuralyzer::Diagnostics::EvaluatedCurve const & curve,
        AxisMapping const & x_axis,
        AxisMapping const & y_axis);
} // namespace CorePlotting

// NEW: src/WhiskerToolbox/Plots/Common/SpecimenQCPillWidget.hpp
namespace WhiskerToolbox::Plots {
class SpecimenQCPillWidget final : public QWidget {
    Q_OBJECT
public:
    explicit SpecimenQCPillWidget(QWidget * parent = nullptr);
    void setFlags(std::span<Neuralyzer::Diagnostics::QCFlag const> flags);
signals:
    void remedyPreviewToggled(QString const & remedy_id, bool enabled);
    void exportWithRStarterRequested();
};
} // namespace WhiskerToolbox::Plots
```

#### 4. Sub-Steps (`Steps D4.1–D4.3`)
* **Step D4.1:** `ConfidenceBandMapper` + OpenGL/SVG parity across `PSTHWidget` and `LinePlotWidget`.
* **Step D4.2:** Precision-alpha (`CorePlotting::FeatureColor`) + toggleable 2D error whiskers in `ScatterPlotWidget`.
* **Step D4.3:** `SpecimenQCPillWidget` + one-click preview toggles (`split_kernel_t0`, `trim_edge_frames_2`, `subtract_condition_mean`, `show_parameter_tornado`, `export_r_starter`).

---

## 3. Master TDD Verification Matrix

| Capability / Gotcha | Wave Unlocked | Scenario Fixture | Interrogation Target | Red Characterization (`Step D1.1`) | Green Acceptance Criterion |
| :--- | :---: | :--- | :--- | :--- | :--- |
| **5. Small-Bin Shot-Noise `< LLOQ`** | **Wave 1** (`D1.3`) | `PopulationProbe` ($3\text{ Hz}$ vs $50\text{ Hz}$ in $20\text{ ms}$ bins) | `TensorPreFlightReport` (`ColumnShotNoiseMetrics`) | Raw 20 ms correlation buries $3\text{ Hz}$ unit ($<0.35\times$ $50\text{ Hz}$ unit at equal modulation) | Fires `BelowShotNoiseLLOQ` ($\bar{\mu} = 0.20, f_0 = 82\%$); excess-variance de-attenuation equalizes $3\text{ Hz}$ and $50\text{ Hz}$ estimates |
| **6. Over-Smoothing Bias & Bump Hunting** | **Wave 1** (`D1.2` bias/bleed)<br>**Wave 3** (`D3.4` excursion) | `CategorizedKinematics` (step at $+15\text{ ms}$, $\sigma = 40\text{ ms}$ Gaussian) | `EvaluatedCurve` (`smoothing_bias`, Total RMSE, split-at-zero, max-excursion) | Fixed-$h$ variance CI misses peak height ($<10\%$ coverage) & flags fake $t < 0$ onset | Double-smoothing Total RMSE restores $\ge 90\%$ peak coverage; fires `AcausalAlignmentBleed`; Wave 3 max-excursion holds FWER $\le 0.08$ |
| **8. `p < 0.05` Population Counting** | **Wave 1** (`D1.4` trial $s_i$)<br>**Wave 3** (`D3.3` prop. $s_i$) | `PopulationProbe` ($M=400$ `ContainerCohort`, $1-\pi_0 = 0.35$, indep. $X,Z$) | `PopulationMixtureSummary` ($\hat{\pi}_0$, $\hat{\mu}_0$, $\hat{\pi}_{XZ}$) | Threshold count underestimates sparse-unit prevalence by $>50\%$ & fakes $X+Z$ enrichment | $<5\text{ ms}$ Empirical Bayes EM recovers $1-\hat{\pi}_0 \in [0.28, 0.42]$ across rate strata, removes fake $X+Z$ enrichment, & flags probe drift $\mu_0$ |
| **7. "40-Sigma" Photometry Baseline** | **Wave 1** (`D1.2` denom.)<br>**Wave 2** (`D2.1` session) | `SlowPhotometry` ($\tau=1\text{ s}$ GCaMP, quiet-hold ITI, $N=100$) | `BaselineNormalizationAudit` (`peak_session_exceedance_percentile`, $T_{\mathrm{base}}/\tau_{\mathrm{ACF}}$) | Post-average pre-cue baseline SD reports $Z > 25$ on a $1.5\,\sigma$ (94th pct) transient | Default whole-session/pooled SD reports $Z \in [1.2, 2.0]$; legacy mode fires `BaselineVarianceCollapse` with exact session percentile |
| **3. Double Averaging & Shape Overfit** | **Wave 2** (`D2.2`) | `CategorizedKinematics` ($6\times 6$ binned noisy planar ramp) | `ReductionLineageAudit` (`aggregated_bin_r2`, `single_trial_r2`, `fev`) | 7-param 2D Gaussian on bin means reports $R^2 > 0.90$ when single-trial $R^2 < 0.08$ | Dual report exposes `single_trial_r2` & `fev`; fires `EcologicalVarianceInflation` & prefers 3-param plane on raw-trial CV |
| **4. Unsubtracted Condition PSTH** | **Wave 2** (`D2.3` share)<br>**Wave 3** (`D3.4` swap) | `CategorizedKinematics` (`ConditionFactorId` `Lick_Left`/`Right`, $\operatorname{Cov}_{\mathrm{res}}=0$) | `TensorPreFlightReport::condition_psth_covariance_share` + trial-swap ensemble | Pooled 20 ms regression yields high trial-CV $R^2$ with zero moment-to-moment coupling | Fires `ConditionMeanDominance` ($>90\%$ PSTH share); `SubtractConditionMean` & Wave 3 trial-swap show residual $r \approx 0$ |
| **9. Pipeline Parameter Cliffs** | **Wave 3** (`D3.2` — *1st DAG client*) | `ExtendedWhiskerContact` (planted bandpass $\times$ threshold cliff) | `ShadowEnsembleResult` (`TransformSensitivityRegistry` Sobol sweep) | Single-point parameter run hides sign flip $4\%$ away; one-at-a-time tweak misses interaction | `TransformSensitivityRegistry` $\pm 10\%$ Sobol sweep ($K=32\text{–}64$) fires `PipelineParameterCliff` & attributes $>60\%$ variance to interacting pair |
| **Propagated Measurement Error** | **Wave 3** (`D3.3`) | `ExtendedWhiskerContact` (3D keypoints + SNR spikes) | `ShadowEnsembleResult` (`cell_sd`, `[cell_q025, cell_q975]`) | Unpropagated CI ignores keypoint/SNR noise (`coverage < 40%` under high sensor noise) | Empirical 95% CI coverage $\in [90\%, 98\%]$; detects asymmetric $\arccos$ boundary bias near $0^\circ$ |
| **1. State-Boundary Leakage** | **Wave 2** (`D2.4` static)<br>**Wave 3** (`D3.4` erosion) | `ExtendedWhiskerContact` (jittered `Contact` + heteroskedastic bend, $\beta=0$) | `TensorPreFlightReport` + `EntityId`-joined erosion curve $\hat{\beta}(k)$ | Naive logit inside $\hat{C}=1$ yields $\|z\| > 5$ despite $\beta_{\mathrm{true}} = 0$ (and passes CV) | Wave 2 flags $\hat{C}=0$ floor overlap; Wave 3 erosion $k \ge \Delta t$ drops $\|\hat{\beta}(k)\|$ by $>80\%$ & fires `EdgeFrameSensitivity` (clean on interior control) |
| **2. Strawman Terminal Shuffle** | **Wave 3** (`D3.4`) | `ExtendedWhiskerContact` (AR(1) + smoothing + overlap windows, $\theta=0$) | `ShadowDagEvaluator` null ensemble + `surrogate_acf_ratio` | Terminal row shuffle rejects true null in $>60\%$ of simulations ($\alpha = 0.05$) | Upstream IAAFT / bout-renewal DAG replay holds Type-I error $\le 0.08$ and fires `InvalidSurrogateStructureDestruction` on row shuffle |
